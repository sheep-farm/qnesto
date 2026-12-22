// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QMainWindow>
#include <QWidget>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QScrollBar>
#include <map>
#include <cstring>
#include <cmath>
#include <cctype>
#include <algorithm>
#include "econograph_codeeditor.h"
#include <QTabWidget>
#include <QApplication>
#include <QCoreApplication>
#include <QStatusBar>
#include <QTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QSettings>
#include <QJsonObject>
#include <QUuid>
#include <QDir>
#include <QTemporaryFile>
#include <QFont>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QPointer>
#include <QTreeWidget>
#include <QSplitter>
#include <QHeaderView>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QTextStream>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QSpinBox>
#include <set>
#include <QVariant>
#include <any>
#include <memory>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_topcomponent.h"

#include "econograph_engine.h"
#include "econograph_theme.h"
#include "econograph_liveview.h"
#include "econograph_graphview.h"
#include "econograph_canvas.h"
#include "../common/hay_debug_session.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::MenuAction;
using qnesto::sdk::TopComponent;
#if QNESTO_HAS_REFLECTION
using qnesto::sdk::register_top_components;
#endif

namespace {

// Reads the project path passed positionally to the QNEsto host process.
// The shell deliberately does not know about Econograph project files, so
// the plugin resolves its own command-line argument (and only .json/.sim
// project paths; .png remains the host's screenshot positional).
QString projectPathFromCommandLine() {
    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args.at(i);
        if (arg == QLatin1String("--plugin-dir") ||
            arg == QLatin1String("--plugins-dir")) {
            ++i; // skip the option value
            continue;
        }
        if (arg.startsWith(QLatin1String("--plugin-dir=")) ||
            arg.startsWith(QLatin1String("--plugins-dir=")))
            continue;
        if (arg.startsWith(QLatin1Char('-')))
            continue;
        if (arg.endsWith(QLatin1String(".png"), Qt::CaseInsensitive))
            continue;
        if (arg.endsWith(QLatin1String(".json"), Qt::CaseInsensitive) ||
            arg.endsWith(QLatin1String(".sim"), Qt::CaseInsensitive))
            return QFileInfo(arg).absoluteFilePath();
    }
    return {};
}

struct NodeScriptDebugHandle : public econograph::ScriptDebugHandle {
    explicit NodeScriptDebugHandle(std::function<void()> fn)
        : cancelCallback(std::move(fn)) {}
    void cancel() override {
        if (cancelCallback) cancelCallback();
    }
    std::function<void()> cancelCallback;
};

struct EconographController {
    HostContext* host = nullptr;

    // Clipboard for copy/paste within same project
    struct ClipboardNode {
        econograph::NodeType type;
        std::string title;
        std::string script;
        int nIn, nOut;
        std::vector<std::string> inLabels, outLabels;
        std::vector<double> inDefaults;
        float x, y;
    };
    std::vector<ClipboardNode> clipboard;
    struct ClipboardEdge {
        int fromIndex, fromPort, toIndex, toPort;
    };
    std::vector<ClipboardEdge> clipboardEdges;
    QPointer<econograph::GraphCanvas> clipboardOwner;
    bool clipboardIsCut = false;
    bool consoleShownThisRun_ = false;

    QString projectLabel(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return QStringLiteral("Graph");
        for (QTabWidget* tabs : allTabWidgets()) {
            const int idx = tabs->indexOf(canvas);
            if (idx < 0) continue;
            QString text = tabs->tabText(idx);
            if (text.endsWith(QStringLiteral(" *")))
                text.chop(2);
            return text;
        }
        if (!canvas->projectPath().isEmpty())
            return QFileInfo(canvas->projectPath()).completeBaseName();
        return QStringLiteral("Untitled");
    }

    QString projectIdFor(econograph::GraphCanvas* canvas) const {
        return canvas ? canvas->property("econographProjectId").toString() : QString();
    }

    // Tabs and canvases can live in any workspace window; searches for
    // existing views/projects must cross top-level windows to avoid creating
    // duplicates when F5 runs in a different window.
    QList<QTabWidget*> allTabWidgets() const {
        QList<QTabWidget*> result;
        for (QWidget* top : QApplication::topLevelWidgets()) {
            if (!top) continue;
            result.append(top->findChildren<QTabWidget*>());
            if (auto* self = qobject_cast<QTabWidget*>(top)) result.append(self);
        }
        return result;
    }

    QList<econograph::GraphCanvas*> allProjectCanvases() const {
        QList<econograph::GraphCanvas*> result;
        for (QWidget* top : QApplication::topLevelWidgets()) {
            if (!top) continue;
            for (econograph::GraphCanvas* canvas :
                 top->findChildren<econograph::GraphCanvas*>()) {
                if (canvas && !result.contains(canvas)) result.append(canvas);
            }
        }
        return result;
    }

    static void focusExistingTab(QTabWidget* owner, int index, QWidget* page) {
        if (!owner || index < 0) return;
        if (QWidget* window = owner->window()) {
            window->show();
            window->raise();
            window->activateWindow();
        }
        owner->setCurrentIndex(index);
        owner->setFocus(Qt::OtherFocusReason);
        if (page) page->setFocus(Qt::OtherFocusReason);
    }

    econograph::GraphCanvas* canvasForProjectId(const QString& id) const {
        if (id.isEmpty()) return nullptr;
        for (QWidget* top : QApplication::topLevelWidgets()) {
            if (!top) continue;
            for (econograph::GraphCanvas* canvas :
                 top->findChildren<econograph::GraphCanvas*>()) {
                if (projectIdFor(canvas) == id) return canvas;
            }
        }
        return nullptr;
    }

    void tagProjectCanvas(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return;
        const QString type = QStringLiteral("econograph.project");
        const QString id = projectIdFor(canvas);
        const QString path = canvas->projectPath();
        host->shell()->setWorkspaceState(
            canvas, QJsonObject{{QStringLiteral("type"), type},
                                {QStringLiteral("projectId"), id},
                                {QStringLiteral("path"), path}});
        QPointer<econograph::GraphCanvas> guard(canvas);
        host->shell()->setWorkspaceStateCapture(canvas, [guard]() {
            if (!guard || !guard->graph()) return QJsonObject{};
            // An untitled project whose changes were discarded on close must
            // not be restored from the workspace snapshot next launch.
            if (guard->property("econographDiscardOnClose").toBool())
                return QJsonObject{};
            const QString path = guard->projectPath();
            QJsonObject state{
                {QStringLiteral("type"), QStringLiteral("econograph.project")},
                {QStringLiteral("projectId"),
                 guard->property("econographProjectId").toString()},
                {QStringLiteral("path"), path}};
            if (path.isEmpty())
                state[QStringLiteral("graph")] = guard->graph()->toJson();
            return state;
        });
    }

    QWidget* makeDataFrameView(econograph::GraphCanvas* canvas, int nodeId,
                               int port, const QString& title, bool chart = false,
                               int maxRows = 5000) {
        if (!canvas || !host || !host->shell()) return nullptr;
        auto* page = econograph::createLiveDataFrameView(
            canvas, nodeId, port, title, chart, maxRows);
        if (!page) return nullptr;
        page->setProperty("econographDataFrameTitle", title);
        host->shell()->setWorkspaceState(
            page, QJsonObject{
                      {QStringLiteral("type"), QStringLiteral("econograph.dataframe")},
                      {QStringLiteral("projectId"), projectIdFor(canvas)},
                      {QStringLiteral("nodeId"), nodeId},
                      {QStringLiteral("port"), port},
                      {QStringLiteral("title"), title},
                      {QStringLiteral("chart"), chart},
                      {QStringLiteral("limit"), maxRows}});
        canvas->refreshObservedOutputs();
        return page;
    }

    QWidget* makeTextView(econograph::GraphCanvas* canvas, int nodeId, int port,
                          const QString& title, bool wrap = false) {
        if (!canvas || !host || !host->shell()) return nullptr;
        auto* page = econograph::createLiveTextView(
            canvas, nodeId, port, title, wrap);
        if (!page) return nullptr;
        page->setProperty("econographTextTitle", title);
        host->shell()->setWorkspaceState(
            page, QJsonObject{
                      {QStringLiteral("type"), QStringLiteral("econograph.text")},
                      {QStringLiteral("projectId"), projectIdFor(canvas)},
                      {QStringLiteral("nodeId"), nodeId},
                      {QStringLiteral("port"), port},
                      {QStringLiteral("title"), title},
                      {QStringLiteral("wrap"), wrap}});
        canvas->refreshObservedOutputs();
        return page;
    }

    QWidget* makeGraphView(econograph::GraphCanvas* canvas, int nodeId,
                           int port) {
        if (!canvas || !host || !host->shell()) return nullptr;
        auto* page = econograph::createLiveGraphView(canvas, nodeId, port);
        host->shell()->setWorkspaceState(
            page, QJsonObject{
                      {QStringLiteral("type"), QStringLiteral("econograph.graph")},
                      {QStringLiteral("projectId"), projectIdFor(canvas)},
                      {QStringLiteral("nodeId"), nodeId},
                      {QStringLiteral("port"), port}});
        canvas->refreshObservedOutputs();
        return page;
    }

    void applyConsoleAppearance(QWidget* page) {
        if (!page) return;
        auto* log = page->findChild<QPlainTextEdit*>();
        if (!log) return;
        const QJsonObject style =
            econograph::theme::appearanceSection("console");
        log->setFont(econograph::theme::consoleFont(style));
        log->setStyleSheet(
            econograph::theme::consoleStyleSheet(log->palette(), style));
        page->setStyleSheet(
            QStringLiteral("#econographConsolePage { background: %1; }")
                .arg(econograph::theme::cssColor(
                    econograph::theme::consoleBackground(log->palette(), style))));
    }

    void applyTheme() {
        for (QWidget* widget : QApplication::allWidgets()) {
            if (!widget) continue;
            if (widget->property("econographLog").toBool()) {
                applyConsoleAppearance(widget);
            } else if (auto* editor = dynamic_cast<CodeEditor*>(widget)) {
                editor->applyAppearance();
            } else if (auto* textView = dynamic_cast<econograph::LiveTextView*>(widget)) {
                textView->refreshAppearance();
            } else if (auto* canvas = qobject_cast<econograph::GraphCanvas*>(widget)) {
                canvas->refreshAppearance();
            }
        }
    }

    QString outputTitle(const econograph::Node& node, int port) const {
        QString title = node.title.empty()
            ? QStringLiteral("node")
            : QString::fromStdString(node.title);
        if (port < (int)node.outLabels.size() && !node.outLabels[port].empty())
            title += QStringLiteral(" / %1")
                         .arg(QString::fromStdString(node.outLabels[port]));
        return title;
    }

    void openGraphView(econograph::GraphCanvas* source, int nodeId, int port,
                       bool focus = true) {
        if (!host || !host->shell() || !source) return;
        auto* graph = source->graph();
        auto* node = graph ? graph->find(nodeId) : nullptr;
        if (!node || port < 0 || port >= (int)node->outGraphs.size() ||
            !node->outGraphs[port].present)
            return;
        // One graph tab per (canvas, node, output) across every workspace
        // window: focus/find an existing tab instead of opening duplicates.
        for (QTabWidget* owner : allTabWidgets()) {
            for (int i = 0; i < owner->count(); ++i) {
                QWidget* page = owner->widget(i);
                if (!page || !page->property("econographGraphView").toBool())
                    continue;
                if (page->property("econographCanvas").value<QObject*>() == source &&
                    page->property("econographGraphNode").toInt() == nodeId &&
                    page->property("econographGraphPort").toInt() == port) {
                    if (focus) focusExistingTab(owner, i, page);
                    return;
                }
            }
        }
        const econograph::GraphSpec& spec = node->outGraphs[port];
        QString title = spec.labs.value(QStringLiteral("title")).toString();
        if (title.isEmpty()) title = outputTitle(*node, port);
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* previous = (tabs && !focus) ? tabs->currentWidget() : nullptr;
        auto* page = makeGraphView(source, nodeId, port);
        if (!page) return;
        host->shell()->addTopComponent("center", page,
                                       title + QStringLiteral(" (graph)"),
                                       qnesto::sdk::caps::Closeable);
        source->refreshObservedOutputs();
        if (previous && tabs && tabs->indexOf(previous) >= 0)
            tabs->setCurrentWidget(previous);
    }

    // Opens graph tabs for the @GRAPH outputs of a node once that node has
    // executed (F5 opens as the run progresses, debug opens step by step).
    // Background opening keeps the project canvas active during the run.
    void openGraphViewsForNode(econograph::GraphCanvas* source, int nodeId) {
        if (!source || !source->graph() || !host || !host->shell()) return;
        const econograph::Node* node = source->graph()->find(nodeId);
        if (!node) return;
        for (int port = 0; port < (int)node->outGraphs.size(); ++port) {
            if (node->outGraphs[port].present)
                openGraphView(source, nodeId, port, false);
        }
    }

    // One DataFrame view tab per (canvas, node, port, view mode, title,
    // row limit) across every workspace window. Re-running a node focuses
    // nothing in background mode and never duplicates the tab.
    void openDataFrameView(econograph::GraphCanvas* source, int nodeId, int port,
                           const QString& title, bool chart, int maxRows,
                           bool focus = true) {
        if (!host || !host->shell() || !source) return;
        auto* graph = source->graph();
        const econograph::Node* node = graph ? graph->find(nodeId) : nullptr;
        if (!node || port < 0 || port >= (int)node->outputs.size()) return;
        for (QTabWidget* owner : allTabWidgets()) {
            for (int i = 0; i < owner->count(); ++i) {
                QWidget* page = owner->widget(i);
                if (!page || !page->property("econographDataFrameView").toBool())
                    continue;
                if (page->property("econographCanvas").value<QObject*>() == source &&
                    page->property("econographDataFrameNode").toInt() == nodeId &&
                    page->property("econographDataFramePort").toInt() == port &&
                    page->property("econographDataFrameChart").toBool() == chart &&
                    page->property("econographDataFrameMaxRows").toInt() == maxRows &&
                    page->property("econographDataFrameTitle").toString() == title) {
                    if (focus) focusExistingTab(owner, i, page);
                    return;
                }
            }
        }
        const QString label = title.isEmpty() ? outputTitle(*node, port) : title;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* previous = (tabs && !focus) ? tabs->currentWidget() : nullptr;
        auto* page = makeDataFrameView(source, nodeId, port, label, chart, maxRows);
        if (!page) return;
        host->shell()->addTopComponent(
            "center", page,
            label + (chart ? QStringLiteral(" (chart)") : QStringLiteral(" (table)")),
            qnesto::sdk::caps::Closeable);
        source->refreshObservedOutputs();
        if (previous && tabs && tabs->indexOf(previous) >= 0)
            tabs->setCurrentWidget(previous);
    }

    void openDataFrameViewsForNode(econograph::GraphCanvas* source, int nodeId) {
        if (!source || !source->graph() || !host || !host->shell()) return;
        const econograph::Node* node = source->graph()->find(nodeId);
        if (!node) return;
        for (const econograph::DataFrameViewSpec& spec : node->dataFrameViews) {
            if (!spec.error.isEmpty() || spec.port < 0 ||
                spec.port >= (int)node->outputs.size())
                continue;
            const econograph::PortValue& value = node->outputs[spec.port];
            if (!value.hasValue ||
                value.kind != econograph::PortKind::DataFrame)
                continue;
            const QString title = spec.title.isEmpty()
                ? outputTitle(*node, spec.port) : spec.title;
            openDataFrameView(source, nodeId, spec.port, title, spec.chart,
                              spec.limit, false);
        }
    }

    void openTextView(econograph::GraphCanvas* source, int nodeId, int port,
                      const QString& title, bool wrap, bool focus = true) {
        if (!host || !host->shell() || !source) return;
        auto* graph = source->graph();
        const econograph::Node* node = graph ? graph->find(nodeId) : nullptr;
        if (!node || port < 0 || port >= (int)node->outputs.size()) return;
        for (QTabWidget* owner : allTabWidgets()) {
            for (int i = 0; i < owner->count(); ++i) {
                QWidget* page = owner->widget(i);
                if (!page || !page->property("econographTextView").toBool())
                    continue;
                if (page->property("econographCanvas").value<QObject*>() == source &&
                    page->property("econographTextNode").toInt() == nodeId &&
                    page->property("econographTextPort").toInt() == port &&
                    page->property("econographTextWrap").toBool() == wrap &&
                    page->property("econographTextTitle").toString() == title) {
                    if (focus) focusExistingTab(owner, i, page);
                    return;
                }
            }
        }
        const QString label = title.isEmpty() ? outputTitle(*node, port) : title;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* previous = (tabs && !focus) ? tabs->currentWidget() : nullptr;
        auto* page = makeTextView(source, nodeId, port, label, wrap);
        if (!page) return;
        host->shell()->addTopComponent(
            "center", page, label + QStringLiteral(" (text)"),
            qnesto::sdk::caps::Closeable);
        source->refreshObservedOutputs();
        if (previous && tabs && tabs->indexOf(previous) >= 0)
            tabs->setCurrentWidget(previous);
    }

    void openTextViewsForNode(econograph::GraphCanvas* source, int nodeId) {
        if (!source || !source->graph() || !host || !host->shell()) return;
        const econograph::Node* node = source->graph()->find(nodeId);
        if (!node) return;
        for (const econograph::TextViewSpec& spec : node->textViews) {
            if (!spec.error.isEmpty() || spec.port < 0 ||
                spec.port >= (int)node->outputs.size())
                continue;
            const econograph::PortValue& value = node->outputs[spec.port];
            if (!value.hasValue || value.kind != econograph::PortKind::Text)
                continue;
            const QString title = spec.title.isEmpty()
                ? outputTitle(*node, spec.port) : spec.title;
            openTextView(source, nodeId, spec.port, title, spec.wrap, false);
        }
    }

    QWidget* graphLogPageForProject(const QString& projectId) const {
        if (projectId.isEmpty()) return nullptr;
        for (QWidget* top : QApplication::topLevelWidgets()) {
            if (!top) continue;
            for (QWidget* page : top->findChildren<QWidget*>()) {
                if (page->property("econographLog").toBool() &&
                    page->property("econographProjectId").toString() == projectId)
                    return page;
            }
        }
        return nullptr;
    }

    QWidget* createGraphLogPage(const QString& projectId) {
        if (!host || !host->shell()) return nullptr;
        auto* page = new QWidget;
        page->setObjectName(QStringLiteral("econographConsolePage"));
        page->setProperty("econographLog", true);
        page->setProperty("econographProjectId", projectId);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* log = new QPlainTextEdit(page);
        log->setReadOnly(true);
        log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(log);
        host->shell()->setWorkspaceState(
            page, QJsonObject{{QStringLiteral("type"), QStringLiteral("econograph.log")},
                              {QStringLiteral("projectId"), projectId}});
        QPointer<QPlainTextEdit> logGuard(log);
        host->shell()->setWorkspaceStateCapture(page, [logGuard, projectId]() {
            return QJsonObject{
                {QStringLiteral("type"), QStringLiteral("econograph.log")},
                {QStringLiteral("projectId"), projectId},
                {QStringLiteral("text"), logGuard ? logGuard->toPlainText() : QString()}};
        });
        applyConsoleAppearance(page);
        return page;
    }

    // Every project owns one Console tab in the bottom panel. The tab is
    // created with the project (and restored from its workspace state) so
    // logs from different projects never mix.
    QWidget* ensureProjectConsole(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return nullptr;
        const QString projectId = projectIdFor(canvas);
        if (projectId.isEmpty()) return nullptr;
        QWidget* page = graphLogPageForProject(projectId);
        if (!page) {
            page = createGraphLogPage(projectId);
            if (!page) return nullptr;
            const QString label = projectLabel(canvas);
            host->shell()->addBottomWidgetFor(
                canvas, page, label + QStringLiteral(" (Console)"), 1 | 2);
        }
        page->setProperty("econographCanvas",
                          QVariant::fromValue<QObject*>(canvas));
        applyConsoleAppearance(page);
        return page;
    }

    bool consolePageAttached(QWidget* page) const {
        if (!page) return false;
        for (QTabWidget* owner : allTabWidgets()) {
            if (owner && owner->indexOf(page) >= 0) return true;
        }
        return false;
    }

    // Reattaches a project's Console tab after an explicit View > Toggle
    // Console request. Automatic log output never calls this while the user
    // has explicitly closed the Console.
    void restoreProjectConsole(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return;
        QWidget* page = ensureProjectConsole(canvas);
        if (!page) return;
        if (!consolePageAttached(page)) {
            const QString title =
                projectLabel(canvas) + QStringLiteral(" (Console)");
            host->shell()->addBottomWidgetFor(canvas, page, title, 1 | 2);
            for (QTabWidget* owner : allTabWidgets()) {
                const int idx = owner ? owner->indexOf(page) : -1;
                if (idx >= 0) {
                    owner->setCurrentWidget(page);
                    break;
                }
            }
        }
        applyConsoleAppearance(page);
    }

    econograph::GraphCanvas* activeProjectCanvasForConsole() const {
        if (!host || !host->shell()) return nullptr;
        QWidget* center = host->shell()->center();
        auto* tabs = qobject_cast<QTabWidget*>(center);
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        if (auto* canvas = qobject_cast<econograph::GraphCanvas*>(current))
            return canvas;
        if (current) {
            auto* canvas = qobject_cast<econograph::GraphCanvas*>(
                current->property("econographCanvas").value<QObject*>());
            if (canvas) return canvas;
        }
        if (QWidget* window = host->shell()->window()) {
            for (econograph::GraphCanvas* canvas :
                 window->findChildren<econograph::GraphCanvas*>()) {
                if (canvas) return canvas;
            }
        }
        return nullptr;
    }

    void restoreActiveProjectConsole() {
        if (econograph::GraphCanvas* canvas = activeProjectCanvasForConsole())
            restoreProjectConsole(canvas);
    }

    void updateProjectConsoleTitle(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return;
        const QString projectId = projectIdFor(canvas);
        QWidget* page = graphLogPageForProject(projectId);
        if (!page) return;
        const QString title = projectLabel(canvas) + QStringLiteral(" (Console)");
        for (QTabWidget* tabs : allTabWidgets()) {
            const int idx = tabs->indexOf(page);
            if (idx >= 0) {
                tabs->setTabText(idx, title);
                tabs->setTabToolTip(idx, canvas->projectPath());
            }
        }
    }

    QWidget* restoreGraphLog(const QJsonObject& state) {
        QString projectId = state.value(QStringLiteral("projectId")).toString();
        if (projectId.isEmpty()) {
            // Migrate a legacy single global Graph log into the first restored
            // project's own Console tab.
            for (QWidget* top : QApplication::topLevelWidgets()) {
                if (!top) continue;
                for (econograph::GraphCanvas* canvas :
                     top->findChildren<econograph::GraphCanvas*>()) {
                    projectId = projectIdFor(canvas);
                    if (!projectId.isEmpty()) break;
                }
                if (!projectId.isEmpty()) break;
            }
        }
        const QString text = state.value(QStringLiteral("text")).toString();
        if (QWidget* existing = graphLogPageForProject(projectId)) {
            if (auto* log = existing->findChild<QPlainTextEdit*>())
                log->setPlainText(text);
            return nullptr; // already attached by restoreProject/ensureProjectConsole
        }
        QWidget* page = createGraphLogPage(projectId);
        if (page) {
            if (auto* canvas = canvasForProjectId(projectId)) {
                page->setProperty("econographCanvas",
                                  QVariant::fromValue<QObject*>(canvas));
            }
            applyConsoleAppearance(page);
            if (auto* log = page->findChild<QPlainTextEdit*>())
                log->setPlainText(text);
        }
        return page;
    }

    void appendGraphLog(econograph::GraphCanvas* canvas, const QString& text) {
        if (!host || !host->shell()) return;
        QWidget* page = ensureProjectConsole(canvas);
        if (!page) return;
        auto* log = page->findChild<QPlainTextEdit*>();
        if (!log) return;
        log->appendPlainText(text);
        if (!consoleShownThisRun_) {
            consoleShownThisRun_ = true;
            host->shell()->showConsoleFor(canvas);
        }
    }

    // Closes script editors, @GRAPH/@DATAFRAME/@TEXT views and any other tab
    // tied to this project canvas across all workspace windows. The project
    // canvas itself is already being closed by the caller.
    void closeProjectViews(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return;
        QList<QPointer<QWidget>> related;
        const QString projectId = projectIdFor(canvas);
        for (QTabWidget* owner : allTabWidgets()) {
            for (int i = 0; i < owner->count(); ++i) {
                QWidget* page = owner->widget(i);
                if (!page || page == canvas) continue;
                if (page->property("econographCanvas").value<QObject*>() == canvas ||
                    (page->property("econographLog").toBool() &&
                     !projectId.isEmpty() &&
                     page->property("econographProjectId").toString() == projectId))
                    related.append(page);
            }
        }
        // A Console tab the user explicitly closed is detached from every tab
        // widget but kept alive for explicit reopening; include it here too.
        if (QWidget* hiddenLog = graphLogPageForProject(projectId)) {
            bool alreadyListed = false;
            for (const QPointer<QWidget>& page : related) {
                if (page == hiddenLog) { alreadyListed = true; break; }
            }
            if (!alreadyListed) related.append(hiddenLog);
        }
        for (const QPointer<QWidget>& page : related) {
            if (!page) continue;
            const bool logPage = page->property("econographLog").toBool();
            if (consolePageAttached(page.data())) {
                if (logPage)
                    page->setProperty("econographDiscardLogOnClose", true);
                host->shell()->closeTab(page);
            } else if (logPage) {
                page->deleteLater();
            }
        }
    }

    void updateProjectTabTitle(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return;
        const QString base = canvas->projectPath().isEmpty()
            ? projectLabel(canvas)
            : QFileInfo(canvas->projectPath()).completeBaseName();
        const QString title = base +
            (canvas->isModified() ? QStringLiteral(" *") : QString());
        for (QTabWidget* tabs : allTabWidgets()) {
            const int idx = tabs->indexOf(canvas);
            if (idx < 0) continue;
            tabs->setTabText(idx, title);
            tabs->setTabToolTip(idx, canvas->projectPath());
        }
        updateProjectConsoleTitle(canvas);
    }

    void renameTab(econograph::GraphCanvas* canvas, const QString& path) {
        Q_UNUSED(path);
        updateProjectTabTitle(canvas);
    }

    bool autoSaveEnabled() const {
        QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
        return settings.value(QStringLiteral("autoSave"), false).toBool();
    }

    void setAutoSaveEnabled(bool enabled) {
        QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
        settings.setValue(QStringLiteral("autoSave"), enabled);
        settings.sync();
        if (enabled) {
            for (econograph::GraphCanvas* canvas : allProjectCanvases()) {
                if (!canvas || canvas->projectPath().isEmpty() ||
                    !canvas->isModified())
                    continue;
                saveProjectFor(canvas);
            }
        }
        updateMenuState();
    }

    void scheduleAutoSave(econograph::GraphCanvas* canvas) {
        if (!canvas || !autoSaveEnabled() || canvas->projectPath().isEmpty() ||
            !canvas->isModified())
            return;
        if (auto* timer = canvas->findChild<QTimer*>(
                QStringLiteral("econographAutoSaveTimer")))
            timer->start();
    }

    void handleGraphChanged(econograph::GraphCanvas* canvas) {
        if (!canvas) return;
        canvas->setProperty("econographDiscardOnClose", false);
        updateProjectTabTitle(canvas);
        scheduleAutoSave(canvas);
    }

    // Returns true when the project may close (saved, discarded, or already
    // clean). The " *" title marker is the same modified state checked here.
    bool confirmCloseProject(econograph::GraphCanvas* canvas) {
        if (!canvas || !canvas->graph()) return true;
        canvas->setProperty("econographDiscardOnClose", false);
        if (autoSaveEnabled() && !canvas->projectPath().isEmpty() &&
            canvas->isModified())
            saveProjectFor(canvas);
        if (!canvas->isModified()) return true;

        const QString label = projectLabel(canvas);
        QWidget* parent = canvas->window();
        if (!parent && host && host->shell()) parent = host->shell()->window();
        QMessageBox box(parent);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("Save Changes"));
        box.setText(QStringLiteral(
            "Do you want to save the changes to \"%1\"?").arg(label));
        box.setInformativeText(QStringLiteral(
            "Your changes will be lost if you don't save them."));
        QPushButton* save = box.addButton(QMessageBox::Save);
        QPushButton* discard = box.addButton(QMessageBox::Discard);
        QPushButton* cancel = box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(save);
        box.setEscapeButton(cancel);
        box.exec();
        if (box.clickedButton() == save) {
            saveProjectFor(canvas);
            return !canvas->isModified();
        }
        if (box.clickedButton() == discard) {
            if (canvas->projectPath().isEmpty())
                canvas->setProperty("econographDiscardOnClose", true);
            return true;
        }
        return false;
    }

    QStringList recentProjectPaths() const {
        QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
        QStringList stored = settings.value(QStringLiteral("recentProjects")).toStringList();
        const QString last = settings.value(QStringLiteral("lastFile")).toString();
        // Migration for older configurations that only stored lastFile.
        if (!settings.contains(QStringLiteral("recentProjects")) &&
            !last.isEmpty() && !stored.contains(last))
            stored.prepend(last);
        QStringList result;
        for (const QString& raw : stored) {
            if (raw.trimmed().isEmpty()) continue;
            const QString path = QFileInfo(raw).absoluteFilePath();
            if (!QFileInfo::exists(path) || result.contains(path)) continue;
            result.append(path);
            if (result.size() >= 12) break;
        }
        return result;
    }

    void rememberRecentProject(const QString& rawPath) {
        if (rawPath.trimmed().isEmpty()) return;
        const QString path = QFileInfo(rawPath).absoluteFilePath();
        QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
        QStringList recent = settings.value(QStringLiteral("recentProjects")).toStringList();
        recent.removeAll(path);
        recent.prepend(path);
        while (recent.size() > 12) recent.removeLast();
        settings.setValue(QStringLiteral("recentProjects"), recent);
        settings.setValue(QStringLiteral("lastFile"), path);
    }

    void clearRecentProjects() {
        QSettings settings(QStringLiteral("QNEsto"), QStringLiteral("Econograph"));
        settings.remove(QStringLiteral("recentProjects"));
        settings.remove(QStringLiteral("lastFile"));
        settings.sync();
    }

    // Saving is always scoped to one project. The file path lives on its
    // canvas, so two open projects can be saved independently.
    bool saveProjectFor(econograph::GraphCanvas* canvas) {
        if (!canvas || !canvas->graph()) return false;
        QString path = canvas->projectPath();
        if (path.isEmpty()) return saveProjectAsFor(canvas);
        if (!canvas->graph()->saveToFile(path)) {
            if (host && host->shell() && host->shell()->window())
                host->shell()->window()->statusBar()->showMessage(
                    QStringLiteral("Cannot save project %1").arg(path), 5000);
            return false;
        }
        canvas->markSaved();
        canvas->setProperty("econographDiscardOnClose", false);
        renameTab(canvas, path);
        rememberRecentProject(path);
        return true;
    }

    bool saveProjectAsFor(econograph::GraphCanvas* canvas) {
        if (!canvas || !canvas->graph() || !host || !host->shell())
            return false;
        QSettings settings("QNEsto", "Econograph");
        // lastFile only seeds the dialog directory; it is not a save target.
        QString last = settings.value("lastFile").toString();
        QString startDir = last.isEmpty() ? QString() : QFileInfo(last).absolutePath();
        QWidget* parent = canvas->window();
        if (!parent) parent = host->shell()->window();
        QString path = QFileDialog::getSaveFileName(
            parent, "Save Project As", startDir,
            "Graph Files (*.json);;All Files (*)");
        if (path.isEmpty()) return false;
        if (!canvas->graph()->saveToFile(path)) {
            if (host && host->shell() && host->shell()->window())
                host->shell()->window()->statusBar()->showMessage(
                    QStringLiteral("Cannot save project %1").arg(path), 5000);
            return false;
        }
        canvas->setProjectPath(path);
        canvas->markSaved();
        canvas->setProperty("econographDiscardOnClose", false);
        settings.setValue("lastFile", path);
        rememberRecentProject(path);
        renameTab(canvas, path);
        return true;
    }

    // The project the user is looking at: the current canvas, or the canvas
    // that owns the current script editor tab.
    econograph::GraphCanvas* activeCanvas() {
        if (!host || !host->shell()) return nullptr;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return nullptr;
        QWidget* current = tabs->currentWidget();
        if (auto* c = qobject_cast<econograph::GraphCanvas*>(current))
            return c;
        if (current) {
            if (auto* c = qobject_cast<econograph::GraphCanvas*>(
                    current->property("econographCanvas").value<QObject*>()))
                return c;
        }
        return nullptr;
    }
    econograph::Graph* activeGraph() {
        auto* c = activeCanvas();
        return c ? c->graph() : nullptr;
    }

    CodeEditor* activeScriptEditor() {
        if (!host || !host->shell()) return nullptr;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        if (!current || !current->property("econographScriptEditor").toBool())
            return nullptr;
        return dynamic_cast<CodeEditor*>(current);
    }

    // ------------------------------------------------------- script debugger
    std::unique_ptr<HayDebugSession> debug_;
    QPointer<CodeEditor> debugEditor_;
    QPointer<econograph::GraphCanvas> debugCanvas_;
    QPointer<QTemporaryFile> debugTempFile_;
    int debugNodeId_ = -1;
    QString debugStdout_;
    QString debugStderr_;
    QString debugLastError_;
    bool debugActiveRun_ = false;
    bool debugCancelling_ = false;
    econograph::GraphRunner::ScriptDebugDone debugDone_;

    void initDebug() {
        if (!host || !host->shell()) return;
        debug_ = std::make_unique<HayDebugSession>(host);
        debug_->onStateChanged = [this]() { updateMenuState(); };
        debug_->onOutput = [this](const QString& category, const QString& text) {
            if (!debugActiveRun_) return;
            if (category == QLatin1String("stderr")) debugStderr_ += text;
            else debugStdout_ += text;
        };
        debug_->onTerminated = [this]() { finishNodeDebug(); };
        debug_->onStopped = [this]() { stoppedNodeDebug(); };
        debug_->onFailed = [this](const QString& message) {
            debugLastError_ = message;
        };
    }

    void shutdown() {
        for (econograph::GraphCanvas* canvas : allProjectCanvases())
            if (canvas) canvas->cancelScriptDebug();
        if (debug_) debug_->shutdown();
        clearNodeDebugState();
    }

    void clearNodeDebugState() {
        if (debugTempFile_) {
            delete debugTempFile_.data();
            debugTempFile_ = nullptr;
        }
        debugEditor_ = nullptr;
        debugCanvas_ = nullptr;
        debugNodeId_ = -1;
        debugStdout_.clear();
        debugStderr_.clear();
        debugLastError_.clear();
        debugActiveRun_ = false;
        debugDone_ = nullptr;
    }

    void finishNodeDebug() {
        if (!debugActiveRun_) return;
        auto done = std::move(debugDone_);
        const QString out = debugStdout_;
        const QString err = debugStderr_.trimmed();
        clearNodeDebugState();
        updateMenuState();
        if (done) done(out, err);
    }

    void stoppedNodeDebug() {
        if (!debugActiveRun_) return;
        const bool cancelledByRunner = debugCancelling_;
        QPointer<econograph::GraphCanvas> canvas = debugCanvas_;
        clearNodeDebugState();
        updateMenuState();
        if (!cancelledByRunner && canvas) canvas->stopRun();
    }

    void cancelNodeScriptDebugFromRunner() {
        debugCancelling_ = true;
        if (debug_ && debug_->isActive()) debug_->stop();
        debugCancelling_ = false;
        clearNodeDebugState();
        updateMenuState();
    }

    void stopNodeDebugSession() {
        if (debug_ && debug_->isActive()) {
            debug_->stop();
        } else {
            clearNodeDebugState();
            updateMenuState();
        }
    }

    void debugScriptStart() {
        auto* editor = activeScriptEditor();
        if (!editor) return;
        auto* canvas = qobject_cast<econograph::GraphCanvas*>(
            editor->property("econographCanvas").value<QObject*>());
        const int nodeId = editor->property("econographNodeId").toInt();
        if (!canvas || !canvas->graph()) return;
        econograph::Node* node = canvas->graph()->find(nodeId);
        if (!node || node->type != econograph::NodeType::Script) return;
        if (debug_ && debug_->isActive()) {
            if (debugEditor_ == editor && debugCanvas_ == canvas &&
                debugNodeId_ == nodeId) {
                if (!debug_->isPaused()) return;
                debug_->continueExecution();
                updateMenuState();
                return;
            }
            stopNodeDebugSession();
        }
        if (node->script.empty()) return;
        canvas->setScriptBreakpoints(nodeId, editor->breakpoints());
        if (canvas->isRunning() || canvas->hasSession()) canvas->stopRun();
        canvas->debugScriptNode(nodeId);
        updateMenuState();
    }

    void nodeDebugStep(void (HayDebugSession::*command)()) {
        if (!debug_ || !debug_->isPaused()) return;
        (debug_.get()->*command)();
        updateMenuState();
    }

    void toggleScriptBreakpointAtCursor() {
        auto* editor = activeScriptEditor();
        if (!editor) return;
        editor->toggleBreakpoint(editor->textCursor().blockNumber() + 1);
    }

    bool handleDebugTabClosed(QWidget* widget) {
        if (!widget) return false;
        if (debug_ && debug_->handleTabClosed(widget)) return true;
        if (debug_ && debug_->panelWidget() == widget) {
            stopNodeDebugSession();
            return true;
        }
        if (debugEditor_ && widget == (QWidget*)debugEditor_) {
            stopNodeDebugSession();
            return false;
        }
        if (debugCanvas_ && widget == (QWidget*)debugCanvas_) {
            stopNodeDebugSession();
            return false;
        }
        return false;
    }

    std::shared_ptr<econograph::ScriptDebugHandle> launchNodeScriptDebug(
        econograph::GraphCanvas* canvas, econograph::Node& node,
        const QString&, bool, econograph::GraphRunner::ScriptDebugDone done) {
        if (!canvas || !canvas->graph()) return nullptr;
        if (!debug_) initDebug();
        if (!debug_) return nullptr;
        if (debug_->isActive()) stopNodeDebugSession();
        clearNodeDebugState();
        CodeEditor* editor = openScriptEditor(canvas, node.id);
        if (!editor) return nullptr;

        const int nodeId = node.id;
        std::vector<int> lineMap;
        const std::string program =
            canvas->graph()->scriptProgramForDebug(node, &lineMap);
        auto* temp = new QTemporaryFile(
            QDir::tempPath() + QStringLiteral("/qnesto_debug_XXXXXX.hay"),
            canvas);
        if (!temp->open()) {
            delete temp;
            const QString error =
                QStringLiteral("cannot create temporary debug script");
            QTimer::singleShot(0, canvas, [done, error]() {
                if (done) done(QString(), error);
            });
            return std::make_shared<NodeScriptDebugHandle>([]() {});
        }
        temp->write(program.data(), (qint64)program.size());
        temp->flush();

        const QStringList lines =
            QString::fromStdString(program).split(QLatin1Char('\n'));
        auto sourceMap = std::make_shared<QHash<int, QList<int>>>();
        auto programMap = std::make_shared<QVector<int>>(lineMap.size(), 0);
        for (int i = 0; i < (int)lineMap.size(); ++i) {
            const int source = lineMap[(size_t)i];
            (*programMap)[i] = source;
            if (source <= 0) continue;
            const QString text = i < lines.size() ? lines.at(i) : QString();
            if (text.trimmed().isEmpty()) continue;
            (*sourceMap)[source].append(i + 1);
        }
        debug_->setLineMapping(
            [sourceMap](int line) { return sourceMap->value(line); },
            [programMap](int line) {
                if (line >= 1 && line <= programMap->size()) {
                    const int source = programMap->at(line - 1);
                    return source > 0 ? source : 0;
                }
                return 0;
            });

        debugTempFile_ = temp;
        debugCanvas_ = canvas;
        debugEditor_ = editor;
        debugNodeId_ = nodeId;
        debugActiveRun_ = true;
        debugDone_ = std::move(done);
        debugStdout_.clear();
        debugStderr_.clear();
        debugLastError_.clear();
        debugCancelling_ = false;

        QString workingDir;
        if (!canvas->projectPath().isEmpty())
            workingDir = QFileInfo(canvas->projectPath()).absolutePath();

        const bool started = debug_->start(
            temp->fileName(), editor, editor->breakpoints(), workingDir);
        if (!started) {
            const QString error = debugLastError_.isEmpty()
                ? QStringLiteral("failed to start debugger")
                : debugLastError_;
            auto pendingDone = std::move(debugDone_);
            clearNodeDebugState();
            updateMenuState();
            QTimer::singleShot(0, canvas, [pendingDone, error]() {
                if (pendingDone) pendingDone(QString(), error);
            });
            return std::make_shared<NodeScriptDebugHandle>([]() {});
        }
        updateMenuState();
        return std::make_shared<NodeScriptDebugHandle>([this]() {
            cancelNodeScriptDebugFromRunner();
        });
    }

    void updateMenuState() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        bool hasProject = activeCanvas() != nullptr;
        bool onCanvas = qobject_cast<econograph::GraphCanvas*>(current) != nullptr;
        auto* reg = &host->shell()->menuRegistry();
        // Graph commands belong to Node Graph projects; a pure Hayashi tab
        // keeps the menu bar focused on its own commands.
        reg->setMenuVisible("GRAPH", hasProject);
        // File commands apply to the project shown (canvas or its script tab).
        const char* fileItems[] = {"FILE/SAVE_PROJECT", "FILE/SAVE_PROJECT_AS",
                                   "FILE/EXPORT_HAY", "FILE/CLOSE_PROJECT"};
        for (const char* id : fileItems)
            if (auto* a = reg->action(id)) a->setEnabled(hasProject);
        // Graph commands only apply when a canvas has focus (text editors keep
        // the standard Undo/Cut/Copy/Paste shortcuts for themselves).
        const char* graphItems[] = {
            "FILE/NEW_SCRIPT_NODE",
            "GRAPH/UNDO", "GRAPH/REDO", "GRAPH/CUT", "GRAPH/COPY", "GRAPH/PASTE",
            "GRAPH/SELECT_ALL",
            "GRAPH/ALIGN_BOTTOM", "GRAPH/ALIGN_CENTER_H", "GRAPH/ALIGN_CENTER_V",
            "GRAPH/ALIGN_LEFT", "GRAPH/ALIGN_RIGHT", "GRAPH/ALIGN_TOP",
            "GRAPH/DISTRIBUTE_H", "GRAPH/DISTRIBUTE_V", "GRAPH/RESET",
            "GRAPH/RUN_DIRTY", "GRAPH/SETTINGS"
        };
        for (const char* id : graphItems)
            if (auto* a = reg->action(id)) a->setEnabled(onCanvas);
        auto* canvas = activeCanvas();
        const bool busy = canvas && canvas->isRunning();
        const bool paused = canvas && canvas->hasSession() && !busy;
        if (auto* a = reg->action("GRAPH/RUN")) a->setEnabled(onCanvas && !busy);
        if (auto* a = reg->action("GRAPH/RUN_DIRTY"))
            a->setEnabled(onCanvas && !busy && !paused && canvas &&
                          canvas->hasDirtyNodes());
        if (auto* a = reg->action("GRAPH/DEBUG")) a->setEnabled(onCanvas && !busy);
        if (auto* a = reg->action("GRAPH/STEP")) a->setEnabled(onCanvas && !busy);
        if (auto* a = reg->action("GRAPH/STOP"))
            a->setEnabled(onCanvas && (busy || paused));
        bool hasSelectedNode = false;
        bool hasSelection = false;
        if (canvas) {
            for (QGraphicsItem* item : canvas->scene()->selectedItems()) {
                if (dynamic_cast<econograph::NodeItem*>(item)) {
                    hasSelectedNode = true;
                    hasSelection = true;
                } else if (dynamic_cast<econograph::WireItem*>(item)) {
                    hasSelection = true;
                }
            }
        }
        if (auto* a = reg->action("GRAPH/DELETE"))
            a->setEnabled(onCanvas && hasSelection);
        if (auto* a = reg->action("GRAPH/BREAKPOINT"))
            a->setEnabled(onCanvas && hasSelectedNode);
        if (auto* a = reg->action("GRAPH/RUN_ON_OPEN")) {
            a->setCheckable(true);
            a->setEnabled(hasProject);
            a->setChecked(activeGraph() && activeGraph()->runOnOpen);
        }
        reg->setActionCheckable("FILE/AUTO_SAVE", true);
        reg->setActionChecked("FILE/AUTO_SAVE", autoSaveEnabled());
        static const std::pair<const char*, int> refreshItems[] = {
            {"GRAPH/REFRESH/OFF", 0},
            {"GRAPH/REFRESH/1S", 1000},
            {"GRAPH/REFRESH/2S", 2000},
            {"GRAPH/REFRESH/5S", 5000},
            {"GRAPH/REFRESH/10S", 10000},
            {"GRAPH/REFRESH/30S", 30000},
            {"GRAPH/REFRESH/60S", 60000},
        };
        const int refresh = econograph::LiveGraphView::refreshInterval();
        for (const auto& [id, ms] : refreshItems) {
            if (auto* a = reg->action(id)) {
                a->setCheckable(true);
                a->setChecked(ms == refresh);
            }
        }

        // Node script debugging only applies to a script editor tab (or while
        // a script debug session is paused in the background).
        CodeEditor* scriptEditor = activeScriptEditor();
        econograph::GraphCanvas* scriptCanvas = nullptr;
        econograph::Node* scriptNode = nullptr;
        int scriptNodeId = -1;
        if (scriptEditor) {
            scriptCanvas = qobject_cast<econograph::GraphCanvas*>(
                scriptEditor->property("econographCanvas").value<QObject*>());
            scriptNodeId = scriptEditor->property("econographNodeId").toInt();
            if (scriptCanvas && scriptCanvas->graph())
                scriptNode = scriptCanvas->graph()->find(scriptNodeId);
        }
        const bool nodeDebugActive = debug_ && debug_->isActive();
        const bool nodeDebugPaused = nodeDebugActive && debug_->isPaused();
        const bool nodeDebugRunning = nodeDebugActive && !nodeDebugPaused;
        const bool onDebugNode = scriptEditor && debug_ &&
            debugEditor_ == scriptEditor && debugCanvas_ == scriptCanvas &&
            debugNodeId_ == scriptNodeId;
        const bool canNodeDebug = scriptEditor && scriptCanvas && scriptNode &&
            scriptNode->type == econograph::NodeType::Script &&
            !scriptNode->script.empty() &&
            (!scriptCanvas->isRunning() || onDebugNode);
        reg->setMenuVisible("DEBUG/SCRIPT",
                            scriptEditor != nullptr || nodeDebugActive);
        if (auto* a = reg->action("DEBUG/SCRIPT/START"))
            a->setEnabled(canNodeDebug && !nodeDebugRunning);
        if (auto* a = reg->action("DEBUG/SCRIPT/STOP"))
            a->setEnabled(onDebugNode && nodeDebugActive);
        if (auto* a = reg->action("DEBUG/SCRIPT/NEXT"))
            a->setEnabled(onDebugNode && nodeDebugPaused);
        if (auto* a = reg->action("DEBUG/SCRIPT/STEP_IN"))
            a->setEnabled(onDebugNode && nodeDebugPaused);
        if (auto* a = reg->action("DEBUG/SCRIPT/STEP_OUT"))
            a->setEnabled(onDebugNode && nodeDebugPaused);
        if (auto* a = reg->action("DEBUG/SCRIPT/BREAKPOINT"))
            a->setEnabled(canNodeDebug && !nodeDebugRunning);
    }

    void setRefreshPolicy(int milliseconds) {
        econograph::LiveGraphView::setRefreshPolicy(milliseconds);
        updateMenuState();
    }

public:

    QNESTO_MENU("FILE/NEW_SCRIPT_NODE", "New Script &Node", "Ctrl+Shift+G", 0)
    void newScriptNode() {
        auto* canvas = activeCanvas();
        if (!canvas || !canvas->graph()) return;
        QPointF center = canvas->mapToScene(canvas->viewport()->rect().center());
        int newId = canvas->graph()->addNode(center.x(), center.y(),
                                             econograph::NodeType::Script);
        canvas->rebuildFromGraph();
        for (QGraphicsItem* item : canvas->scene()->items()) {
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(item))
                ni->setSelected(ni->nodeId() == newId);
        }
        canvas->notifyGraphChanged();
    }

    // FILE menu (project-based)
    QNESTO_MENU("FILE/NEW_PROJECT", "&New Project", "Ctrl+Shift+N", 0)
    void newProject() {
        auto* graph = new econograph::Graph();
        if (!createProjectCanvas(graph, "Untitled")) {
            delete graph;   // the canvas owns the graph only once it exists
            return;
        }
        updateMenuState();
    }

    void scheduleRunOnOpen(econograph::GraphCanvas* canvas) {
        if (!canvas || !canvas->graph() || !canvas->graph()->runOnOpen) return;
        QPointer<econograph::GraphCanvas> guard(canvas);
        QTimer::singleShot(0, canvas, [guard]() {
            if (!guard || !guard->graph() || !guard->graph()->runOnOpen) return;
            if (guard->isRunning()) return;
            guard->startRun();
        });
    }

    void openProjectPath(const QString& rawPath) {
        if (!host || !host->shell() || rawPath.isEmpty()) return;
        const QString path = QFileInfo(rawPath).absoluteFilePath();
        // If the project is already open (workspace restore or another tab),
        // focus it instead of creating a duplicate.
        for (QTabWidget* owner : allTabWidgets()) {
            for (int i = 0; i < owner->count(); ++i) {
                auto* existing =
                    qobject_cast<econograph::GraphCanvas*>(owner->widget(i));
                if (!existing || existing->projectPath().isEmpty()) continue;
                if (QFileInfo(existing->projectPath()).absoluteFilePath() != path)
                    continue;
                focusExistingTab(owner, i, existing);
                updateMenuState();
                return;
            }
        }
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;

        // One tab per project: never load over a project that has content.
        // An untouched "Untitled" canvas is reused instead of leaving it
        // behind as an empty tab.
        auto* canvas = qobject_cast<econograph::GraphCanvas*>(tabs->currentWidget());
        bool reusable = canvas && canvas->graph() && canvas->graph()->nodes.empty() &&
                        canvas->projectPath().isEmpty();
        bool created = false;
        if (!reusable) {
            auto* graph = new econograph::Graph();
            canvas = createProjectCanvas(graph, "Untitled");
            if (!canvas) { delete graph; return; }
            created = true;
        }
        if (!canvas->graph()->loadFromFile(path)) {
            if (created) host->shell()->closeTab(canvas);
            if (auto* window = host->shell()->window())
                window->statusBar()->showMessage(
                    QStringLiteral("Cannot open project %1").arg(path), 5000);
            return;
        }
        canvas->setProjectPath(path);
        canvas->rebuildFromGraph();
        canvas->undoStack()->clear();
        canvas->markSaved();
        renameTab(canvas, path);
        if (auto* logPage = graphLogPageForProject(projectIdFor(canvas)))
            applyConsoleAppearance(logPage);
        tabs->setCurrentWidget(canvas);
        rememberRecentProject(path);
        updateMenuState();
        scheduleRunOnOpen(canvas);
    }

    QNESTO_MENU("FILE/RECENT", "Recent Projects", "", 1)
    void recentProjects() {}

    QNESTO_MENU("FILE/OPEN_PROJECT", "&Open Project...", "Ctrl+Shift+O", 1)
    void openProject() {
        if (!host || !host->shell()) return;
        QString path = QFileDialog::getOpenFileName(
            host->shell()->window(), "Open Project", QString(),
            "Graph Files (*.json *.sim);;All Files (*)");
        if (path.isEmpty()) return;
        openProjectPath(path);
    }

    QNESTO_MENU("FILE/SAVE_PROJECT", "&Save Project", "Ctrl+Alt+S", 2, false, false, false)
    void saveProject() {
        saveProjectFor(activeCanvas());
    }

    QNESTO_MENU("FILE/SAVE_PROJECT_AS", "Save Project &As...", "Ctrl+Alt+Shift+S", 3, false, false, false)
    void saveProjectAs() {
        saveProjectAsFor(activeCanvas());
    }

    QNESTO_MENU("FILE/AUTO_SAVE", "Auto &Save", "", 4)
    void toggleAutoSave() {
        setAutoSaveEnabled(!autoSaveEnabled());
    }

    QNESTO_MENU("FILE/EXPORT_HAY", "Export to &Hayashi...", "Ctrl+Alt+E", 5, false, false, false)
    void exportHay() {
        if (!host || !host->shell()) return;
        auto* canvas = activeCanvas();
        if (!canvas || !canvas->graph()) return;
        auto* graph = canvas->graph();
        if (graph->nodes.empty()) {
            QMessageBox::information(host->shell()->window(),
                                     "Export to Hayashi",
                                     "The project has no nodes.");
            return;
        }
        QSettings settings("QNEsto", "Econograph");
        const QString projectPath = canvas->projectPath();
        QString start;
        if (!projectPath.isEmpty()) {
            start = QFileInfo(projectPath).absolutePath() + QLatin1Char('/') +
                    QFileInfo(projectPath).completeBaseName() + QStringLiteral(".hay");
        } else {
            start = settings.value("lastHayExport").toString();
            if (start.isEmpty())
                start = QDir::homePath() + QStringLiteral("/graph.hay");
        }
        QString path = QFileDialog::getSaveFileName(
            host->shell()->window(), "Export to Hayashi", start,
            "Hayashi Scripts (*.hay);;All Files (*)");
        if (path.isEmpty()) return;
        if (!path.endsWith(QStringLiteral(".hay"), Qt::CaseInsensitive))
            path += QStringLiteral(".hay");

        const QString title = projectPath.isEmpty()
            ? QStringLiteral("Untitled")
            : QFileInfo(projectPath).completeBaseName();
        QString error;
        const QString script = graph->exportHayScript(title, &error);
        if (script.isEmpty()) {
            const QString message = error.isEmpty()
                ? QStringLiteral("The graph could not be exported.") : error;
            QMessageBox::warning(host->shell()->window(), "Export to Hayashi",
                                 message);
            appendGraphLog(canvas, QStringLiteral("export failed: %1").arg(message));
            return;
        }
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QString message = QStringLiteral("Cannot write %1").arg(path);
            QMessageBox::warning(host->shell()->window(), "Export to Hayashi",
                                 message);
            appendGraphLog(canvas, QStringLiteral("export failed: %1").arg(message));
            return;
        }
        QTextStream stream(&file);
        stream << script;
        file.close();
        settings.setValue("lastHayExport", path);
        appendGraphLog(canvas, QStringLiteral("exported Hayashi script: %1").arg(path));
    }

    QNESTO_MENU("FILE/CLOSE_PROJECT", "Close Project", "Ctrl+Alt+W", 6, false, false, false)
    void closeProject() {
        if (!host || !host->shell()) return;
        auto* canvas = activeCanvas();
        if (!canvas) return;
        host->shell()->closeTab(canvas);
    }

    // EDIT menu (project-based)
    // Graph menu: commands that act on the canvas only. They share the
    // standard shortcuts with the text editor, which is safe because the menu
    // enables exactly one side depending on the active tab.
    QNESTO_MENU("GRAPH", "&Graph", "", 2)
    void graphMenu() {}

    QNESTO_MENU("GRAPH/UNDO", "&Undo", "Ctrl+Z", 0)
    void undo() {
        if (auto* canvas = activeCanvas()) canvas->undoStack()->undo();
    }

    QNESTO_MENU("GRAPH/REDO", "&Redo", "Ctrl+Y", 1)
    void redo() {
        if (auto* canvas = activeCanvas()) canvas->undoStack()->redo();
    }

    QNESTO_MENU("GRAPH/CUT", "Cu&t", "Ctrl+X", 2, true)
    void cut() {
        copy();
        clipboardIsCut = true;   // the only cross-project transfer
        deleteSelection();
    }

    QNESTO_MENU("GRAPH/COPY", "&Copy", "Ctrl+C", 3)
    void copy() {
        if (!host || !host->shell()) return;
        auto* canvas = activeCanvas();
        if (!canvas) return;
        auto* g = canvas->graph();
        auto selected = canvas->scene()->selectedItems();

        clipboardOwner = canvas;
        clipboardIsCut = false;
        clipboard.clear();
        clipboardEdges.clear();

        // Map old node id -> clipboard index
        std::map<int,int> idToIdx;
        for (QGraphicsItem* item : selected) {
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(item)) {
                econograph::Node* n = g->find(ni->nodeId());
                if (!n) continue;
                ClipboardNode cn;
                cn.type = n->type;
                cn.title = n->title;
                cn.script = n->script;
                cn.nIn = n->nIn;
                cn.nOut = n->nOut;
                cn.inLabels = n->inLabels;
                cn.outLabels = n->outLabels;
                cn.inDefaults = n->inDefaults;
                cn.x = n->x;
                cn.y = n->y;
                idToIdx[n->id] = clipboard.size();
                clipboard.push_back(cn);
            }
        }

        // Copy edges between copied nodes
        for (const auto& e : g->edges) {
            auto itFrom = idToIdx.find(e.from);
            auto itTo = idToIdx.find(e.to);
            if (itFrom != idToIdx.end() && itTo != idToIdx.end()) {
                clipboardEdges.push_back({itFrom->second, e.fromPort,
                                          itTo->second, e.toPort});
            }
        }
    }

    QNESTO_MENU("GRAPH/PASTE", "&Paste", "Ctrl+V", 4)
    void paste() {
        if (clipboard.empty() || !host || !host->shell()) return;
        auto* canvas = activeCanvas();
        if (!canvas) return;
        // Copy/paste lives inside one project; only cut moves nodes between
        // projects.
        if (!clipboardIsCut && clipboardOwner && clipboardOwner != canvas) return;
        auto* g = canvas->graph();

        // Calculate offset (paste 20px down-right from original)
        // Find centroid of clipboard nodes
        float minX = 1e9, minY = 1e9;
        for (const auto& cn : clipboard) {
            if (cn.x < minX) minX = cn.x;
            if (cn.y < minY) minY = cn.y;
        }

        // Map clipboard index -> new node id
        std::vector<int> newIds(clipboard.size());
        for (size_t i = 0; i < clipboard.size(); ++i) {
            const auto& cn = clipboard[i];
            int newId = g->addNode(cn.x + 20, cn.y + 20, cn.type);
            econograph::Node* n = g->find(newId);
            if (n) {
                n->title = cn.title;
                n->script = cn.script;
                n->nIn = cn.nIn;
                n->nOut = cn.nOut;
                n->inLabels = cn.inLabels;
                n->outLabels = cn.outLabels;
                n->inDefaults = cn.inDefaults;
                if (n->type == econograph::NodeType::Script) {
                    g->setupHayScriptNode(*n);
                }
            }
            newIds[i] = newId;
        }

        // Recreate edges with their original port numbers.
        for (const auto& e : clipboardEdges) {
            g->connect(newIds[e.fromIndex], e.fromPort, newIds[e.toIndex], e.toPort);
        }

        canvas->rebuildFromGraph();
        canvas->notifyGraphChanged();
        updateMenuState();
    }

    QNESTO_MENU("GRAPH/DELETE", "&Delete", "Delete", 5, true)
    void deleteSelection() {
        auto* canvas = activeCanvas();
        if (!canvas || !canvas->graph()) return;
        struct EdgeRef { int from, fromPort, to, toPort; };
        std::vector<EdgeRef> edges;
        std::vector<int> nodes;
        for (QGraphicsItem* item : canvas->scene()->selectedItems()) {
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(item)) {
                nodes.push_back(ni->nodeId());
            } else if (auto* wire = dynamic_cast<econograph::WireItem*>(item)) {
                auto* from = wire->fromPort();
                auto* to = wire->toPort();
                if (from && to && from->nodeItem() && to->nodeItem())
                    edges.push_back({from->nodeItem()->nodeId(), from->index(),
                                     to->nodeItem()->nodeId(), to->index()});
            }
        }
        std::set<int> removing(nodes.begin(), nodes.end());
        // Explicitly selected wires dirty their target.
        for (const auto& e : edges) canvas->markNodeDirty(e.to);
        // Removing a node also removes its wires: dirty the surviving targets.
        for (const auto& e : canvas->graph()->edges)
            if ((removing.count(e.from) || removing.count(e.to)) &&
                !removing.count(e.to))
                canvas->markNodeDirty(e.to);
        for (const auto& e : edges)
            canvas->graph()->removeEdge(e.from, e.fromPort, e.to, e.toPort);
        for (int id : nodes) canvas->graph()->removeNode(id);
        if (!edges.empty() || !nodes.empty()) {
            canvas->rebuildFromGraph();
            canvas->notifyGraphChanged();
        }
        updateMenuState();
    }

    QNESTO_MENU("GRAPH/SELECT_ALL", "Select &All", "Ctrl+A", 6, true)
    void selectAll() {
        auto* canvas = activeCanvas();
        if (!canvas) return;
        for (QGraphicsItem* item : canvas->scene()->items())
            if (dynamic_cast<econograph::NodeItem*>(item)) item->setSelected(true);
    }

    QNESTO_MENU("GRAPH/ALIGN_LEFT", "Align &Left", "Ctrl+Shift+L", 10)
    void alignLeft() { alignNodes(0); }

    QNESTO_MENU("GRAPH/ALIGN_RIGHT", "Align &Right", "Ctrl+Shift+R", 10)
    void alignRight() { alignNodes(1); }

    QNESTO_MENU("GRAPH/ALIGN_TOP", "Align &Top", "Ctrl+Shift+T", 10)
    void alignTop() { alignNodes(2); }

    QNESTO_MENU("GRAPH/ALIGN_BOTTOM", "Align &Bottom", "Ctrl+Shift+B", 10, true)
    void alignBottom() { alignNodes(3); }

    QNESTO_MENU("GRAPH/ALIGN_CENTER_H", "Align Centers &H", "Ctrl+Shift+H", 10)
    void alignCenterH() { alignNodes(4); }

    QNESTO_MENU("GRAPH/ALIGN_CENTER_V", "Align Centers &V", "Ctrl+Shift+V", 10)
    void alignCenterV() { alignNodes(5); }

    QNESTO_MENU("GRAPH/DISTRIBUTE_H", "Distribute &Horizontally", "", 11, true)
    void distributeH() { distributeNodes(true); }

    QNESTO_MENU("GRAPH/DISTRIBUTE_V", "Distribute &Vertically", "", 11)
    void distributeV() { distributeNodes(false); }

    QNESTO_MENU("GRAPH/REFRESH", "&Refresh", "", 18)
    void refreshMenu() {}

    QNESTO_MENU("GRAPH/REFRESH/OFF", "Off", "", 0)
    void refreshOff() { setRefreshPolicy(0); }

    QNESTO_MENU("GRAPH/REFRESH/1S", "Every 1 second", "", 1)
    void refresh1s() { setRefreshPolicy(1000); }

    QNESTO_MENU("GRAPH/REFRESH/2S", "Every 2 seconds", "", 2)
    void refresh2s() { setRefreshPolicy(2000); }

    QNESTO_MENU("GRAPH/REFRESH/5S", "Every 5 seconds", "", 3)
    void refresh5s() { setRefreshPolicy(5000); }

    QNESTO_MENU("GRAPH/REFRESH/10S", "Every 10 seconds", "", 4)
    void refresh10s() { setRefreshPolicy(10000); }

    QNESTO_MENU("GRAPH/REFRESH/30S", "Every 30 seconds", "", 5)
    void refresh30s() { setRefreshPolicy(30000); }

    QNESTO_MENU("GRAPH/REFRESH/60S", "Every 60 seconds", "", 6)
    void refresh60s() { setRefreshPolicy(60000); }

    QNESTO_MENU("GRAPH/RUN", "Run &All (Rebuild)", "F5", 20, true)
    void runGraph() {
        if (auto* canvas = activeCanvas()) canvas->startRun();
    }

    QNESTO_MENU("GRAPH/RUN_DIRTY", "Run &Changed", "F6", 20)
    void runDirtyGraph() {
        if (auto* canvas = activeCanvas()) canvas->startDirtyRun();
        updateMenuState();
    }

    QNESTO_MENU("GRAPH/DEBUG", "&Debug Graph", "Ctrl+F5", 21)
    void debugGraph() {
        if (auto* canvas = activeCanvas()) canvas->startDebug();
    }

    QNESTO_MENU("GRAPH/STEP", "S&tep Node", "F10", 22)
    void stepGraph() {
        if (auto* canvas = activeCanvas()) canvas->stepRun();
    }

    QNESTO_MENU("GRAPH/STOP", "&Stop Graph", "Shift+F5", 23)
    void stopGraph() {
        if (auto* canvas = activeCanvas()) canvas->stopRun();
    }

    QNESTO_MENU("GRAPH/RESET", "&Reset Graph", "Ctrl+Shift+F5", 24)
    void resetGraph() {
        if (auto* canvas = activeCanvas()) canvas->resetRun();
        updateMenuState();
    }

    QNESTO_MENU("GRAPH/BREAKPOINT", "Toggle &Breakpoint", "F9", 25, true)
    void toggleBreakpoint() {
        auto* canvas = activeCanvas();
        if (!canvas) return;
        std::vector<int> ids;
        for (QGraphicsItem* item : canvas->scene()->selectedItems())
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(item))
                ids.push_back(ni->nodeId());
        for (int id : ids) canvas->toggleBreakpoint(id);
        updateMenuState();
    }

    QNESTO_MENU("GRAPH/RUN_ON_OPEN", "Run on &Open", "", 26)
    void toggleRunOnOpen() {
        auto* canvas = activeCanvas();
        if (!canvas || !canvas->graph()) return;
        canvas->graph()->runOnOpen = !canvas->graph()->runOnOpen;
        canvas->notifyGraphChanged();
        updateMenuState();
    }

    QNESTO_MENU("GRAPH/SETTINGS", "Si&mulation Settings...", "", 27, true)
    void simulationSettings() {
        auto* canvas = activeCanvas();
        if (!canvas || !canvas->graph() || !host || !host->shell()) return;
        QDialog dialog(host->shell()->window());
        dialog.setWindowTitle(QStringLiteral("Simulation Settings"));
        auto* form = new QFormLayout(&dialog);
        auto* iterations = new QSpinBox(&dialog);
        iterations->setRange(1, 1000000);
        iterations->setValue(canvas->graph()->maxIterations);
        auto* tolerance = new QDoubleSpinBox(&dialog);
        tolerance->setDecimals(12);
        tolerance->setRange(1e-12, 1.0);
        tolerance->setSingleStep(1e-6);
        tolerance->setValue(canvas->graph()->tolerance);
        form->addRow(QStringLiteral("Max iterations:"), iterations);
        form->addRow(QStringLiteral("Tolerance:"), tolerance);
        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addRow(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted) return;
        canvas->graph()->maxIterations = iterations->value();
        canvas->graph()->tolerance = tolerance->value();
        canvas->notifyGraphChanged();
        // Convergence settings only affect graphs with feedback.
        if (canvas->graph()->hasFeedback()) canvas->markAllDirty();
    }

    void alignNodes(int mode) {
        if (!host || !host->shell()) return;
        auto* canvas = activeCanvas();
        if (!canvas) return;
        auto selected = canvas->scene()->selectedItems();
        std::vector<econograph::NodeItem*> items;
        for (QGraphicsItem* it : selected) {
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(it)) items.push_back(ni);
        }
        if (items.size() < 2) return;

        if (mode == 0) { // left
            float minX = 1e9;
            for (auto* ni : items) if (ni->node()->x < minX) minX = ni->node()->x;
            for (auto* ni : items) { ni->node()->x = minX; ni->setPos(minX, ni->pos().y()); }
        } else if (mode == 1) { // right
            float maxX = -1e9;
            for (auto* ni : items) { float r = ni->node()->x + ni->node()->width; if (r > maxX) maxX = r; }
            for (auto* ni : items) { ni->node()->x = maxX - ni->node()->width; ni->setPos(ni->node()->x, ni->pos().y()); }
        } else if (mode == 2) { // top
            float minY = 1e9;
            for (auto* ni : items) if (ni->node()->y < minY) minY = ni->node()->y;
            for (auto* ni : items) { ni->node()->y = minY; ni->setPos(ni->pos().x(), minY); }
        } else if (mode == 3) { // bottom
            float maxY = -1e9;
            for (auto* ni : items) { float b = ni->node()->y + ni->node()->height; if (b > maxY) maxY = b; }
            for (auto* ni : items) { ni->node()->y = maxY - ni->node()->height; ni->setPos(ni->pos().x(), ni->node()->y); }
        } else if (mode == 4) { // center H
            float sumX = 0;
            for (auto* ni : items) sumX += ni->node()->x + ni->node()->width / 2;
            float avgX = sumX / items.size();
            for (auto* ni : items) { ni->node()->x = avgX - ni->node()->width / 2; ni->setPos(ni->node()->x, ni->pos().y()); }
        } else if (mode == 5) { // center V
            float sumY = 0;
            for (auto* ni : items) sumY += ni->node()->y + ni->node()->height / 2;
            float avgY = sumY / items.size();
            for (auto* ni : items) { ni->node()->y = avgY - ni->node()->height / 2; ni->setPos(ni->pos().x(), ni->node()->y); }
        }
        canvas->notifyGraphChanged();
    }

    void distributeNodes(bool horizontal) {
        if (!host || !host->shell()) return;
        auto* canvas = activeCanvas();
        if (!canvas) return;
        auto selected = canvas->scene()->selectedItems();
        std::vector<econograph::NodeItem*> items;
        for (QGraphicsItem* it : selected) {
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(it)) items.push_back(ni);
        }
        if (items.size() < 3) return;

        if (horizontal) {
            std::sort(items.begin(), items.end(), [](econograph::NodeItem* a, econograph::NodeItem* b) {
                return a->node()->x < b->node()->x;
            });
            float minX = items.front()->node()->x;
            float maxX = items.back()->node()->x + items.back()->node()->width;
            float totalWidth = 0;
            for (auto* ni : items) totalWidth += ni->node()->width;
            float gap = (maxX - minX - totalWidth) / (items.size() - 1);
            float x = minX;
            for (auto* ni : items) {
                ni->node()->x = x;
                ni->setPos(x, ni->pos().y());
                x += ni->node()->width + gap;
            }
        } else {
            std::sort(items.begin(), items.end(), [](econograph::NodeItem* a, econograph::NodeItem* b) {
                return a->node()->y < b->node()->y;
            });
            float minY = items.front()->node()->y;
            float maxY = items.back()->node()->y + items.back()->node()->height;
            float totalHeight = 0;
            for (auto* ni : items) totalHeight += ni->node()->height;
            float gap = (maxY - minY - totalHeight) / (items.size() - 1);
            float y = minY;
            for (auto* ni : items) {
                ni->node()->y = y;
                ni->setPos(ni->pos().x(), y);
                y += ni->node()->height + gap;
            }
        }
        canvas->notifyGraphChanged();
    }


    // Wires a canvas backed by its own graph. The caller adds it to a tab
    // (or the workspace restorer does).
    econograph::GraphCanvas* configureProjectCanvas(econograph::Graph* graph) {
        if (!host || !host->shell()) return nullptr;
        auto* canvas = new econograph::GraphCanvas(graph);
        canvas->setMinimumSize(400, 300);
        canvas->setHost(host);
        canvas->setProjectPath(QString());
        canvas->setProperty("graphCanvas", true);
        canvas->setProperty("projectTab", true);
        // Closing a project tab closes its related views but keeps the
        // workspace window open so another project can be opened from the menu.
        canvas->setProperty("keepWindowOpenOnClose", true);
        canvas->setProperty("econographProjectId",
                            QUuid::createUuid().toString(QUuid::WithoutBraces));
        QObject::connect(canvas, &econograph::GraphCanvas::scriptEditRequested,
                         [this, canvas](int nodeId) { openScriptEditor(canvas, nodeId); });
        QObject::connect(canvas, &econograph::GraphCanvas::saveRequested,
                         [this, canvas]() { saveProjectFor(canvas); });
        QObject::connect(canvas, &econograph::GraphCanvas::nodeTitleChanged,
                         [this, canvas](int nodeId, const QString& title) {
            retitleScriptEditors(canvas, nodeId, title);
        });
        QObject::connect(canvas, &econograph::GraphCanvas::logMessage,
                         [this, canvas](const QString& text) {
            appendGraphLog(canvas, text);
        });
        QObject::connect(canvas, &econograph::GraphCanvas::runStateChanged,
                         [this](bool running) {
            if (running) consoleShownThisRun_ = false;
            updateMenuState();
        });
        QObject::connect(canvas, &econograph::GraphCanvas::dirtyStateChanged,
                         [this](bool) { updateMenuState(); });
        auto* autoSaveTimer = new QTimer(canvas);
        autoSaveTimer->setObjectName(QStringLiteral("econographAutoSaveTimer"));
        autoSaveTimer->setSingleShot(true);
        autoSaveTimer->setInterval(400);
        QPointer<econograph::GraphCanvas> autoSaveGuard(canvas);
        QObject::connect(autoSaveTimer, &QTimer::timeout, [this, autoSaveGuard]() {
            if (!autoSaveGuard || !autoSaveGuard->isModified() ||
                !autoSaveEnabled() || autoSaveGuard->projectPath().isEmpty())
                return;
            saveProjectFor(autoSaveGuard);
        });
        QObject::connect(canvas, &econograph::GraphCanvas::graphChanged,
                         [this, canvas]() { handleGraphChanged(canvas); });
        QPointer<econograph::GraphCanvas> closeGuard(canvas);
        host->shell()->setCloseGuard(canvas, [this, closeGuard]() {
            return closeGuard && confirmCloseProject(closeGuard);
        });
        QObject::connect(canvas->scene(), &QGraphicsScene::selectionChanged,
                         [this]() { updateMenuState(); });
        canvas->setScriptDebugLauncher(
            [this, canvas](econograph::Node& node, const QString& title,
                           bool stopAtBreakpoints,
                           econograph::GraphRunner::ScriptDebugDone done) {
                return launchNodeScriptDebug(canvas, node, title,
                                             stopAtBreakpoints, std::move(done));
            });
        QObject::connect(canvas, &econograph::GraphCanvas::stepExecuted,
                         [this, canvas](int nodeId, int, int, const QString&) {
            openGraphViewsForNode(canvas, nodeId);
            openDataFrameViewsForNode(canvas, nodeId);
            openTextViewsForNode(canvas, nodeId);
        });
        QObject::connect(canvas, &econograph::GraphCanvas::outputsPublished,
                         [this, canvas]() {
            if (!canvas || !canvas->graph()) return;
            for (const econograph::Node& node : canvas->graph()->nodes) {
                if (!node.executed) continue;
                openDataFrameViewsForNode(canvas, node.id);
                openTextViewsForNode(canvas, node.id);
            }
        });
        QObject::connect(canvas, &econograph::GraphCanvas::debugStoppedByMacro,
                         [this](int, int, int, const QString&, const QString&, bool) {
            updateMenuState();
        });
        tagProjectCanvas(canvas);
        return canvas;
    }

    // Creates a canvas backed by its own graph, wires the script editor
    // request and adds it as a center tab. Returns null on failure.
    econograph::GraphCanvas* createProjectCanvas(econograph::Graph* graph,
                                                 const QString& title) {
        if (!host || !host->shell()) return nullptr;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return nullptr;
        auto* canvas = configureProjectCanvas(graph);
        if (!canvas) return nullptr;
        int idx = tabs->addTab(canvas, title);
        tabs->setCurrentIndex(idx);
        ensureProjectConsole(canvas);
        return canvas;
    }

    QWidget* restoreProject(const QJsonObject& state) {
        if (!host || !host->shell()) return nullptr;
        auto* graph = new econograph::Graph();
        const QString path = state.value(QStringLiteral("path")).toString();
        bool loaded = false;
        if (!path.isEmpty()) {
            loaded = QFileInfo::exists(path) && graph->loadFromFile(path);
        } else if (state.contains(QStringLiteral("graph"))) {
            loaded = graph->fromJson(state.value(QStringLiteral("graph")).toObject());
        }
        if (!loaded) {
            delete graph;
            return nullptr;
        }
        auto* canvas = configureProjectCanvas(graph);
        if (!canvas) {
            delete graph;
            return nullptr;
        }
        const QString savedId = state.value(QStringLiteral("projectId")).toString();
        if (!savedId.isEmpty())
            canvas->setProperty("econographProjectId", savedId);
        canvas->setProjectPath(path);
        tagProjectCanvas(canvas);
        ensureProjectConsole(canvas);
        canvas->rebuildFromGraph();
        canvas->undoStack()->clear();
        canvas->markSaved();
        scheduleRunOnOpen(canvas);
        return canvas;
    }

    QWidget* restoreScript(const QJsonObject& state) {
        auto* canvas = canvasForProjectId(state.value(QStringLiteral("projectId")).toString());
        if (!canvas) return nullptr;
        return createScriptEditor(canvas, state.value(QStringLiteral("nodeId")).toInt());
    }

    QWidget* restoreGraph(const QJsonObject& state) {
        auto* canvas = canvasForProjectId(state.value(QStringLiteral("projectId")).toString());
        if (!canvas || !canvas->graph()) return nullptr;
        const int nodeId = state.value(QStringLiteral("nodeId")).toInt();
        const int port = state.value(QStringLiteral("port")).toInt();
        const econograph::Node* node = canvas->graph()->find(nodeId);
        if (!node || port < 0 || port >= (int)node->outGraphs.size() ||
            !node->outGraphs[port].present)
            return nullptr;
        return makeGraphView(canvas, nodeId, port);
    }

    QWidget* restoreDataFrame(const QJsonObject& state) {
        auto* canvas = canvasForProjectId(state.value(QStringLiteral("projectId")).toString());
        if (!canvas || !canvas->graph()) return nullptr;
        const int nodeId = state.value(QStringLiteral("nodeId")).toInt();
        const int port = state.value(QStringLiteral("port")).toInt();
        const econograph::Node* node = canvas->graph()->find(nodeId);
        if (!node || port < 0 || port >= node->nOut) return nullptr;
        const QString title = state.value(QStringLiteral("title")).toString();
        const bool chart = state.value(QStringLiteral("chart")).toBool(false);
        const int maxRows = state.value(QStringLiteral("limit")).toInt(5000);
        return makeDataFrameView(canvas, nodeId, port,
                                 title.isEmpty() ? outputTitle(*node, port) : title,
                                 chart, maxRows > 0 ? maxRows : 5000);
    }

    QWidget* restoreText(const QJsonObject& state) {
        auto* canvas = canvasForProjectId(state.value(QStringLiteral("projectId")).toString());
        if (!canvas || !canvas->graph()) return nullptr;
        const int nodeId = state.value(QStringLiteral("nodeId")).toInt();
        const int port = state.value(QStringLiteral("port")).toInt();
        const econograph::Node* node = canvas->graph()->find(nodeId);
        if (!node || port < 0 || port >= node->nOut) return nullptr;
        const QString title = state.value(QStringLiteral("title")).toString();
        const bool wrap = state.value(QStringLiteral("wrap")).toBool(false);
        return makeTextView(canvas, nodeId, port,
                            title.isEmpty() ? outputTitle(*node, port) : title,
                            wrap);
    }

    QString scriptTabLabel(const econograph::Node& node) const {
        if (!node.title.empty()) return QString::fromStdString(node.title);
        return node.type == econograph::NodeType::Script
            ? QStringLiteral("script_%1").arg(node.id)
            : QStringLiteral("node_%1").arg(node.id);
    }

    // Updates every open editor for (canvas, node), wherever the tab was
    // dragged. The node name is the tab label; the id stays in the tooltip.
    void retitleScriptEditors(econograph::GraphCanvas* canvas, int nodeId,
                              const QString& label) {
        if (!host || !host->shell()) return;
        for (QTabWidget* tabs : allTabWidgets()) {
            for (int i = 0; i < tabs->count(); ++i) {
                QWidget* page = tabs->widget(i);
                if (!page) continue;
                if (page->property("econographScriptEditor").toBool() &&
                    page->property("econographCanvas").value<QObject*>() == canvas &&
                    page->property("econographNodeId").toInt() == nodeId) {
                    tabs->setTabText(i, label);
                    tabs->setTabToolTip(
                        i, QStringLiteral("%1 \u00b7 node %2")
                               .arg(label).arg(nodeId));
                }
            }
        }
    }

    CodeEditor* createScriptEditor(econograph::GraphCanvas* canvas, int nodeId) {
        if (!canvas || !host || !host->shell()) return nullptr;
        auto* graph = canvas->graph();
        if (!graph) return nullptr;
        econograph::Node* node = graph->find(nodeId);
        if (!node || node->type != econograph::NodeType::Script) return nullptr;

        auto* editor = new CodeEditor;
        editor->setProperty("econographScriptEditor", true);
        editor->setProperty("econographCanvas", QVariant::fromValue<QObject*>(canvas));
        editor->setProperty("econographNodeId", nodeId);
        editor->applyAppearance();
        editor->setPlainText(QString::fromStdString(node->script));
        {
            QSet<int> points;
            for (int line : node->debugBreakpoints) points.insert(line);
            editor->setBreakpoints(points);
        }
        host->shell()->setWorkspaceState(
            editor, QJsonObject{
                        {QStringLiteral("type"), QStringLiteral("econograph.script")},
                        {QStringLiteral("projectId"), projectIdFor(canvas)},
                        {QStringLiteral("nodeId"), nodeId}});

        QPointer<econograph::GraphCanvas> canvasGuard(canvas);
        QPointer<CodeEditor> editorGuard(editor);

        // The editor never outlives its canvas.
        QObject::connect(canvas, &QObject::destroyed, editor, [editorGuard]() {
            if (!editorGuard) return;
            for (QWidget* parent = editorGuard->parentWidget(); parent;
                 parent = parent->parentWidget()) {
                if (auto* tabs = qobject_cast<QTabWidget*>(parent)) {
                    const int i = tabs->indexOf(editorGuard);
                    if (i >= 0) tabs->removeTab(i);
                    break;
                }
            }
            editorGuard->deleteLater();
        });

        editor->onBreakpointsChanged =
            [this, canvasGuard, editorGuard, graph, nodeId]() {
                if (!canvasGuard || !editorGuard) return;
                canvasGuard->setScriptBreakpoints(nodeId,
                                                  editorGuard->breakpoints());
                if (debug_ && debug_->isActive() &&
                    debugEditor_ == editorGuard && debugNodeId_ == nodeId)
                    debug_->syncBreakpoints(editorGuard->breakpoints());
            };

        // Sync changes back to the node.
        QObject::connect(editor, &QPlainTextEdit::textChanged,
                         [this, canvasGuard, editorGuard, graph, nodeId]() {
            if (!canvasGuard || !editorGuard) return;
            econograph::Node* n = graph->find(nodeId);
            if (!n) return;
            n->script = editorGuard->toPlainText().toStdString();
            if (canvasGuard) canvasGuard->markNodeDirty(nodeId);
            refreshScriptNode(canvasGuard, nodeId);
            if (canvasGuard) canvasGuard->notifyGraphChanged();
        });
        return editor;
    }

    // Opens (or focuses) the script editor tab for a node of a given canvas.
    CodeEditor* openScriptEditor(econograph::GraphCanvas* canvas, int nodeId) {
        if (!canvas || !host || !host->shell()) return nullptr;
        auto* graph = canvas->graph();
        if (!graph) return nullptr;
        econograph::Node* node = graph->find(nodeId);
        if (!node || node->type != econograph::NodeType::Script) return nullptr;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return nullptr;

        // One editor per (canvas, node), even after the tab was dragged to
        // another center pane: focus the existing page instead of cloning it.
        for (QTabWidget* owner : allTabWidgets()) {
            for (int i = 0; i < owner->count(); ++i) {
                QWidget* w = owner->widget(i);
                if (!w) continue;
                if (w->property("econographScriptEditor").toBool() &&
                    w->property("econographCanvas").value<QObject*>() == canvas &&
                    w->property("econographNodeId").toInt() == nodeId) {
                    focusExistingTab(owner, i, w);
                    return dynamic_cast<CodeEditor*>(w);
                }
            }
        }

        auto* editor = createScriptEditor(canvas, nodeId);
        if (!editor) return nullptr;
        const QString label = scriptTabLabel(*node);
        int idx = tabs->addTab(editor, label);
        tabs->setTabToolTip(idx, QStringLiteral("%1 \u00b7 node %2")
                                    .arg(label).arg(nodeId));
        tabs->setCurrentIndex(idx);
        return editor;
    }

    // Keeps a script node's ports and execution in sync with its text. The
    // engine owns the @IN/@OUT parser, so the canvas cannot drift from it.
    void refreshScriptNode(econograph::GraphCanvas* canvas, int nodeId) {
        if (!canvas || !canvas->graph()) return;
        econograph::Node* node = canvas->graph()->find(nodeId);
        if (!node) return;

        canvas->graph()->setupHayScriptNode(*node);
        int maxPorts = std::max(node->nIn, node->nOut);
        node->height = std::max(80.0f, 20.0f * (maxPorts + 1));
        if (node->width < 120.0f) node->width = 120.0f;
        canvas->graph()->pruneInvalidEdges();

        // Rebuild the scene: ports are recreated, so old wires would dangle.
        std::vector<int> selected;
        for (QGraphicsItem* item : canvas->scene()->items())
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(item))
                if (ni->isSelected()) selected.push_back(ni->nodeId());
        canvas->rebuildFromGraph();
        for (QGraphicsItem* item : canvas->scene()->items())
            if (auto* ni = dynamic_cast<econograph::NodeItem*>(item))
                ni->setSelected(std::find(selected.begin(), selected.end(), ni->nodeId()) != selected.end());
    }

    QNESTO_MENU("DEBUG/SCRIPT", "&Node Script", "", 6, true)
    void nodeScriptDebugMenu() {}

    QNESTO_MENU("DEBUG/SCRIPT/START", "Start/&Continue Script Debugging", "F5", 0, false, false, false)
    void nodeScriptDebugStart() { debugScriptStart(); }

    QNESTO_MENU("DEBUG/SCRIPT/STOP", "&Stop Script Debugging", "Shift+F5", 1, false, false, false)
    void nodeScriptDebugStop() { stopNodeDebugSession(); }

    QNESTO_MENU("DEBUG/SCRIPT/NEXT", "Step &Over", "F10", 2, false, false, false)
    void nodeScriptDebugNext() { nodeDebugStep(&HayDebugSession::next); }

    QNESTO_MENU("DEBUG/SCRIPT/STEP_IN", "Step &Into", "Ctrl+F11", 3, false, false, false)
    void nodeScriptDebugStepIn() { nodeDebugStep(&HayDebugSession::stepIn); }

    QNESTO_MENU("DEBUG/SCRIPT/STEP_OUT", "Step O&ut", "Shift+F11", 4, false, false, false)
    void nodeScriptDebugStepOut() { nodeDebugStep(&HayDebugSession::stepOut); }

    QNESTO_MENU("DEBUG/SCRIPT/BREAKPOINT", "Toggle &Breakpoint", "F9", 5, false, false, true)
    void nodeScriptDebugBreakpoint() { toggleScriptBreakpointAtCursor(); }

#if !QNESTO_HAS_REFLECTION
    void registerStatic(HostContext* host) {
        auto& registry = host->shell()->menuRegistry();
        auto& daemons = host->shell()->daemonRegistry();
        (void)daemons;
#include "econograph.catalog.inc"
    }
#endif
};

// Ctrl+S is owned by the text editor. When the focused tab is a script editor
// that belongs to a project, saving means saving the project.
class SaveCommandRelay : public qnesto::sdk::Subscriber {
public:
    explicit SaveCommandRelay(EconographController* controller) : controller_(controller) {}
    void on_message(void*, int event, const std::any& payload) override {
        if (event != 0 || !payload.has_value() || !controller_) return;
        try {
            const auto text = std::any_cast<std::string>(payload);
            if (text.rfind("cmd=save", 0) == 0) controller_->saveProject();
        } catch (const std::bad_any_cast&) {}
    }
private:
    EconographController* controller_;
};

} // namespace

class EconographPlugin : public QObject, public PluginInterface {
    Q_OBJECT
#if !defined(QNESTO_STATIC_PLUGINS)
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "econograph.json")
#endif
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        controller_.initDebug();
        if (host && host->shell()) {
            econograph::theme::setGlobalAppearance(host->shell()->themeAppearance());
#if QNESTO_HAS_REFLECTION
            host->shell()->menuRegistry().registrar(controller_);
#else
            controller_.registerStatic(host);
#endif
            host->shell()->menuRegistry().setDynamicMenuProvider(
                QStringLiteral("FILE/RECENT").toStdString(),
                [this]() {
                    std::vector<qnesto::sdk::DynamicMenuItem> items;
                    const QStringList paths = controller_.recentProjectPaths();
                    if (paths.isEmpty()) {
                        qnesto::sdk::DynamicMenuItem empty;
                        empty.label = QStringLiteral("(No recent projects)");
                        empty.enabled = false;
                        items.push_back(std::move(empty));
                        return items;
                    }
                    QHash<QString, int> nameCounts;
                    for (const QString& path : paths)
                        ++nameCounts[QFileInfo(path).fileName()];
                    for (const QString& path : paths) {
                        const QFileInfo info(path);
                        qnesto::sdk::DynamicMenuItem item;
                        item.label = info.fileName();
                        if (nameCounts.value(info.fileName()) > 1)
                            item.label += QStringLiteral(" \u2014 ") +
                                          info.dir().dirName();
                        item.toolTip = QDir::toNativeSeparators(path);
                        item.onClick = [this, path]() {
                            controller_.openProjectPath(path);
                        };
                        items.push_back(std::move(item));
                    }
                    qnesto::sdk::DynamicMenuItem separator;
                    separator.separator = true;
                    items.push_back(std::move(separator));
                    qnesto::sdk::DynamicMenuItem clear;
                    clear.label = QStringLiteral("Clear Recents");
                    clear.onClick = [this]() {
                        controller_.clearRecentProjects();
                    };
                    items.push_back(std::move(clear));
                    return items;
                });
            if (auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center())) {
                QObject::connect(tabs, &QTabWidget::currentChanged, this,
                                 [this](int) { controller_.updateMenuState(); });
            }
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("econograph.project"),
                [this](const QJsonObject& state) { return controller_.restoreProject(state); });
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("econograph.script"),
                [this](const QJsonObject& state) { return controller_.restoreScript(state); });
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("econograph.graph"),
                [this](const QJsonObject& state) { return controller_.restoreGraph(state); });
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("econograph.dataframe"),
                [this](const QJsonObject& state) { return controller_.restoreDataFrame(state); });
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("econograph.text"),
                [this](const QJsonObject& state) { return controller_.restoreText(state); });
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("econograph.log"),
                [this](const QJsonObject& state) { return controller_.restoreGraphLog(state); });
            QTimer::singleShot(100, [this]() { controller_.updateMenuState(); });
            // Open a project passed positionally on the QNEsto command line
            // after the shell has restored its workspace and shown the window.
            QTimer::singleShot(0, this, [this]() {
                const QString path = projectPathFromCommandLine();
                if (!path.isEmpty()) controller_.openProjectPath(path);
            });
            QObject::connect(host->shell()->window(), SIGNAL(tabClosed(QWidget*)), this, SLOT(onTabClosed(QWidget*)));
            if (QObject* theme = host->shell()->themeObject())
                QObject::connect(theme, SIGNAL(themeChanged()), this,
                                 SLOT(onThemeChanged()));
            host->ensure_channel("editor.commands");
            auto saveRelay = std::make_shared<SaveCommandRelay>(&controller_);
            saveConn_ = host->bus()->subscribe("editor.commands", saveRelay);
            host->shell()->addConsoleRevealHandler([this]() {
                controller_.restoreActiveProjectConsole();
            });
        }
    }
    void shutdown() override {
        controller_.shutdown();
    }
    QList<QObject*> extensions() override { return {}; }
public slots:
    void onThemeChanged() {
        if (controller_.host && controller_.host->shell())
            econograph::theme::setGlobalAppearance(
                controller_.host->shell()->themeAppearance());
        controller_.applyTheme();
    }
    void onTabClosed(QWidget* w) {
        // The shell detaches a tab but does not own its widget. Everything
        // econograph put in the tab area is deleted here (deferred, because
        // the signal arrives while the shell is still closing the tab).
        if (controller_.handleDebugTabClosed(w)) {
            controller_.updateMenuState();
            return;
        }
        if (auto* canvas = qobject_cast<econograph::GraphCanvas*>(w)) {
            canvas->stopRun();
            controller_.closeProjectViews(canvas);
            canvas->deleteLater();
        } else if (w && w->property("econographGraphView").toBool()) {
            QPointer<econograph::GraphCanvas> source =
                qobject_cast<econograph::GraphCanvas*>(
                    w->property("econographCanvas").value<QObject*>());
            w->setProperty("econographCanvas", QVariant());
            if (source) source->refreshObservedOutputs();
            w->deleteLater();
        } else if (w && w->property("econographDataFrameView").toBool()) {
            QPointer<econograph::GraphCanvas> source =
                qobject_cast<econograph::GraphCanvas*>(
                    w->property("econographCanvas").value<QObject*>());
            w->setProperty("econographCanvas", QVariant());
            if (source) source->refreshObservedOutputs();
            w->deleteLater();
        } else if (w && w->property("econographTextView").toBool()) {
            QPointer<econograph::GraphCanvas> source =
                qobject_cast<econograph::GraphCanvas*>(
                    w->property("econographCanvas").value<QObject*>());
            w->setProperty("econographCanvas", QVariant());
            if (source) source->refreshObservedOutputs();
            w->deleteLater();
        } else if (w && w->property("econographLog").toBool()) {
            // A user-closed Console tab stays alive (detached and hidden) so an
            // explicit Console toggle can restore it with its log intact.
            // Closing the owning project discards it instead.
            if (w->property("econographDiscardLogOnClose").toBool())
                w->deleteLater();
        } else if (w && w->property("econographCanvas").isValid()) {
            w->deleteLater();   // script editor owned by a project canvas
        }
        controller_.updateMenuState();
    }
private:
    EconographController controller_;
    qnesto::sdk::Connection saveConn_;
};

#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_econograph() {
    return new EconographPlugin;
}
#endif

#include "econograph.moc"
