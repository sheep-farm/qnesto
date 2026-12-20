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
#include <QFont>
#include <QFontDatabase>
#include <QPlainTextEdit>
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
#include "econograph_inspector.h"
#include "econograph_liveview.h"
#include "econograph_graphview.h"
#include "econograph_canvas.h"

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
    QPointer<QWidget> graphLogPage;
    QPointer<QPlainTextEdit> graphLog;

    QString projectLabel(econograph::GraphCanvas* canvas) {
        if (!canvas || !host || !host->shell()) return QStringLiteral("Graph");
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return QStringLiteral("Graph");
        int idx = tabs->indexOf(canvas);
        return idx >= 0 ? tabs->tabText(idx) : QStringLiteral("Graph");
    }

    // A queued tabClosed may arrive after a new panel was created; only the
    // page actually closing may clear the current pointers.
    void forgetGraphLog(QWidget* closing = nullptr) {
        if (closing && graphLogPage && graphLogPage != closing) return;
        graphLog = nullptr;
        graphLogPage = nullptr;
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
                               int port, const QString& title) {
        if (!canvas || !host || !host->shell()) return nullptr;
        auto* page = econograph::createLiveDataFrameView(
            canvas, nodeId, port, title, false);
        host->shell()->setWorkspaceState(
            page, QJsonObject{
                      {QStringLiteral("type"), QStringLiteral("econograph.dataframe")},
                      {QStringLiteral("projectId"), projectIdFor(canvas)},
                      {QStringLiteral("nodeId"), nodeId},
                      {QStringLiteral("port"), port},
                      {QStringLiteral("title"), title}});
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
        return page;
    }

    QPointer<QWidget> debugPanel;
    QPointer<QTreeWidget> debugTree;
    QPointer<QLabel> debugHeader;
    QPointer<econograph::GraphCanvas> debugSource;
    std::map<int, QTreeWidgetItem*> debugItems;
    QPointer<QSplitter> debugSplitter;
    QPointer<QWidget> debugInspectorHost;
    QPointer<QVBoxLayout> debugInspectorLayout;
    QPointer<QLabel> debugInspectorEmpty;
    QPointer<QLabel> debugInspectorTitle;
    QPointer<econograph::ValueInspector> debugInspector;
    int debugSelectionNode = -1;
    int debugSelectionPort = -1;

    void forgetDebugPanel(QWidget* closing = nullptr) {
        if (closing && debugPanel && debugPanel != closing) return;
        debugPanel = nullptr;
        debugTree = nullptr;
        debugHeader = nullptr;
        debugSource = nullptr;
        debugItems.clear();
        debugSplitter = nullptr;
        debugInspectorHost = nullptr;
        debugInspectorLayout = nullptr;
        debugInspectorEmpty = nullptr;
        debugInspectorTitle = nullptr;
        debugInspector = nullptr;
        debugSelectionNode = -1;
        debugSelectionPort = -1;
    }

    void setDebugHeader(const QString& text) {
        if (debugHeader) debugHeader->setText(text);
    }

    void applyTheme() {
        if (debugHeader)
            debugHeader->setStyleSheet(
                econograph::theme::debugHeaderStyle(debugHeader->palette()));
        if (debugTree)
            debugTree->setStyleSheet(
                econograph::theme::treeStyle(debugTree->palette()));
        if (debugInspectorTitle)
            debugInspectorTitle->setStyleSheet(
                econograph::theme::inspectorTitleStyle(
                    debugInspectorTitle->palette()));
        if (debugInspectorEmpty)
            debugInspectorEmpty->setStyleSheet(
                econograph::theme::emptyInspectorStyle(
                    debugInspectorEmpty->palette()));
        if (debugInspector) debugInspector->applyTheme();
        if (graphLog)
            graphLog->setStyleSheet(
                econograph::theme::graphLogStyle(graphLog->palette()));
        if (debugTree) refreshDebugPanel();
    }

    bool isPanelAttached(QWidget* panel) const {
        if (!panel) return false;
        for (QTabWidget* tabs : allTabWidgets())
            if (tabs->indexOf(panel) >= 0) return true;
        return false;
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

    bool isDataFrameOutput(QTreeWidgetItem* item) const {
        if (!item || !debugSource) return false;
        const QVariant nodeId = item->data(0, Qt::UserRole);
        const QVariant port = item->data(0, Qt::UserRole + 1);
        if (!nodeId.isValid() || !port.isValid()) return false;
        auto* graph = debugSource->graph();
        const econograph::Node* node = graph ? graph->find(nodeId.toInt()) : nullptr;
        const int index = port.toInt();
        return node && index >= 0 && index < (int)node->outputs.size() &&
               node->outputs[index].hasValue &&
               node->outputs[index].kind == econograph::PortKind::DataFrame;
    }

    bool graphSpecFor(QTreeWidgetItem* item, econograph::GraphSpec* out = nullptr) const {
        if (!item || !debugSource) return false;
        const QVariant nodeId = item->data(0, Qt::UserRole);
        const QVariant port = item->data(0, Qt::UserRole + 1);
        if (!nodeId.isValid() || !port.isValid()) return false;
        auto* graph = debugSource->graph();
        const econograph::Node* node = graph ? graph->find(nodeId.toInt()) : nullptr;
        const int index = port.toInt();
        if (!node || index < 0 || index >= (int)node->outGraphs.size() ||
            !node->outGraphs[index].present)
            return false;
        if (out) *out = node->outGraphs[index];
        return true;
    }

    void openDataFrameView(int nodeId, int port) {
        if (!host || !host->shell() || !debugSource) return;
        auto* graph = debugSource->graph();
        auto* node = graph ? graph->find(nodeId) : nullptr;
        if (!node || port < 0 || port >= (int)node->outputs.size()) return;
        const econograph::PortValue& value = node->outputs[port];
        if (!value.hasValue || value.kind != econograph::PortKind::DataFrame)
            return;

        const QString title = outputTitle(*node, port);
        auto* page = makeDataFrameView(debugSource, nodeId, port, title);
        if (!page) return;
        host->shell()->addTopComponent("center", page, title,
                                       qnesto::sdk::caps::Closeable);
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

    QWidget* createDebugPanel() {
        if (!host || !host->shell()) return nullptr;
        auto* panel = new QWidget;
        panel->setProperty("econographDebug", true);
        auto* layout = new QVBoxLayout(panel);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* header = new QLabel(QStringLiteral("Debug ready"), panel);
        header->setContentsMargins(8, 6, 8, 6);
        layout->addWidget(header);
        auto* tree = new QTreeWidget(panel);
        tree->setObjectName("econographDebugTree");
        tree->setHeaderHidden(true);
        tree->setRootIsDecorated(true);
        tree->setUniformRowHeights(true);
        tree->setIndentation(14);
        tree->setAlternatingRowColors(false);

        auto* splitter = new QSplitter(Qt::Vertical, panel);
        splitter->setObjectName("econographDebugSplitter");
        splitter->setChildrenCollapsible(false);
        splitter->addWidget(tree);

        auto* inspectorHost = new QWidget(splitter);
        auto* inspectorLayout = new QVBoxLayout(inspectorHost);
        inspectorLayout->setContentsMargins(0, 0, 0, 0);
        inspectorLayout->setSpacing(0);
        auto* inspectorTitle = new QLabel(inspectorHost);
        inspectorTitle->setWordWrap(true);
        inspectorTitle->hide();
        auto* inspectorEmpty = new QLabel(
            QStringLiteral("Select an output to inspect"), inspectorHost);
        inspectorEmpty->setAlignment(Qt::AlignCenter);
        inspectorLayout->addWidget(inspectorTitle);
        inspectorLayout->addWidget(inspectorEmpty, 1);
        splitter->addWidget(inspectorHost);
        splitter->setStretchFactor(0, 2);
        splitter->setStretchFactor(1, 3);
        splitter->setSizes({220, 340});
        layout->addWidget(splitter, 1);

        debugPanel = panel;
        debugTree = tree;
        debugHeader = header;
        debugSplitter = splitter;
        debugInspectorHost = inspectorHost;
        debugInspectorLayout = inspectorLayout;
        debugInspectorEmpty = inspectorEmpty;
        debugInspectorTitle = inspectorTitle;
        QObject::connect(tree, &QTreeWidget::currentItemChanged, tree,
                         [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
            inspectorSelectionChanged(current);
        });
        tree->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(tree, &QTreeWidget::customContextMenuRequested, tree,
                         [this, tree](const QPoint& pos) {
            QTreeWidgetItem* item = tree->itemAt(pos);
            const bool hasTable = isDataFrameOutput(item);
            const bool hasGraph = graphSpecFor(item);
            if (!hasTable && !hasGraph) return;
            const int nodeId = item->data(0, Qt::UserRole).toInt();
            const int port = item->data(0, Qt::UserRole + 1).toInt();
            auto* menu = new QMenu(tree);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            if (hasGraph) {
                QAction* graphAction =
                    menu->addAction(QStringLiteral("Open graph"));
                QObject::connect(graphAction, &QAction::triggered, tree,
                                 [this, nodeId, port]() {
                    openGraphView(debugSource, nodeId, port);
                });
            }
            if (hasTable) {
                QAction* tableAction =
                    menu->addAction(QStringLiteral("View DataFrame..."));
                QObject::connect(tableAction, &QAction::triggered, tree,
                                 [this, nodeId, port]() {
                    openDataFrameView(nodeId, port);
                });
            }
            menu->popup(tree->viewport()->mapToGlobal(pos));
        });
        QObject::connect(tree, &QTreeWidget::itemDoubleClicked, tree,
                         [this](QTreeWidgetItem* item, int) {
            if (graphSpecFor(item)) {
                openGraphView(debugSource,
                              item->data(0, Qt::UserRole).toInt(),
                              item->data(0, Qt::UserRole + 1).toInt());
                return;
            }
            if (isDataFrameOutput(item))
                openDataFrameView(item->data(0, Qt::UserRole).toInt(),
                                  item->data(0, Qt::UserRole + 1).toInt());
        });
        host->shell()->setWorkspaceState(
            panel, QJsonObject{{QStringLiteral("type"), QStringLiteral("econograph.debug")}});
        applyTheme();
        return panel;
    }

    QWidget* restoreDebugPanel() {
        if (debugPanel) {
            if (isPanelAttached(debugPanel)) return nullptr;
            forgetDebugPanel();
        }
        return createDebugPanel();
    }

    void ensureDebugPanel() {
        if (!host || !host->shell()) return;
        if (debugPanel && isPanelAttached(debugPanel)) return;
        if (debugPanel) forgetDebugPanel();
        auto* panel = createDebugPanel();
        if (panel) host->shell()->addRightWidget(panel, "Graph Debug", 1 | 2);
    }

    void clearInspector() {
        if (debugInspector) {
            delete debugInspector;
            debugInspector = nullptr;
        }
        if (debugInspectorTitle) debugInspectorTitle->hide();
        if (debugInspectorEmpty) debugInspectorEmpty->show();
    }

    void rebuildInspector() {
        if (!debugInspectorHost || !debugInspectorLayout) return;
        if (debugInspector) {
            delete debugInspector;
            debugInspector = nullptr;
        }
        if (debugSelectionNode < 0 || !debugSource) {
            clearInspector();
            return;
        }
        auto* graph = debugSource->graph();
        econograph::Node* node = graph ? graph->find(debugSelectionNode) : nullptr;
        if (!node || debugSelectionPort < 0 ||
            debugSelectionPort >= (int)node->outputs.size()) {
            clearInspector();
            return;
        }
        const econograph::PortValue& value = node->outputs[debugSelectionPort];
        if (!value.hasValue) {
            clearInspector();
            return;
        }

        QString title = node->title.empty() ? QStringLiteral("node")
                                            : QString::fromStdString(node->title);
        if (debugSelectionPort < (int)node->outLabels.size() &&
            !node->outLabels[debugSelectionPort].empty()) {
            title += QStringLiteral(" / %1")
                         .arg(QString::fromStdString(node->outLabels[debugSelectionPort]));
        }
        if (debugInspectorTitle) {
            debugInspectorTitle->setText(
                title + QStringLiteral(" \u2014 ") + econograph::portValueText(value));
            debugInspectorTitle->show();
        }
        if (debugInspectorEmpty) debugInspectorEmpty->hide();
        debugInspector = new econograph::ValueInspector(value, debugInspectorHost);
        debugInspectorLayout->addWidget(debugInspector, 1);
    }

    void inspectorSelectionChanged(QTreeWidgetItem* item) {
        if (!item) {
            debugSelectionNode = -1;
            debugSelectionPort = -1;
            clearInspector();
            return;
        }
        const QVariant nodeId = item->data(0, Qt::UserRole);
        const QVariant port = item->data(0, Qt::UserRole + 1);
        if (!nodeId.isValid() || !port.isValid()) {
            debugSelectionNode = -1;
            debugSelectionPort = -1;
            clearInspector();
            return;
        }
        debugSelectionNode = nodeId.toInt();
        debugSelectionPort = port.toInt();
        rebuildInspector();
    }

    void refreshInspectorForNode(int nodeId) {
        if (debugSelectionNode == nodeId) rebuildInspector();
    }

    // Mirrors the active project's outputs. Runs on every pass and whenever
    // the active tab changes, so the right panel follows the canvas.
    void refreshDebugPanel() {
        if (!debugTree) return;
        auto* canvas = activeCanvas();
        if (!canvas || !canvas->graph()) {
            debugItems.clear();
            debugTree->clear();
            debugSource = nullptr;
            debugSelectionNode = -1;
            debugSelectionPort = -1;
            clearInspector();
            return;
        }
        if (debugSource != canvas) {
            debugItems.clear();
            debugTree->clear();
            debugSource = canvas;
            debugSelectionNode = -1;
            debugSelectionPort = -1;
            clearInspector();
        }
        auto* graph = canvas->graph();
        const QPalette palette = debugTree->palette();
        const QColor accent = econograph::theme::accentText(palette);
        const QColor normalText = econograph::theme::panelText(palette);
        const QColor dimText = econograph::theme::dimText(palette);
        std::set<int> present;
        for (const auto& node : graph->nodes) {
            if (node.nOut <= 0) continue;
            present.insert(node.id);
            QTreeWidgetItem* item = nullptr;
            auto it = debugItems.find(node.id);
            if (it == debugItems.end()) {
                item = new QTreeWidgetItem(debugTree);
                debugItems[node.id] = item;
            } else {
                item = it->second;
            }
            QString title = node.title.empty()
                ? (node.type == econograph::NodeType::Script ? QStringLiteral("script")
                                                             : QStringLiteral("node"))
                : QString::fromStdString(node.title);
            const int last = canvas->lastExecutedNode();
            if (node.id == canvas->pausedNode())
                title = QStringLiteral("\u23f8 ") + title;
            else if (node.id == last) title = QStringLiteral("\u25b8 ") + title;
            else if (node.executed) title = QStringLiteral("\u2713 ") + title;
            if (!node.graphError.isEmpty())
                title += QStringLiteral("  \u00b7 graph error");
            item->setText(0, title);
            item->setToolTip(0, node.graphError);
            item->setForeground(0, QBrush(node.id == last ? accent : normalText));
            QFont font = item->font(0);
            font.setBold(true);
            item->setFont(0, font);

            while (item->childCount() > node.nOut)
                delete item->takeChild(item->childCount() - 1);
            for (int i = 0; i < node.nOut; ++i) {
                QString label = QStringLiteral("output %1").arg(i + 1);
                if (i < (int)node.outLabels.size() && !node.outLabels[i].empty())
                    label += QStringLiteral(" (%1)").arg(QString::fromStdString(node.outLabels[i]));
                const bool hasGraphSpec = i < (int)node.outGraphs.size() &&
                                          node.outGraphs[i].present;
                if (hasGraphSpec) label += QStringLiteral("  \u00b7 graph");
                QString value;
                if (i < (int)node.outputs.size() && node.outputs[i].hasValue)
                    value = econograph::portValueText(node.outputs[i]);
                const bool hasValue = !value.isEmpty();
                if (!hasValue) value = QStringLiteral("\u2014");
                QTreeWidgetItem* child = item->child(i);
                if (!child) child = new QTreeWidgetItem(item);
                child->setText(0, label + QStringLiteral(" - ") + value);
                child->setData(0, Qt::UserRole, node.id);
                child->setData(0, Qt::UserRole + 1, i);
                const bool rich = i < (int)node.outputs.size() &&
                    (node.outputs[i].kind == econograph::PortKind::DataFrame ||
                     node.outputs[i].kind == econograph::PortKind::Model ||
                     node.outputs[i].kind == econograph::PortKind::Series ||
                     node.outputs[i].kind == econograph::PortKind::Json ||
                     node.outputs[i].kind == econograph::PortKind::List);
                const bool isDataFrame =
                    i < (int)node.outputs.size() &&
                    node.outputs[i].kind == econograph::PortKind::DataFrame;
                const bool graphSpec = i < (int)node.outGraphs.size() &&
                                       node.outGraphs[i].present;
                child->setToolTip(0, !hasValue ? QString()
                                               : graphSpec
                                                     ? QStringLiteral("Double-click for the @GRAPH view; right-click for graph or table")
                                                     : isDataFrame
                                                           ? QStringLiteral("Double-click for the table")
                                                           : rich ? QStringLiteral("Select to inspect")
                                                                  : QString());
                child->setForeground(0, QBrush(hasValue ? accent : dimText));
            }
            item->setExpanded(true);
        }
        for (auto it = debugItems.begin(); it != debugItems.end(); ) {
            if (present.count(it->first)) { ++it; continue; }
            int index = debugTree->indexOfTopLevelItem(it->second);
            if (index >= 0) delete debugTree->takeTopLevelItem(index);
            it = debugItems.erase(it);
        }

        // Keep the inspector pointed at the selected output, if it still
        // exists; the value itself is refreshed by the run signals.
        if (debugSelectionNode >= 0) {
            auto it = debugItems.find(debugSelectionNode);
            QTreeWidgetItem* wanted = nullptr;
            if (it != debugItems.end() && debugSelectionPort >= 0 &&
                debugSelectionPort < it->second->childCount())
                wanted = it->second->child(debugSelectionPort);
            if (!wanted) {
                debugSelectionNode = -1;
                debugSelectionPort = -1;
                clearInspector();
            } else if (debugTree->currentItem() != wanted) {
                QSignalBlocker blocker(debugTree);
                debugTree->setCurrentItem(wanted);
            }
        }
    }

    QWidget* createGraphLogPage() {
        if (!host || !host->shell()) return nullptr;
        auto* page = new QWidget;
        page->setProperty("econographLog", true);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* log = new QPlainTextEdit(page);
        log->setReadOnly(true);
        log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(log);
        graphLog = log;
        graphLogPage = page;
        host->shell()->setWorkspaceState(
            page, QJsonObject{{QStringLiteral("type"), QStringLiteral("econograph.log")}});
        QPointer<QPlainTextEdit> logGuard(log);
        host->shell()->setWorkspaceStateCapture(page, [logGuard]() {
            return QJsonObject{
                {QStringLiteral("type"), QStringLiteral("econograph.log")},
                {QStringLiteral("text"), logGuard ? logGuard->toPlainText() : QString()}};
        });
        applyTheme();
        return page;
    }

    QWidget* restoreGraphLog(const QJsonObject& state) {
        if (graphLog) {
            if (isPanelAttached(graphLogPage)) return nullptr;
            forgetGraphLog();
        }
        auto* page = createGraphLogPage();
        if (page && graphLog)
            graphLog->setPlainText(state.value(QStringLiteral("text")).toString());
        return page;
    }

    void appendGraphLog(const QString& text) {
        if (!host || !host->shell()) return;
        if (graphLog && !isPanelAttached(graphLogPage)) forgetGraphLog();
        if (!graphLog) {
            auto* page = createGraphLogPage();
            if (!page) return;
            host->shell()->addBottomWidget(page, "Graph", 1 | 2);
        }
        graphLog->appendPlainText(text);
    }

    void renameTab(econograph::GraphCanvas* canvas, const QString& path) {
        if (!canvas || !host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        int idx = tabs->indexOf(canvas);
        if (idx < 0) return;
        tabs->setTabText(idx, path.isEmpty() ? QStringLiteral("Untitled")
                                             : QFileInfo(path).completeBaseName());
    }

    // Saving is always scoped to one project. The file path lives on its
    // canvas, so two open projects can be saved independently.
    void saveProjectFor(econograph::GraphCanvas* canvas) {
        if (!canvas || !canvas->graph()) return;
        QString path = canvas->projectPath();
        if (path.isEmpty()) { saveProjectAsFor(canvas); return; }
        if (canvas->graph()->saveToFile(path)) renameTab(canvas, path);
    }

    void saveProjectAsFor(econograph::GraphCanvas* canvas) {
        if (!canvas || !canvas->graph() || !host || !host->shell()) return;
        QSettings settings("QNEsto", "Econograph");
        // lastFile only seeds the dialog directory; it is not a save target.
        QString last = settings.value("lastFile").toString();
        QString startDir = last.isEmpty() ? QString() : QFileInfo(last).absolutePath();
        QString path = QFileDialog::getSaveFileName(
            host->shell()->window(), "Save Project As", startDir,
            "Graph Files (*.json);;All Files (*)");
        if (path.isEmpty()) return;
        if (!canvas->graph()->saveToFile(path)) return;
        canvas->setProjectPath(path);
        settings.setValue("lastFile", path);
        renameTab(canvas, path);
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

    void updateMenuState() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        QWidget* current = tabs ? tabs->currentWidget() : nullptr;
        bool hasProject = activeCanvas() != nullptr;
        bool onCanvas = qobject_cast<econograph::GraphCanvas*>(current) != nullptr;
        auto* reg = &host->shell()->menuRegistry();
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
        renameTab(canvas, path);
        tabs->setCurrentWidget(canvas);
        QSettings settings("QNEsto", "Econograph");
        settings.setValue("lastFile", path);
        updateMenuState();
        scheduleRunOnOpen(canvas);
    }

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

    QNESTO_MENU("FILE/EXPORT_HAY", "Export to &Hayashi...", "Ctrl+Alt+E", 4, false, false, false)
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
            appendGraphLog(QStringLiteral("export failed: %1").arg(message));
            return;
        }
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QString message = QStringLiteral("Cannot write %1").arg(path);
            QMessageBox::warning(host->shell()->window(), "Export to Hayashi",
                                 message);
            appendGraphLog(QStringLiteral("export failed: %1").arg(message));
            return;
        }
        QTextStream stream(&file);
        stream << script;
        file.close();
        settings.setValue("lastHayExport", path);
        appendGraphLog(QStringLiteral("exported Hayashi script: %1").arg(path));
    }

    QNESTO_MENU("FILE/CLOSE_PROJECT", "Close Project", "Ctrl+Alt+W", 5, false, false, false)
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
        if (!edges.empty() || !nodes.empty()) canvas->rebuildFromGraph();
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
        ensureDebugPanel();
        setDebugHeader(QStringLiteral("Running\u2026"));
        if (auto* canvas = activeCanvas()) canvas->startRun();
    }

    QNESTO_MENU("GRAPH/RUN_DIRTY", "Run &Changed", "F6", 20)
    void runDirtyGraph() {
        ensureDebugPanel();
        setDebugHeader(QStringLiteral("Running dirty\u2026"));
        if (auto* canvas = activeCanvas()) canvas->startDirtyRun();
        updateMenuState();
    }

    QNESTO_MENU("GRAPH/DEBUG", "&Debug Graph", "Ctrl+F5", 21)
    void debugGraph() {
        ensureDebugPanel();
        setDebugHeader(QStringLiteral("Debugging\u2026"));
        if (auto* canvas = activeCanvas()) canvas->startDebug();
    }

    QNESTO_MENU("GRAPH/STEP", "S&tep Node", "F10", 22)
    void stepGraph() {
        ensureDebugPanel();
        if (auto* canvas = activeCanvas()) canvas->stepRun();
    }

    QNESTO_MENU("GRAPH/STOP", "&Stop Graph", "Shift+F5", 23)
    void stopGraph() {
        if (auto* canvas = activeCanvas()) canvas->stopRun();
    }

    QNESTO_MENU("GRAPH/RESET", "&Reset Graph", "Ctrl+Shift+F5", 24)
    void resetGraph() {
        ensureDebugPanel();
        if (auto* canvas = activeCanvas()) canvas->resetRun();
        setDebugHeader(QStringLiteral("Reset \u00b7 ready"));
        refreshDebugPanel();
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
            appendGraphLog(projectLabel(canvas) + QStringLiteral(" › ") + text);
        });
        QObject::connect(canvas, &econograph::GraphCanvas::runStateChanged,
                         [this](bool running) {
            if (running) ensureDebugPanel();
            refreshDebugPanel();
            updateMenuState();
        });
        QObject::connect(canvas, &econograph::GraphCanvas::dirtyStateChanged,
                         [this](bool) { updateMenuState(); });
        QObject::connect(canvas, &econograph::GraphCanvas::stepped,
                         [this]() { refreshDebugPanel(); });
        QObject::connect(canvas->scene(), &QGraphicsScene::selectionChanged,
                         [this]() { updateMenuState(); });
        QObject::connect(canvas, &econograph::GraphCanvas::stepExecuted,
                         [this, canvas](int nodeId, int iteration, int step, const QString& title) {
            ensureDebugPanel();
            if (canvas->graphHasFeedback())
                setDebugHeader(QStringLiteral("Iteration %1 \u00b7 Step %2 \u00b7 %3")
                                   .arg(iteration).arg(step).arg(title));
            else
                setDebugHeader(QStringLiteral("Step %1 \u00b7 %2").arg(step).arg(title));
            refreshDebugPanel();
            refreshInspectorForNode(nodeId);
            openGraphViewsForNode(canvas, nodeId);
        });
        QObject::connect(canvas, &econograph::GraphCanvas::iterationStarted,
                         [this, canvas](int iteration) {
            if (canvas->graphHasFeedback())
                setDebugHeader(QStringLiteral("Iteration %1 \u00b7 ready").arg(iteration));
        });
        QObject::connect(canvas, &econograph::GraphCanvas::debugPausedAfter,
                         [this, canvas](int, int iteration, int step, const QString& title) {
            ensureDebugPanel();
            if (canvas->graphHasFeedback())
                setDebugHeader(QStringLiteral("Paused after %1 \u00b7 Iteration %2 \u00b7 Step %3")
                                   .arg(title).arg(iteration).arg(step));
            else
                setDebugHeader(QStringLiteral("Paused after %1 \u00b7 %2 steps")
                                   .arg(title).arg(step));
            refreshDebugPanel();
        });
        QObject::connect(canvas, &econograph::GraphCanvas::debugStoppedByMacro,
                         [this, canvas](int, int iteration, int step, const QString& title,
                                        const QString& reason, bool assertFailure) {
            ensureDebugPanel();
            QString head;
            if (assertFailure)
                head = QStringLiteral("Assert failed \u00b7 %1").arg(title);
            else
                head = QStringLiteral("Stopped by @STOP \u00b7 %1").arg(title);
            if (canvas->graphHasFeedback())
                head += QStringLiteral(" \u00b7 Iteration %1 \u00b7 Step %2")
                            .arg(iteration).arg(step);
            if (!reason.isEmpty()) head += QStringLiteral(" \u2014 ") + reason;
            setDebugHeader(head);
            refreshDebugPanel();
            rebuildInspector();
            updateMenuState();
        });
        QObject::connect(canvas, &econograph::GraphCanvas::debugPaused,
                         [this, canvas](int, int iteration, int step, const QString& title) {
            ensureDebugPanel();
            if (canvas->graphHasFeedback())
                setDebugHeader(QStringLiteral("Paused at %1 \u00b7 Iteration %2 \u00b7 Step %3")
                                   .arg(title).arg(iteration).arg(step));
            else
                setDebugHeader(QStringLiteral("Paused at %1 \u00b7 %2 steps")
                                   .arg(title).arg(step));
            refreshDebugPanel();
        });
        QObject::connect(canvas, &econograph::GraphCanvas::debugFinished,
                         [this, canvas]() {
            if (canvas->graphHasFeedback()) {
                if (canvas->converged())
                    setDebugHeader(QStringLiteral("Converged \u00b7 %1 iterations \u00b7 %2 steps")
                                       .arg(canvas->iterationsDone())
                                       .arg(canvas->executedSteps()));
                else
                    setDebugHeader(QStringLiteral("Iteration limit \u00b7 %1 iterations \u00b7 %2 steps")
                                       .arg(canvas->iterationsDone())
                                       .arg(canvas->executedSteps()));
            } else {
                setDebugHeader(QStringLiteral("Finished \u00b7 %1 steps")
                                   .arg(canvas->executedSteps()));
            }
            refreshDebugPanel();
            rebuildInspector();
        });
        QObject::connect(canvas, &econograph::GraphCanvas::debugStopped,
                         [this, canvas]() {
            setDebugHeader(QStringLiteral("Stopped \u00b7 %1 steps")
                               .arg(canvas->executedSteps()));
            refreshDebugPanel();
            rebuildInspector();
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
        canvas->rebuildFromGraph();
        canvas->undoStack()->clear();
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
        return makeDataFrameView(canvas, nodeId, port,
                                 title.isEmpty() ? outputTitle(*node, port) : title);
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
                if (page->property("econographCanvas").value<QObject*>() == canvas &&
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
        editor->setProperty("econographCanvas", QVariant::fromValue<QObject*>(canvas));
        editor->setProperty("econographNodeId", nodeId);
        editor->setPlainText(QString::fromStdString(node->script));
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

        // Sync changes back to the node.
        QObject::connect(editor, &QPlainTextEdit::textChanged,
                         [this, canvasGuard, editorGuard, graph, nodeId]() {
            if (!canvasGuard || !editorGuard) return;
            econograph::Node* n = graph->find(nodeId);
            if (!n) return;
            n->script = editorGuard->toPlainText().toStdString();
            if (canvasGuard) canvasGuard->markNodeDirty(nodeId);
            refreshScriptNode(canvasGuard, nodeId);
        });
        return editor;
    }

    // Opens (or focuses) the script editor tab for a node of a given canvas.
    void openScriptEditor(econograph::GraphCanvas* canvas, int nodeId) {
        if (!canvas || !host || !host->shell()) return;
        auto* graph = canvas->graph();
        if (!graph) return;
        econograph::Node* node = graph->find(nodeId);
        if (!node || node->type != econograph::NodeType::Script) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;

        // One editor per (canvas, node), even after the tab was dragged to
        // another center pane: focus the existing page instead of cloning it.
        for (QTabWidget* owner : allTabWidgets()) {
            for (int i = 0; i < owner->count(); ++i) {
                QWidget* w = owner->widget(i);
                if (!w) continue;
                if (w->property("econographCanvas").value<QObject*>() == canvas &&
                    w->property("econographNodeId").toInt() == nodeId) {
                    focusExistingTab(owner, i, w);
                    return;
                }
            }
        }

        auto* editor = createScriptEditor(canvas, nodeId);
        if (!editor) return;
        const QString label = scriptTabLabel(*node);
        int idx = tabs->addTab(editor, label);
        tabs->setTabToolTip(idx, QStringLiteral("%1 \u00b7 node %2")
                                    .arg(label).arg(nodeId));
        tabs->setCurrentIndex(idx);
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
        if (host && host->shell()) {
#if QNESTO_HAS_REFLECTION
            host->shell()->menuRegistry().registrar(controller_);
#else
            controller_.registerStatic(host);
#endif
            if (auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center())) {
                QObject::connect(tabs, &QTabWidget::currentChanged, this,
                                 [this](int) {
                    controller_.updateMenuState();
                    controller_.refreshDebugPanel();
                });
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
                QStringLiteral("econograph.log"),
                [this](const QJsonObject& state) { return controller_.restoreGraphLog(state); });
            host->shell()->registerWorkspaceFactory(
                QStringLiteral("econograph.debug"),
                [this](const QJsonObject&) { return controller_.restoreDebugPanel(); });
            QTimer::singleShot(100, [this]() { controller_.updateMenuState(); });
            // Open a project passed positionally on the QNEsto command line
            // after the shell has restored its workspace and shown the window.
            QTimer::singleShot(0, this, [this]() {
                const QString path = projectPathFromCommandLine();
                if (!path.isEmpty()) controller_.openProjectPath(path);
            });
            QObject::connect(host->shell()->window(), SIGNAL(tabClosed(QWidget*)), this, SLOT(onTabClosed(QWidget*)));
            if (QObject* theme = host->shell()->themeObject())
                QObject::connect(theme, SIGNAL(darkChanged()), this,
                                 SLOT(onThemeChanged()));
            host->ensure_channel("editor.commands");
            auto saveRelay = std::make_shared<SaveCommandRelay>(&controller_);
            saveConn_ = host->bus()->subscribe("editor.commands", saveRelay);
        }
    }
    QList<QObject*> extensions() override { return {}; }
public slots:
    void onThemeChanged() { controller_.applyTheme(); }
    void onTabClosed(QWidget* w) {
        // The shell detaches a tab but does not own its widget. Everything
        // econograph put in the tab area is deleted here (deferred, because
        // the signal arrives while the shell is still closing the tab).
        if (auto* canvas = qobject_cast<econograph::GraphCanvas*>(w)) {
            canvas->stopRun();
            canvas->deleteLater();
        } else if (w && w->property("econographGraphView").toBool()) {
            w->deleteLater();
        } else if (w && w->property("econographDataFrameView").toBool()) {
            w->deleteLater();
        } else if (w && w->property("econographDebug").toBool()) {
            controller_.forgetDebugPanel(w);
            w->deleteLater();
        } else if (w && w->property("econographLog").toBool()) {
            controller_.forgetGraphLog(w);
            w->deleteLater();
        } else if (w && w->property("econographCanvas").isValid()) {
            w->deleteLater();   // script editor owned by a project canvas
        }
        controller_.updateMenuState();
        controller_.refreshDebugPanel();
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
