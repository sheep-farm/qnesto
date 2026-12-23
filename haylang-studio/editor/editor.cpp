// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QIODevice>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QMenu>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QObject>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPointer>
#if !defined(Q_OS_WASM)
#include <QProcess>
#endif
#include <QPolygonF>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyle>
#include <QTableWidget>
#include <QTextEdit>
#include <QTreeWidget>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QSyntaxHighlighter>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextStream>
#include <QUrl>
#include <QVector>
#include <QVBoxLayout>
#include <QWidget>
#include <QMap>
#include <memory>
#include <string>
#include <utility>
#include <iostream>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"
#include "../common/hay_dap_client.h"
#include "../common/hay_debug_session.h"
#include "../common/code_editor.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_shell.h"

using qnesto::sdk::Connection;
using qnesto::sdk::HostContext;
using qnesto::sdk::MessageEvent;
using qnesto::sdk::Subscriber;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::MenuAction;

namespace hl {
constexpr char kEditorCommands[] = "editor.commands";
constexpr char kEditorSaved[] = "editor.saved";
constexpr char kEditorSource[] = "editor.source";
constexpr char kDocumentsFocus[] = "documents.focus";
constexpr char kDocumentsEvents[] = "documents.events";
}

// ===========================================================================
// Path relay
// ===========================================================================

class PathRelay : public Subscriber {
public:
    using Fn = std::function<void(const QString&)>;
    explicit PathRelay(Fn fn) : fn_(std::move(fn)) {}

    void on_message(void*, int event, const std::any& payload) override {
        if (event != 0 || !payload.has_value())
            return;
        try {
            fn_(QString::fromStdString(std::any_cast<std::string>(payload)));
        } catch (const std::bad_any_cast&) {
        }
    }

private:
    Fn fn_;
};

// ===========================================================================
// EditorWidget: a pure editor view
// ===========================================================================

class EditorWidget : public QWidget {
public:
    explicit EditorWidget(HostContext* host, const QString& path = {},
                          const QString& initialText = {})
        : host_(host), current_file_(path) {
        setProperty("hayEditor", true);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        editor_ = new CodeEditor(this);
        editor_->applyAppearance();
        layout->addWidget(editor_);

        editor_->onBreakpointsChanged = [this]() {
            const QString key = breakpointKey();
            if (!key.isEmpty()) breakpointStore()[key] = editor_->breakpointSet();
            if (onBreakpointsChanged) onBreakpointsChanged();
        };

        if (host_ && host_->shell()) {
            auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
            if (tabs) {
                QObject::connect(tabs, &QTabWidget::currentChanged, this,
                                 [this, tabs](int) {
                    if (tabs->currentWidget() != this) return;
                    // Another center pane may be the active one; only the
                    // focused pane publishes the current document.
                    if (!host_ || !host_->shell() ||
                        host_->shell()->center() != tabs)
                        return;
                    if (!host_ || !host_->shell()) return;
                    host_->ensure_channel("app.open")
                        ->set_content(current_file_.toStdString());
                });
            }
        }

        // Dirty tracking: append " *" on edit
        QObject::connect(editor_, &QPlainTextEdit::textChanged, this, [this] {
            publishSource();
            if (host_ && host_->shell()) {
                auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
                if (tabs) {
                    int idx = tabs->indexOf(this);
                    if (idx >= 0) {
                        QString t = tabs->tabText(idx);
                        if (!t.endsWith(" *"))
                            tabs->setTabText(idx, t + " *");
                    }
                }
            }
        });

        // Edit intents: execute on this view if active (current tab)
        if (host) {
            command_connection_ = host->bus()->subscribe(
                hl::kEditorCommands,
                std::make_shared<PathRelay>([this](const QString& payload) {
                    if (!host_ || !host_->shell()) return;
                    auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
                    if (!tabs || tabs->currentWidget() != this) return;
                    const std::string cmd = qnesto::shell::field(payload.toStdString(), "cmd");
                    if (cmd == "undo") editor_->undo();
                    else if (cmd == "redo") editor_->redo();
                    else if (cmd == "cut") editor_->cut();
                    else if (cmd == "copy") editor_->copy();
                    else if (cmd == "paste") editor_->paste();
                    else if (cmd == "select_all") editor_->selectAll();
                    else if (cmd == "save") { saveDocument(); }
                    else if (cmd == "save_as") {
                        saveDocumentAs(QString::fromStdString(
                            qnesto::shell::field(payload.toStdString(), "path")));
                    }
                    else if (cmd == "close") {
                        if (host_ && host_->shell()) {
                            auto* t = qobject_cast<QTabWidget*>(host_->shell()->center());
                            if (t) {
                                int idx = t->indexOf(this);
                                if (idx >= 0) {
                                    t->removeTab(idx);
                                    delete this;
                                }
                            }
                        }
                    }
                    else if (cmd == "new") {
                        // Create new editor tab (handled by active editor)
                        if (host_ && host_->shell()) {
                            auto* t = qobject_cast<QTabWidget*>(host_->shell()->center());
                            if (t) {
                                auto* e = new EditorWidget(host_);
                                t->addTab(e, "Untitled");
                                t->setCurrentWidget(e);
                            }
                        }
                    }
                }));
        }

        if (host_ && host_->shell()) {
            host_->shell()->setWorkspaceState(
                this, QJsonObject{{QStringLiteral("type"), QStringLiteral("editor.file")},
                                  {QStringLiteral("path"), current_file_}});
            host_->shell()->setWorkspaceStateCapture(this, [this]() {
                QJsonObject state{{QStringLiteral("type"), QStringLiteral("editor.file")},
                                  {QStringLiteral("path"), current_file_}};
                if (current_file_.isEmpty())
                    state[QStringLiteral("text")] = editor_->toPlainText();
                return state;
            });
        }

        if (!current_file_.isEmpty()) {
            load(current_file_);
            const QString key = breakpointKey();
            if (!key.isEmpty())
                editor_->setBreakpoints(breakpointStore().value(key));
        } else if (!initialText.isEmpty()) {
            editor_->setPlainText(initialText);
            publishSource();
        }
    }

    QString documentPath() const { return current_file_; }
    QString breakpointKey() const {
        return current_file_.isEmpty()
                   ? QString()
                   : QFileInfo(current_file_).absoluteFilePath();
    }
    static QHash<QString, QSet<int>>& breakpointStore() {
        static QHash<QString, QSet<int>> store;
        return store;
    }
    QList<int> breakpoints() const { return editor_->breakpoints(); }
    int currentLine() const { return editor_->textCursor().blockNumber() + 1; }
    void toggleBreakpoint(int line) { editor_->toggleBreakpoint(line); }
    void setDebugLine(int line) { editor_->setDebugLine(line); }
    void clearDebugLine() { editor_->clearDebugLine(); }
    CodeEditor* codeEditor() const { return editor_; }
    bool saveDocument();
    bool saveDocumentAs(const QString& target = QString());
    std::function<void()> onBreakpointsChanged;

protected:
    void changeEvent(QEvent* event) override {
        QWidget::changeEvent(event);
        if (event && event->type() == QEvent::PaletteChange) {
            if (editor_) editor_->applyAppearance();
        }
    }

private:
    void load(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (host_ && host_->shell())
                host_->shell()->window()->statusBar()->showMessage(
                    QObject::tr("could not open %1").arg(path));
            return;
        }
        QTextStream in(&file);
        const QString content = in.readAll();
        const QSignalBlocker blocker(editor_);
        current_file_ = path;
        editor_->setPlainText(content);
        publishSource();
        if (host_ && host_->shell())
            host_->shell()->window()->statusBar()->showMessage(
                QObject::tr("%1 · %2 lines").arg(path).arg(
                    editor_->document()->blockCount()));
    }

    void publishSource() {
        if (!host_)
            return;
        const QByteArray encoded = QUrl::toPercentEncoding(editor_->toPlainText().toUtf8());
        host_->ensure_channel(hl::kEditorSource)
            ->set_content(std::string("file=") + url_of(current_file_) +
                          " text=" + encoded.constData());
    }

    static std::string url_of(const QString& path) {
        if (path.isEmpty())
            return "none";
        return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded).toStdString();
    }

    HostContext* host_;
    QString current_file_;
    CodeEditor* editor_;
    Connection command_connection_;
};

bool EditorWidget::saveDocument() {
    if (current_file_.isEmpty()) return saveDocumentAs();
    QFile file(current_file_);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream(&file) << editor_->toPlainText();
    if (host_) host_->ensure_channel("app.open")->set_content(current_file_.toStdString());
    if (host_ && host_->shell()) {
        auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
        if (tabs) {
            const int idx = tabs->indexOf(this);
            if (idx >= 0) {
                QString text = tabs->tabText(idx);
                if (text.endsWith(" *")) tabs->setTabText(idx, text.left(text.length() - 2));
            }
        }
    }
    return true;
}

bool EditorWidget::saveDocumentAs(const QString& target) {
    QString path = target;
    if (path.isEmpty() && host_ && host_->shell()) {
        path = QFileDialog::getSaveFileName(host_->shell()->window(), "Save As",
                                            current_file_, "All Files (*)");
    }
    if (path.isEmpty()) return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream(&file) << editor_->toPlainText();
    current_file_ = path;
    const QString key = breakpointKey();
    if (!key.isEmpty()) breakpointStore()[key] = editor_->breakpointSet();
    if (host_) host_->ensure_channel("app.open")->set_content(current_file_.toStdString());
    if (host_ && host_->shell()) {
        auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
        if (tabs) {
            const int idx = tabs->indexOf(this);
            if (idx >= 0) tabs->setTabText(idx, QFileInfo(path).fileName());
        }
    }
    return true;
}

// ===========================================================================
// The plugin
// ===========================================================================

#ifndef Q_MOC_RUN
namespace {

class DebugConsolePage : public QWidget {
public:
    explicit DebugConsolePage(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("hayDebugConsole"));
        setProperty("hayDebugConsole", true);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        output_ = new QPlainTextEdit(this);
        output_->setReadOnly(true);
        output_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(output_);
    }

    void append(const QString& text) {
        if (text.isEmpty()) return;
        QTextCursor cursor(output_->document());
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(text);
        output_->ensureCursorVisible();
    }

    void applyTheme(const QJsonObject& style, const QPalette& palette) {
        const bool dark = palette.color(QPalette::Base).lightness() < 128;
        auto colorOf = [&](const char* key, const QColor& fallback) {
            const QJsonValue value =
                style.value(QString::fromLatin1(key));
            if (value.isString()) {
                const QColor color(value.toString());
                if (color.isValid()) return color;
            }
            return fallback;
        };
        auto cssColor = [](const QColor& color) {
            if (color.alpha() == 255) return color.name(QColor::HexRgb);
            return QStringLiteral("rgba(%1,%2,%3,%4)")
                .arg(color.red()).arg(color.green()).arg(color.blue())
                .arg(color.alpha());
        };
        const QColor background = colorOf(
            "background", dark ? QColor("#010409") : palette.color(QPalette::Base));
        const QColor text = colorOf(
            "text", dark ? QColor("#c9d1d9") : palette.color(QPalette::Text));
        const QColor selection =
            colorOf("selection", palette.color(QPalette::Highlight));
        const QFont fixed =
            QFontDatabase::systemFont(QFontDatabase::FixedFont);
        QString family =
            style.value(QStringLiteral("fontFamily")).toString(fixed.family());
        if (family.isEmpty()) family = fixed.family();
        int pointSize = style.value(QStringLiteral("fontSize")).toInt(0);
        if (pointSize <= 0)
            pointSize = fixed.pointSize() > 0 ? fixed.pointSize() : 10;
        QFont font(family);
        font.setStyleHint(QFont::Monospace);
        font.setPointSize(pointSize);
        output_->setFont(font);
        output_->setStyleSheet(
            QStringLiteral("QPlainTextEdit { background: %1; color: %2; "
                           "border: none; selection-background-color: %3; }")
                .arg(cssColor(background), cssColor(text), cssColor(selection)));
    }

    QPlainTextEdit* output() const { return output_; }

private:
    QPlainTextEdit* output_ = nullptr;
};

struct EditorFileController : public qnesto::sdk::RunDebugTarget {
    HostContext* host = nullptr;
    std::function<void()> onStateChanged;
#if !defined(Q_OS_WASM)
    QPointer<QProcess> runProcess_;
#endif

    QNESTO_MENU("FILE/NEW", "&New", "Ctrl+N", 0)
    void newFile() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        auto* e = new EditorWidget(host);
        tabs->addTab(e, "Untitled");
        tabs->setCurrentWidget(e);
    }

    QNESTO_MENU("FILE/OPEN", "&Open...", "Ctrl+O", 1)
    void openFile() {
        if (!host || !host->shell()) return;
        QString path = QFileDialog::getOpenFileName(
            host->shell()->window(), "Open File", QString(),
            "Hayashi scripts (*.hay *.mhay);;All Files (*);;Text Files (*.txt *.md *.cpp *.h *.py *.json)");
        if (path.isEmpty()) return;
        host->ensure_channel("app.open")->set_content(path.toStdString());
    }

    QPlainTextEdit* activeEditor() {
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        if (auto* edit = qobject_cast<QPlainTextEdit*>(current)) return edit;
        if (current) return current->findChild<QPlainTextEdit*>();
        return nullptr;
    }

    QNESTO_MENU("FILE/SAVE", "&Save", "Ctrl+S", 2, false, false, false)
    void saveFile() {
        if (host) host->ensure_channel("editor.commands")->set_content(std::string("cmd=save"));
    }

    QNESTO_MENU("FILE/SAVE_AS", "Save &As...", "Ctrl+Shift+S", 3, false, false, false)
    void saveAsFile() {
        if (host) host->ensure_channel("editor.commands")->set_content(std::string("cmd=save_as"));
    }

    // Edit menu (owned by this plugin)
    QNESTO_MENU("EDIT/undo", "&Undo", "Ctrl+Z", 0, false, false, false)
    void undo() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->undo();
    }

    QNESTO_MENU("EDIT/redo", "&Redo", "Ctrl+Y", 1, false, false, false)
    void redo() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->redo();
    }

    QNESTO_MENU("EDIT/cut", "Cu&t", "Ctrl+X", 2, true, false, false)
    void cut() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->cut();
    }

    QNESTO_MENU("EDIT/copy", "&Copy", "Ctrl+C", 3, false, false, false)
    void copy() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->copy();
    }

    QNESTO_MENU("EDIT/paste", "&Paste", "Ctrl+V", 4, false, false, false)
    void paste() {
        if (!host || !host->shell()) return;
        if (auto* edit = activeEditor()) edit->paste();
    }

    QNESTO_MENU("EDIT/find", "&Find...", "Ctrl+F", 5, true, false, false)
    void find() { /* placeholder */ }

    QNESTO_MENU("EDIT/replace", "&Replace...", "Ctrl+H", 6, false, false, false)
    void replace() { /* placeholder */ }

    QNESTO_MENU("EDIT/preferences", "Prefere&nces", "", 7, true)
    void preferences() { /* placeholder */ }

#if !QNESTO_HAS_REFLECTION
    void registerStatic(HostContext* host) {
        auto& registry = host->shell()->menuRegistry();
        auto& daemons = host->shell()->daemonRegistry();
        (void)daemons;
#include "editor.catalog.inc"
    }
#endif
    // ----------------------------------------------------------- debugger
    std::unique_ptr<HayDebugSession> debug_;
    QPointer<EditorWidget> debugEditor_;
    QMetaObject::Connection debugEditorDestroyed_;
    QPointer<DebugConsolePage> debugConsole_;
    QString debugConsoleTitle_ = QStringLiteral("Hayashi (Console)");

    bool debugConsoleTab(QTabWidget** owner = nullptr) const {
        if (!debugConsole_) return false;
        for (QWidget* top : QApplication::topLevelWidgets()) {
            if (!top) continue;
            for (QTabWidget* tabs : top->findChildren<QTabWidget*>()) {
                if (tabs && tabs->indexOf(debugConsole_) >= 0) {
                    if (owner) *owner = tabs;
                    return true;
                }
            }
        }
        return false;
    }

    void focusDebugConsoleTab() {
        QTabWidget* owner = nullptr;
        if (debugConsoleTab(&owner) && owner)
            owner->setCurrentWidget(debugConsole_);
    }

    void applyDebugConsoleTheme() {
        if (!host || !host->shell() || !debugConsole_) return;
        const QJsonObject style = host->shell()->themeAppearance()
                                      .value(QStringLiteral("console"))
                                      .toObject();
        QPalette palette = debugConsole_->palette();
        if (QWidget* window = host->shell()->window())
            palette = window->palette();
        debugConsole_->applyTheme(style, palette);
    }

    DebugConsolePage* ensureDebugConsole(EditorWidget* anchor) {
        if (!host || !host->shell()) return nullptr;
        bool created = false;
        if (!debugConsole_) {
            debugConsole_ = new DebugConsolePage;
            created = true;
        }
        applyDebugConsoleTheme();
        if (created) {
            QWidget* target = anchor ? static_cast<QWidget*>(anchor)
                                     : static_cast<QWidget*>(host->shell()->window());
            if (target)
                host->shell()->addBottomWidgetFor(
                    target, debugConsole_, debugConsoleTitle_, 1 | 2);
            else
                host->shell()->addBottomWidget(
                    debugConsole_, debugConsoleTitle_, 1 | 2);
        }
        return debugConsole_;
    }

    void appendDebugConsole(const QString& text) {
        if (!host || !host->shell() || text.isEmpty()) return;
        EditorWidget* anchor = debugEditor_ ? debugEditor_.data()
                                            : activeEditorWidget();
        DebugConsolePage* page = ensureDebugConsole(anchor);
        if (!page) return;
        page->append(text);
        focusDebugConsoleTab();
        QWidget* target = anchor ? static_cast<QWidget*>(anchor)
                                 : static_cast<QWidget*>(host->shell()->window());
        if (target) host->shell()->showConsoleFor(target);
    }

    // Reattaches the Console tab after an explicit View > Toggle Console
    // request. Automatic debug output never does this after an explicit close.
    void restoreDebugConsole() {
        if (!host || !host->shell() || !debugConsole_) return;
        if (!debugConsoleTab()) {
            EditorWidget* anchor = activeEditorWidget();
            QWidget* target = anchor ? static_cast<QWidget*>(anchor)
                                     : static_cast<QWidget*>(host->shell()->window());
            if (target)
                host->shell()->addBottomWidgetFor(
                    target, debugConsole_, debugConsoleTitle_, 1 | 2);
            else
                host->shell()->addBottomWidget(
                    debugConsole_, debugConsoleTitle_, 1 | 2);
        }
        applyDebugConsoleTheme();
        focusDebugConsoleTab();
    }

    void notifyExecutionState() {
        if (onStateChanged) onStateChanged();
        if (host && host->shell() && host->shell()->execution())
            host->shell()->execution()->notifyStateChanged();
    }

    void initDebug() {
        debug_ = std::make_unique<HayDebugSession>(host);
        debug_->onStateChanged = [this]() { notifyExecutionState(); };
        debug_->onOutput = [this](const QString&, const QString& text) {
            appendDebugConsole(text);
        };
        debug_->onFailed = [this](const QString& message) {
            appendDebugConsole(QStringLiteral("Debug error: %1\n").arg(message));
        };
        debug_->onStopped = [this]() {
            appendDebugConsole(QStringLiteral("Debug session stopped\n"));
            notifyExecutionState();
        };
        debug_->onTerminated = [this]() {
            appendDebugConsole(QStringLiteral("Debug session finished\n"));
            finishDebugSessionUi();
            notifyExecutionState();
        };
        if (host && host->shell() && host->shell()->execution())
            host->shell()->execution()->registerTarget(this);
    }

    void shutdown() {
        if (host && host->shell() && host->shell()->execution())
            host->shell()->execution()->unregisterTarget(this);
        stopRunProcess(false);
        if (debugEditorDestroyed_) {
            QObject::disconnect(debugEditorDestroyed_);
            debugEditorDestroyed_ = {};
        }
        if (debug_) debug_->shutdown();
        debugEditor_ = nullptr;
        debugConsole_ = nullptr;
        onStateChanged = nullptr;
    }

    EditorWidget* editorWidgetFor(QWidget* activeTab) const {
        if (!activeTab || !activeTab->property("hayEditor").toBool())
            return nullptr;
        return dynamic_cast<EditorWidget*>(activeTab);
    }

    void stopRunProcess(bool log = true) {
#if !defined(Q_OS_WASM)
        if (!runProcess_) return;
        QProcess* proc = runProcess_;
        runProcess_ = nullptr;
        QObject::disconnect(proc, nullptr, nullptr, nullptr);
        if (proc->state() != QProcess::NotRunning) {
            proc->terminate();
            if (!proc->waitForFinished(1000)) proc->kill();
        }
        proc->deleteLater();
        if (log) appendDebugConsole(QStringLiteral("Run stopped\n"));
#else
        Q_UNUSED(log);
#endif
    }

    void runHayScript(EditorWidget* editor) {
        if (!editor) return;
        const QString path = editor->documentPath();
        const QString title = path.isEmpty()
            ? QStringLiteral("untitled script")
            : QFileInfo(path).fileName();
        if (DebugConsolePage* console = ensureDebugConsole(editor)) {
            console->append(QStringLiteral("$ hay %1\n").arg(title));
            focusDebugConsoleTab();
            if (host && host->shell()) host->shell()->showConsoleFor(editor);
        }
#if defined(Q_OS_WASM)
        appendDebugConsole(QStringLiteral(
            "Run is not available in the browser; use a graph canvas\n"));
#else
        if (!editor->saveDocument()) return;
        const QString savedPath = editor->documentPath();
        if (savedPath.isEmpty()) {
            appendDebugConsole(QStringLiteral("No script file in focus\n"));
            return;
        }
        const QString program = hayExecutablePath();
        if (program.isEmpty()) {
            appendDebugConsole(QStringLiteral("hay executable not found in PATH\n"));
            return;
        }
        auto* proc = new QProcess;
        runProcess_ = proc;
        proc->setWorkingDirectory(QFileInfo(savedPath).absolutePath());
        QObject::connect(proc, &QProcess::readyReadStandardOutput, proc,
                         [this, proc]() {
            if (runProcess_.data() != proc) return;
            appendDebugConsole(QString::fromUtf8(proc->readAllStandardOutput()));
        });
        QObject::connect(proc, &QProcess::readyReadStandardError, proc,
                         [this, proc]() {
            if (runProcess_.data() != proc) return;
            appendDebugConsole(QString::fromUtf8(proc->readAllStandardError()));
        });
        QObject::connect(
            proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            proc, [this, proc](int code, QProcess::ExitStatus) {
                if (runProcess_.data() != proc) return;
                runProcess_ = nullptr;
                appendDebugConsole(
                    QStringLiteral("Process finished (exit code %1)\n").arg(code));
                proc->deleteLater();
                notifyExecutionState();
            });
        QObject::connect(proc, &QProcess::errorOccurred, proc,
                         [this, proc](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            if (runProcess_.data() != proc) return;
            runProcess_ = nullptr;
            appendDebugConsole(QStringLiteral("Failed to start hay\n"));
            proc->deleteLater();
            notifyExecutionState();
        });
        proc->start(program, QStringList{savedPath});
        notifyExecutionState();
#endif
    }

    EditorWidget* activeEditorWidget() {
        if (!host || !host->shell()) return nullptr;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        if (!current || !current->property("hayEditor").toBool()) return nullptr;
        return dynamic_cast<EditorWidget*>(current);
    }

    void syncBreakpoints() {
        if (!debug_ || !debugEditor_) return;
        debug_->syncBreakpoints(debugEditor_->breakpoints());
    }

    void detachDebugEditor() {
        if (debugEditorDestroyed_) {
            QObject::disconnect(debugEditorDestroyed_);
            debugEditorDestroyed_ = {};
        }
        if (debugEditor_) debugEditor_->onBreakpointsChanged = nullptr;
        debugEditor_ = nullptr;
    }

    void finishDebugSessionUi() {
        detachDebugEditor();
    }

    void editorDebugStart(EditorWidget* targetEditor = nullptr) {
        auto* editor = targetEditor ? targetEditor : activeEditorWidget();
        if (!editor || !debug_) return;
        if (debug_->isActive()) {
            if (debugEditor_ == editor) {
                if (!debug_->isPaused()) return; // already running this document
                continueDebug();
                return;
            }
            stopDebugSession(); // a different document: restart the session
        }
        if (!editor->saveDocument()) return;
        stopDebugSession();
        debugEditor_ = editor;
        debug_->onTerminated = [this]() {
            appendDebugConsole(QStringLiteral("Debug session finished\n"));
            finishDebugSessionUi();
            notifyExecutionState();
        };
        editor->onBreakpointsChanged = [this]() { syncBreakpoints(); };

        // FILE/Close deletes the view without going through the tab-close
        // signal. Forget the session then, without touching the dying widget.
        debugEditorDestroyed_ = QObject::connect(
            editor, &QObject::destroyed, [this]() {
                debugEditorDestroyed_ = {};
                debugEditor_ = nullptr;
                if (debug_) {
                    debug_->onTerminated = nullptr;
                    debug_->stop();
                }
                finishDebugSessionUi();
            });

        if (DebugConsolePage* console = ensureDebugConsole(editor)) {
            console->append(QStringLiteral("Debugging %1\n")
                                .arg(editor->documentPath()));
            focusDebugConsoleTab();
            if (host && host->shell()) host->shell()->showConsoleFor(editor);
        }
        const bool started = debug_->start(editor->documentPath(),
                                           editor->codeEditor(),
                                           editor->breakpoints());
        if (!started) finishDebugSessionUi();
        notifyExecutionState();
    }

    void continueDebug() {
        if (!debug_ || !debug_->isPaused()) return;
        syncBreakpoints();
        debug_->continueExecution();
        notifyExecutionState();
    }

    void stepDebug(void (HayDebugSession::*command)()) {
        if (!debug_ || !debug_->isPaused()) return;
        syncBreakpoints();
        (debug_.get()->*command)();
        notifyExecutionState();
    }

    void stopDebugSession() {
        if (debugEditorDestroyed_) {
            QObject::disconnect(debugEditorDestroyed_);
            debugEditorDestroyed_ = {};
        }
        if (debugEditor_) debugEditor_->onBreakpointsChanged = nullptr;
        debugEditor_ = nullptr;
        if (debug_) debug_->stop();
        notifyExecutionState();
    }

    void toggleBreakpointAtCursor() {
        auto* editor = activeEditorWidget();
        if (!editor) return;
        editor->toggleBreakpoint(editor->currentLine());
        notifyExecutionState();
    }

    void handleTabClosed(QWidget* widget) {
        if (!widget) return;
        if (debugConsole_ && widget == (QWidget*)debugConsole_) return;
        if (debug_ && debug_->handleTabClosed(widget)) return;
        if (debug_ && debug_->panelWidget() == widget) stopDebugSession();
        if (debugEditor_ && widget == (QWidget*)debugEditor_)
            stopDebugSession();
        // The shell detaches a closed page from its pane so queued listeners
        // still see a live widget; the editor owns and frees its pages.
        if (widget->property("hayEditor").toBool())
            widget->deleteLater();
    }

    // --------------------------------------------------- RunDebugTarget
    bool owns(QWidget* activeTab) const override {
        return editorWidgetFor(activeTab) != nullptr;
    }

    qnesto::sdk::RunDebugState state(QWidget* activeTab) const override {
        qnesto::sdk::RunDebugState st;
        if (!editorWidgetFor(activeTab)) return st;
        st.available = true;
        const bool debugActive = debug_ && debug_->isActive();
        const bool debugPaused = debugActive && debug_->isPaused();
        bool runActive = false;
#if !defined(Q_OS_WASM)
        runActive = runProcess_ &&
            runProcess_->state() != QProcess::NotRunning;
#endif
        if (debugActive) {
            st.phase = debugPaused ? qnesto::sdk::RunDebugPhase::Paused
                                   : qnesto::sdk::RunDebugPhase::Running;
            st.debug = true;
        } else if (runActive) {
            st.phase = qnesto::sdk::RunDebugPhase::Running;
            st.debug = false;
        } else {
            st.phase = qnesto::sdk::RunDebugPhase::Idle;
        }
        const bool debugRunning = debugActive && !debugPaused;
        st.canRun = true;
        st.canStop = debugActive || runActive;
        st.canDebug = !debugRunning;
        st.canStepOver = debugPaused;
        st.canStepInto = debugPaused;
        st.canStepOut = debugPaused;
        st.canBreakpoint = !debugRunning;
        return st;
    }

    void run(QWidget* activeTab) override {
        EditorWidget* editor = editorWidgetFor(activeTab);
        if (!editor) return;
        stopRunProcess();
        stopDebugSession();
        runHayScript(editor);
        notifyExecutionState();
    }

    void debug(QWidget* activeTab) override {
        EditorWidget* editor = editorWidgetFor(activeTab);
        if (!editor) return;
        stopRunProcess();
        if (debug_ && debug_->isActive() && debugEditor_ == editor) {
            if (!debug_->isPaused()) return;
            continueDebug();
            return;
        }
        if (debug_ && debug_->isActive()) stopDebugSession();
        editorDebugStart(editor);
        notifyExecutionState();
    }

    void stop(QWidget* activeTab) override {
        Q_UNUSED(activeTab);
        stopRunProcess();
        stopDebugSession();
        notifyExecutionState();
    }

    void stepOver(QWidget* activeTab) override {
        Q_UNUSED(activeTab);
        stepDebug(&HayDebugSession::next);
    }

    void stepInto(QWidget* activeTab) override {
        Q_UNUSED(activeTab);
        stepDebug(&HayDebugSession::stepIn);
    }

    void stepOut(QWidget* activeTab) override {
        Q_UNUSED(activeTab);
        stepDebug(&HayDebugSession::stepOut);
    }

    void toggleBreakpoint(QWidget* activeTab) override {
        EditorWidget* editor = editorWidgetFor(activeTab);
        if (!editor) return;
        editor->toggleBreakpoint(editor->currentLine());
        notifyExecutionState();
    }
};
}

#endif

// ===========================================================================
// The plugin
// ===========================================================================

class EditorPlugin : public QObject, public PluginInterface {
    Q_OBJECT
#if !defined(QNESTO_STATIC_PLUGINS)
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "editor.json")
#endif
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    QList<QObject*> extensions() override { return {}; }

    void shutdown() override {
#ifndef Q_MOC_RUN
        if (controller_) controller_->shutdown();
        delete controller_;
        controller_ = nullptr;
#endif
    }

public slots:
    void onThemeChanged() {
        if (!host_ || !host_->shell()) return;
        qnesto::code_editor::setEditorAppearance(
            host_->shell()->themeAppearance()
                .value(QStringLiteral("editor")).toObject());
        for (QWidget* widget : QApplication::allWidgets()) {
            if (auto* editor = dynamic_cast<CodeEditor*>(widget))
                editor->applyAppearance();
        }
#ifndef Q_MOC_RUN
        if (controller_) controller_->applyDebugConsoleTheme();
#endif
    }
    void handleTabClosed(QWidget* widget) {
#ifndef Q_MOC_RUN
        if (controller_) controller_->handleTabClosed(widget);
#endif
        updateMenuState();
    }

    void updateMenuState() {
        if (!host_ || !host_->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host_->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        // File/Edit commands belong to the focused text document. On a graph
        // canvas the graph plugin enables its own entries instead, so the
        // standard shortcuts never fire on two enabled actions at once.
        bool isEditor = qobject_cast<QPlainTextEdit*>(current) != nullptr ||
                        (current && current->property("hayEditor").toBool());
        // Documents owned by another plugin (graph script tabs) get the text
        // commands, but only their owner may save them as a file or close them.
        bool isOwnDocument = isEditor && current &&
            !current->property("econographCanvas").isValid();
        bool hasTabs = tabs && tabs->count() > 0;
        auto* reg = &host_->shell()->menuRegistry();
        const char* editItems[] = {
            "EDIT/undo", "EDIT/redo", "EDIT/cut", "EDIT/copy", "EDIT/paste",
            "EDIT/find", "EDIT/replace"};
        for (const char* id : editItems) {
            if (auto* a = reg->action(id)) a->setEnabled(isEditor);
        }
        const char* fileItems[] = {"FILE/SAVE", "FILE/SAVE_AS"};
        for (const char* id : fileItems) {
            if (auto* a = reg->action(id)) a->setEnabled(isOwnDocument);
        }
        const char* viewItems[] = {"VIEW/ZOOMIN", "VIEW/ZOOMOUT", "VIEW/ZOOMRESET"};
        for (const char* id : viewItems) {
            if (auto* a = reg->action(id)) a->setEnabled(hasTabs);
        }
        // Keep app.open on the document of the focused pane, including after
        // a tab is dragged between center panes (the tab's own connection is
        // bound to the pane where it was created).
        if (isOwnDocument && current) {
            if (auto* editor = dynamic_cast<EditorWidget*>(current)) {
                const QString path = editor->documentPath();
                if (!path.isEmpty() && path != lastPublished_) {
                    lastPublished_ = path;
                    host_->ensure_channel("app.open")
                        ->set_content(path.toStdString());
                }
            }
        }
    }

public:
    void initialize(HostContext* host) override {
        if (!host)
            return;
        host_ = host;
        if (host->shell()) {
            qnesto::code_editor::setEditorAppearance(
                host->shell()->themeAppearance()
                    .value(QStringLiteral("editor")).toObject());
        }
#ifndef Q_MOC_RUN
        controller_ = new EditorFileController;
        controller_->host = host;
        controller_->initDebug();
        controller_->onStateChanged = [this]() { updateMenuState(); };
#if QNESTO_HAS_REFLECTION
        if (host->shell()) host->shell()->menuRegistry().registrar(*controller_);
#else
        if (host->shell()) controller_->registerStatic(host);
#endif
#endif
        host->ensure_channel("app.open");
        if (host->shell()) {
            host->shell()->addConsoleRevealHandler([this]() {
#ifndef Q_MOC_RUN
                if (controller_) controller_->restoreDebugConsole();
#endif
            });
            if (QObject* theme = host->shell()->themeObject())
                QObject::connect(theme, SIGNAL(themeChanged()), this,
                                 SLOT(onThemeChanged()));
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("editor.file"),
                [host](const QJsonObject& state) -> QWidget* {
                    const QString path = state.value(QStringLiteral("path")).toString();
                    if (!path.isEmpty()) {
                        if (!QFileInfo::exists(path)) return nullptr;
                        return new EditorWidget(host, path);
                    }
                    return new EditorWidget(host, QString(),
                                            state.value(QStringLiteral("text")).toString());
                });
        }
        // Update menu enabled state when tabs close or the active tab changes
        // Direct: the slot inspects the closing widget. A queued delivery can
        // arrive after the owning plugin has deleted it (for example when a
        // graph project closes while a graph panel is open).
        bool connOk = QObject::connect(host->shell()->window(),
                                       SIGNAL(tabClosed(QWidget*)),
                                       this, SLOT(handleTabClosed(QWidget*)),
                                       Qt::DirectConnection);
        (void)connOk;
        if (auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center())) {
            QObject::connect(tabs, &QTabWidget::currentChanged, this,
                             [this](int) { updateMenuState(); });
        }
        open_connection_ = host->bus()->subscribe(
            "app.open",
            std::make_shared<PathRelay>([this, host](const QString& payload) {
                const QString path = payload;
                if (path.isEmpty())
                    return;
                auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
                if (tabs) {
                    for (int i = 0; i < tabs->count(); ++i) {
                        if (tabs->tabText(i).remove(" *") == QFileInfo(path).fileName()) {
                            tabs->setCurrentIndex(i);
                            return;
                        }
                    }
                }
                host->shell()->addTopComponent("center", new EditorWidget(host, path),
                                                QFileInfo(path).fileName(),
                                                qnesto::sdk::caps::Closeable);
                updateMenuState();
            }));

        // Delayed menu state update (menu is built after plugins init)
        QTimer::singleShot(100, this, [this]() { updateMenuState(); });
    }

private:
    HostContext* host_ = nullptr;
#ifndef Q_MOC_RUN
    EditorFileController* controller_ = nullptr;
#endif
    Connection open_connection_;
    QString lastPublished_;
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_editor() {
    return new EditorPlugin;
}
#endif

#include "editor.moc"
