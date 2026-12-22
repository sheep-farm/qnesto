// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QAction>
#include <QFileInfo>
#include <QMenu>
#include <QFontDatabase>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QPlainTextEdit>
#include <QPointer>
#if !defined(Q_OS_WASM)
#include <QProcess>
#endif
#include <QStandardPaths>
#include <QString>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <any>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_shell.h"
#include "sdk/qnesto_daemon.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::MenuAction;
using qnesto::sdk::PluginInterface;
#if QNESTO_HAS_REFLECTION
using qnesto::sdk::register_daemons;
#endif
using qnesto::sdk::Daemon;
using qnesto::sdk::DaemonStop;

namespace {
// Output pane widget
class OutputPane : public QWidget {
public:
    explicit OutputPane(QWidget* parent = nullptr) : QWidget(parent) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(4, 3, 4, 3);
        output_ = new QPlainTextEdit(this);
        output_->setReadOnly(true);
        output_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        output_->setStyleSheet("QPlainTextEdit { background: #010409; color: #c9d1d9; border: none; }");
        output_->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(output_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
            QMenu menu(this);
            QAction* clearAct = menu.addAction("Clear");
            connect(clearAct, &QAction::triggered, this, [this]() { clear(); });
            menu.exec(output_->mapToGlobal(pos));
        });
        layout->addWidget(output_);
    }
    void append(const QString& line) {
        if (!line.isEmpty()) output_->appendPlainText(line);
    }
    void clear() { output_->clear(); }
    QString text() const { return output_->toPlainText(); }
    void setText(const QString& text) { output_->setPlainText(text); }
    QPlainTextEdit* textEdit() const { return output_; }
private:
    QPlainTextEdit* output_ = nullptr;
};

struct RunnerController {
    HostContext* host = nullptr;
    QString currentFile;
#if !defined(Q_OS_WASM)
    QProcess* process = nullptr;
#endif
    QMap<QString, OutputPane*> panes;
    QString scriptLabel;
    std::unique_ptr<qnesto::sdk::Connection> appOpenConn_;

    // Track current file via app.open
    void trackFile(const std::string& payload) {
        // app.open carries the raw path; empty means "no file" (untitled tab).
        currentFile = QString::fromStdString(payload);
        updateMenuState();
    }

    void updateMenuState() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        bool hasEditors = (tabs && tabs->count() > 0);
        // Graph projects (and their script tabs) run themselves; F5 belongs
        // to the graph there.
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        bool graphFocused = current && (current->property("graphCanvas").toBool() ||
                                        current->property("econographCanvas").isValid());
        bool editorFocused = current && current->property("hayEditor").toBool();
        bool hasFile = hasEditors && !graphFocused &&
                       ((!currentFile.isEmpty() && QFileInfo::exists(currentFile)) ||
                        editorFocused);
        auto* reg = &host->shell()->menuRegistry();
        reg->setMenuVisible("RUN", !graphFocused);
        const char* items[] = {"RUN/RUN", "RUN/STOP"};
        for (const char* id : items) {
            if (auto* a = reg->action(id)) a->setEnabled(hasFile);
        }
    }

    QNESTO_MENU("RUN", "&Run", "", 4)
    void menuRun() {}

    QNESTO_MENU("RUN/RUN", "Run current file (no debug)", "Ctrl+F5", 0, false, false, false)
    void run() {
        if (!host) return;
#if defined(Q_OS_WASM)
        if (host->shell()) {
            auto* pane = paneFor("Log");
            if (pane) pane->append("Run is not available in the browser; use a graph canvas");
        }
        return;
#else
        // Rule: saving is implicit before a run. The active editor owns the
        // save (including Save As for an untitled document) and publishes the
        // path on app.open, which updates currentFile.
        if (host)
            host->ensure_channel("editor.commands")->set_content(std::string("cmd=save"));

        if (process && process->state() != QProcess::NotRunning) {
            process->terminate();
            process->waitForFinished(1000);
        }
        if (currentFile.isEmpty() || !QFileInfo::exists(currentFile)) {
            // try to get from active tab title
            if (host->shell()) {
                auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
                if (tabs && tabs->currentWidget()) {
                    // can't get path from tab easily; use currentFile
                }
            }
            if (currentFile.isEmpty()) {
                // no file in focus
                if (host->shell()) {
                    auto* pane = paneFor("Log");
                    if (pane) pane->append("No script in focus");
                }
                return;
            }
        }
        const QString script = currentFile;
        QString program = QStandardPaths::findExecutable("hay");
        if (program.isEmpty()) {
            if (host->shell()) {
                auto* pane = paneFor("Log");
                if (pane) pane->append("hay executable not found in PATH");
            }
            return;
        }
        if (!process) {
            process = new QProcess;
            QObject::connect(process, &QProcess::readyReadStandardOutput, process, [this]() {
                if (!process) return;
                auto* pane = paneFor("Log");
                if (pane) pane->append(QString::fromUtf8(process->readAllStandardOutput()));
            });
            QObject::connect(process, &QProcess::readyReadStandardError, process, [this]() {
                if (!process) return;
                auto* pane = paneFor("Log");
                if (pane) pane->append(QString::fromUtf8(process->readAllStandardError()));
            });
            QObject::connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
                [this](int code, QProcess::ExitStatus) {
                    if (host && host->shell()) {
                        auto* pane = paneFor("Log");
                        if (pane) pane->append(QString("Process finished (exit code %1)").arg(code));
                    }
                });
        }
        process->setWorkingDirectory(QFileInfo(script).absolutePath());
        scriptLabel = "Script " + QFileInfo(script).fileName();
        if (host->shell()) {
            auto* pane = paneFor("Log");
            if (pane) pane->append("$ hay " + QFileInfo(script).fileName());
        }
        process->start(program, QStringList{script});
        if (!process->waitForStarted(3000)) {
            if (host->shell()) {
                auto* pane = paneFor("Log");
                if (pane) pane->append("Failed to start process");
            }
        }
#endif
    }

    QNESTO_MENU("RUN/STOP", "Stop console run", "Ctrl+Shift+F5", 1, false, false, false)
    void stopRun() {
#if !defined(Q_OS_WASM)
        if (process && process->state() != QProcess::NotRunning) {
            process->terminate();
            if (!process->waitForFinished(1000))
                process->kill();
            if (host && host->shell()) {
                auto* pane = paneFor("Log");
                if (pane) pane->append("Stopped");
            }
        }
#endif
    }

    OutputPane* ensurePane(const QString& source) {
        auto it = panes.find(source);
        if (it != panes.end()) return it.value();
        auto* widget = new OutputPane;
        panes.insert(source, widget);
        if (host && host->shell()) {
            host->shell()->setWorkspaceState(
                widget, QJsonObject{{QStringLiteral("type"), QStringLiteral("runner.log")},
                                    {QStringLiteral("source"), source}});
            QPointer<OutputPane> guard(widget);
            host->shell()->setWorkspaceStateCapture(widget, [guard, source]() {
                return QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("runner.log")},
                    {QStringLiteral("source"), source},
                    {QStringLiteral("text"), guard ? guard->text() : QString()}};
            });
        }
        return widget;
    }

    QWidget* restorePane(const QJsonObject& state) {
        const QString source = state.value(QStringLiteral("source")).toString();
        OutputPane* widget = ensurePane(source.isEmpty() ? QStringLiteral("Log") : source);
        if (!widget) return nullptr;
        widget->setText(state.value(QStringLiteral("text")).toString());
        return widget;
    }

    OutputPane* paneFor(const QString& source) {
        if (!host || !host->shell()) return nullptr;
        const bool existed = panes.contains(source);
        OutputPane* widget = ensurePane(source);
        if (!widget) return nullptr;
        if (!existed || widget->isHidden())
            host->shell()->addBottomWidget(widget, source, 1 | 2); // Closeable | Maximizable
        return widget;
    }

    QNESTO_DAEMON("runner", 5)
    void start() {
        if (!host) return;
        host->ensure_channel("runner.run");
        host->ensure_channel("runner.status");
        // track current file
        host->ensure_channel("app.open");
        auto sub = std::make_shared<Sub>(this);
        appOpenConn_ = std::make_unique<qnesto::sdk::Connection>(std::move(host->bus()->subscribe("app.open", sub)));
        // Update menu state when tabs close (via RunnerPlugin slot)
        // Delayed initial state
        QTimer::singleShot(100, [this]() { updateMenuState(); });
    }

    QNESTO_DAEMON_STOP("runner")
    void stop() {
#if !defined(Q_OS_WASM)
        if (process && process->state() != QProcess::NotRunning) {
            process->terminate();
            if (!process->waitForFinished(1000))
                process->kill();
        }
#endif
    }

    struct Sub : qnesto::sdk::Subscriber {
        RunnerController* self;
        explicit Sub(RunnerController* s) : self(s) {}
        void on_message(void*, int, const std::any& payload) override {
            if (!self || !payload.has_value()) return;
            try {
                std::string text = std::any_cast<std::string>(payload);
                self->trackFile(text);
            } catch (const std::bad_any_cast&) {}
        }
    };

#if !QNESTO_HAS_REFLECTION
    void registerStatic(HostContext* host) {
        auto& registry = host->shell()->menuRegistry();
        auto& daemons = host->shell()->daemonRegistry();
        (void)daemons;
#include "runner.catalog.inc"
    }
#endif
};
}

class RunnerPlugin : public QObject, public PluginInterface {
    Q_OBJECT
#if !defined(QNESTO_STATIC_PLUGINS)
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "runner.json")
#endif
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host && host->shell()) {
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("runner.log"),
                [this](const QJsonObject& state) { return controller_.restorePane(state); });
#if QNESTO_HAS_REFLECTION
            host->shell()->menuRegistry().registrar(controller_);
            register_daemons(controller_, host, host->shell()->daemonRegistry());
#else
            controller_.registerStatic(host);
#endif
            // Update menu state when tabs close
            QObject::connect(host->shell()->window(), SIGNAL(tabClosed(QWidget*)), this, SLOT(onTabClosed()), Qt::QueuedConnection);
            if (auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center())) {
                QObject::connect(tabs, &QTabWidget::currentChanged, this,
                                 [this](int) { controller_.updateMenuState(); });
            }
        }
    }
    QList<QObject*> extensions() override { return {}; }
public slots:
    void onTabClosed() { controller_.updateMenuState(); }
private:
    RunnerController controller_;
};
#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_runner() {
    return new RunnerPlugin;
}
#endif

#include "runner.moc"
