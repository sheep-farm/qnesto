// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "econograph_engine.h"
#include "econograph_hayclient.h"
#include "econograph_runner.h"
#include "econograph_daemonclient.h"

#include <QGraphicsView>
#include <QHash>
#include <QSet>
#include <functional>
#include <map>
#include <memory>
#include "sdk/qnesto_contract.h"
#include <QUndoStack>
#include <QTimer>
#include <QGraphicsScene>
#include <QGraphicsRectItem>
#if !defined(Q_OS_WASM)
#include <QProcess>
#endif
#include <QGraphicsPathItem>
#include <QGraphicsEllipseItem>
#include <QPen>
#include <QBrush>

namespace econograph {

class NodeItem;
class PortItem;
class WireItem;
class ModelRuntime;
class PortItem : public QGraphicsEllipseItem {
public:
    PortItem(bool isOutput, int index, NodeItem* parent, const QString& label = QString());
    bool isOutput() const { return isOutput_; }
    int index() const { return index_; }
    NodeItem* nodeItem() const { return nodeItem_; }
    QString label() const { return label_; }
    void setHighlighted(bool h) { highlighted_ = h; update(); }
    bool isHighlighted() const { return highlighted_; }
    void setType(const PortType& type);
    PortType declaredType() const { return type_; }
    void setDimmed(bool dimmed) { dimmed_ = dimmed; update(); }
    bool isDimmed() const { return dimmed_; }
protected:
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
private:
    bool isOutput_;
    int index_;
    NodeItem* nodeItem_;
    QString label_;
    PortType type_;
    bool highlighted_ = false;
    bool hovered_ = false;
    bool dimmed_ = false;
};

class NodeItem : public QGraphicsRectItem {
public:
    NodeItem(int nodeId, Graph* graph, QGraphicsItem* parent = nullptr);
    Node* node() const;
    int nodeId() const { return nodeId_; }
    Graph* graph() const { return graph_; }
    PortItem* connectingFrom() const;
    PortItem* inputPort(int idx) const;
    PortItem* outputPort(int idx) const;
    void updatePorts();
    void setExecutionState(bool executing, bool lastExecuted) {
        executing_ = executing;
        lastExecuted_ = lastExecuted;
        update();
    }
protected:
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override;
    QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
private:
    int nodeId_;
    Graph* graph_;
    std::vector<PortItem*> inputPorts_;
    std::vector<PortItem*> outputPorts_;
    bool executing_ = false;
    bool lastExecuted_ = false;
    QPointF dragStartPos_;
};

class WireItem : public QGraphicsPathItem {
public:
    WireItem(PortItem* from, PortItem* to, bool feedback = false);
    void updatePath();
    PortItem* fromPort() const { return from_; }
    PortItem* toPort() const { return to_; }
    bool isFeedback() const { return feedback_; }
    void setInvalid(bool invalid) { invalid_ = invalid; update(); }
    bool isInvalid() const { return invalid_; }
protected:
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override;
    QPainterPath shape() const override;
    void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
private:
    PortItem* from_;
    PortItem* to_;
    bool feedback_ = false;
    bool hovered_ = false;
    bool invalid_ = false;
};

class GraphCanvas : public QGraphicsView {
    Q_OBJECT
public:
    explicit GraphCanvas(Graph* graph, QWidget* parent = nullptr);
    ~GraphCanvas() override;   // the canvas owns its graph
    Graph* graph() const { return graph_; }
    QString projectPath() const { return projectPath_; }
    void setProjectPath(const QString& path) { projectPath_ = path; }
    // Compares the serialized project content with the last saved/loaded
    // snapshot. Runtime state (outputs, dirty flags, breakpoints) is not part
    // of the project JSON, so runs never mark a project modified.
    bool isModified() const;
    void markSaved();
    // Signals that the caller mutated persistent graph state (script, style,
    // layout, wiring, settings). Used for dirty markers and Auto Save.
    void notifyGraphChanged();
    PortItem* connectingFrom() const;
    void setHost(qnesto::sdk::HostContext* host);
    qnesto::sdk::HostContext* host() const { return host_; }
    // Host/clock for live views. It is created lazily and parented to the
    // canvas, so a closed project invalidates its panels instead of running
    // a session that no longer has an owner.
    ModelRuntime* liveRuntime();
    QUndoStack* undoStack() { return &undoStack_; }
    void addNode(NodeType type, float x, float y);
    void rebuildFromGraph();
    void refreshAppearance();
    // Observation materialization: directives and open live panels mark the
    // outputs that must be exported in full; other rich outputs keep only a
    // session reference/descriptor and can be fetched on demand.
    QSet<quint64> observedOutputKeys() const;
    void refreshObservedOutputs();
    void ensureOutputMaterialized(int nodeId, int port);
    void startWiring(PortItem* port, bool reversed = false);
    // Whether two ports can be wired: direction, structure and declared types.
    bool canConnectPorts(PortItem* from, PortItem* to, QString* reason = nullptr) const;
    void stepOnce();      // one node (same as stepRun)
    void startRun();      // F5: run all remaining nodes, ignoring breakpoints
    void startDebug();    // Ctrl+F5: run until a breakpoint or the end
    void debugScriptNode(int nodeId); // debug one script node with hay dap
    void cancelScriptDebug();
    void startDirtyRun(); // F6: run only dirty nodes and their descendants
    void stepRun();       // F10: execute exactly one node
    void stopRun();       // Shift+F5
    void resetRun();
    bool isRunning() const;
    bool hasSession() const;
    int lastExecutedNode() const { return runner_ ? runner_->lastExecutedNode() : -1; }
    int executingNode() const { return runner_ ? runner_->executingNode() : -1; }
    int pausedNode() const { return runner_ ? runner_->pausedNode() : -1; }
    int executedSteps() const { return runner_ ? runner_->executedSteps() : 0; }
    int currentIteration() const { return runner_ ? runner_->currentIteration() : 0; }
    int iterationsDone() const { return runner_ ? runner_->iterationsDone() : 0; }
    bool converged() const { return runner_ && runner_->converged(); }
    double lastDelta() const { return runner_ ? runner_->lastDelta() : 0.0; }
    bool graphHasFeedback() const { return graph_ && graph_->hasFeedback(); }
    void toggleBreakpoint(int nodeId);
    // Incremental execution: a node is dirty when its script, ports or wiring
    // changed. The flag propagates to descendants; clean nodes keep their
    // outputs between runs.
    void markNodeDirty(int nodeId);
    void markAllDirty();
    // Shared selection model: rows refer to the DataFrame of (nodeId, port).
    void setSelection(int nodeId, int port, const QList<int>& rows);
    QList<int> selectionFor(int nodeId, int port) const;
    void addSelectionOutput(int nodeId);
    bool hasDirtyNodes() const;
    // DAP debugging for script nodes.
    void setScriptDebugLauncher(GraphRunner::ScriptDebugLauncher launcher);
    void setScriptBreakpoints(int nodeId, const QList<int>& lines);
    QList<int> scriptBreakpoints(int nodeId) const;
    bool graphHasScriptBreakpoints() const;
signals:
    void stepped();
    // Emitted after a remote/daemon published batch has been copied into the
    // local graph outputs, so declarative views can open on the first run.
    void outputsPublished();
    void outputMaterialized(int nodeId, int port);
    void scriptEditRequested(int nodeId);
    void saveRequested();
    void logMessage(const QString& text);
    void runStateChanged(bool running);
    void stepExecuted(int nodeId, int iteration, int iterationStep, const QString& title);
    void debugPaused(int nodeId, int iteration, int iterationStep, const QString& title);
    void debugPausedAfter(int nodeId, int iteration, int iterationStep, const QString& title);
    void debugStoppedByMacro(int nodeId, int iteration, int iterationStep,
                             const QString& title, const QString& reason,
                             bool assertFailure);
    void iterationStarted(int iteration);
    void dirtyStateChanged(bool hasDirty);
    void graphChanged();
    void debugFinished();
    void debugStopped();
    void nodeTitleChanged(int nodeId, const QString& title);
    void selectionChanged(int nodeId, int port, const QList<int>& rows);
protected:
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void drawBackground(QPainter* painter, const QRectF& rect) override;
    void changeEvent(QEvent* event) override;
private:
    void applySelectionOutput(int nodeId, int port, const QList<int>& rows);
    void refreshSelectionOutputs(bool allowRefresh);
    void refreshSelectionAfterNode(int nodeId);
    int selectionPortFor(int nodeId) const;
    enum class DaemonOp { None, Run, Debug, DirtyRun, Step, Stop, Reset };
    void dispatchLocal(DaemonOp op);
    void startDaemonOrLocal(DaemonOp op);
    bool daemonUsable() const;
    bool ensureDaemon();
    void flushDaemonCommand();
    void daemonFailed(const QString& reason);
    void daemonRunState(bool running, bool session);
    bool usesSelectiveMaterialization() const;
    bool localRunnerActive() const;
    void pushDaemonWatch();
    void applyPublished(const QJsonArray& outputs, const QJsonArray& errors);
    void updateDaemonStale();
    bool connectionTypesCompatible(const Node& source, int sourcePort,
                                   const Node& target, int targetPort,
                                   QString* reason) const;
    void applyCanvasStyle();
    void refreshWiringCompatibility();
    void clearWiringHighlights();
    void refreshExecutionHighlight();
    void updateNodeItem(int nodeId);

    Graph* graph_;
    QGraphicsScene* scene_;
    PortItem* connectingFrom_ = nullptr;
    bool reversedWiring_ = false;
    WireItem* pendingWire_ = nullptr;
    bool panning_ = false;
    QPoint lastPanPos_;
    QHash<quint64, QList<int>> selections_;
    bool applyingSelection_ = false;
    bool running_ = false;
    QUndoStack undoStack_;
    QJsonObject savedState_;
    qnesto::sdk::HostContext* host_ = nullptr;
    std::unique_ptr<qnesto::sdk::Connection> viewConn_;
    QPointF dragStartPos_;
    QString projectPath_;
    QSet<quint64> pendingMaterializations_;
    quint64 materializationEpoch_ = 0;
    GraphRunner* runner_ = nullptr;
    NodeItem* draggingNode_ = nullptr;
#if !defined(Q_OS_WASM)
    DaemonClient* daemon_ = nullptr;
    QProcess* daemonProcess_ = nullptr;
    QString daemonSocket_;
    QByteArray daemonStdout_;
    DaemonOp pendingDaemonOp_ = DaemonOp::None;
    bool daemonWatchDirty_ = true;
    bool daemonStarting_ = false;
    bool daemonReady_ = false;
    bool daemonFailed_ = false;
    bool daemonGraphStale_ = true;
    bool daemonAwaitingRun_ = false;
    bool remoteRunning_ = false;
    bool remoteSession_ = false;
    int remoteLast_ = -1;
    quint64 daemonVersion_ = 0;
#endif
};

} // namespace econograph
