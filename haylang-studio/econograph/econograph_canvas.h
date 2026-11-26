#pragma once

#include "econograph_engine.h"
#include "econograph_hayclient.h"

#include <QGraphicsView>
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
    void startWiring(PortItem* port, bool reversed = false);
    // Whether two ports can be wired: direction, structure and declared types.
    bool canConnectPorts(PortItem* from, PortItem* to, QString* reason = nullptr) const;
    void stepOnce();      // one node (same as stepRun)
    void startRun();      // F5: run all remaining nodes, ignoring breakpoints
    void startDebug();    // Ctrl+F5: run until a breakpoint or the end
    void startDirtyRun(); // F6: run only dirty nodes and their descendants
    void stepRun();       // F10: execute exactly one node
    void stopRun();       // Shift+F5
    void resetRun();
    bool isRunning() const { return running_; }
    bool hasSession() const { return sessionActive_; }
    int lastExecutedNode() const { return lastExecuted_; }
    int executingNode() const { return executing_; }
    int pausedNode() const { return pausedNode_; }
    int executedSteps() const { return stepCount_; }
    int currentIteration() const { return iteration_; }
    int iterationsDone() const { return iterationsDone_; }
    bool converged() const { return converged_; }
    double lastDelta() const { return lastDelta_; }
    bool graphHasFeedback() const { return graph_ && graph_->hasFeedback(); }
    void toggleBreakpoint(int nodeId);
    // Incremental execution: a node is dirty when its script, ports or wiring
    // changed. The flag propagates to descendants; clean nodes keep their
    // outputs between runs.
    void markNodeDirty(int nodeId);
    void markAllDirty();
    bool hasDirtyNodes() const;
signals:
    void stepped();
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
    void debugFinished();
    void debugStopped();
    void nodeTitleChanged(int nodeId, const QString& title);
protected:
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void drawBackground(QPainter* painter, const QRectF& rect) override;
private:
    void beginSession();
    void markDescendantsDirty(int nodeId);
    void notifyDirtyState();
    bool connectionTypesCompatible(const Node& source, int sourcePort,
                                   const Node& target, int targetPort,
                                   QString* reason) const;
    void refreshWiringCompatibility();
    void clearWiringHighlights();
    void failType(Node& node, const QString& title, const QString& message);
    void advance();
    void completeStep(int nodeId, const QString& title);
    void finishNodeRun(int nodeId, const QString& title);
    bool finishIteration();
    void pauseExecution();
    void finishSession();
    void finishByMacro();
    void traceNode(const Node& node, bool outputs);
    bool traceWanted(const Node& node, bool output, int index);
    void refreshExecutionHighlight();
    void launchScript(Node& node);
    void launchScriptWithServer(Node& node, const QString& title);
    void finishServerScript(int nodeId, const QString& title,
                            const QJsonObject& result, const QString& error);

    Graph* graph_;
    QGraphicsScene* scene_;
    PortItem* connectingFrom_ = nullptr;
    bool reversedWiring_ = false;
    WireItem* pendingWire_ = nullptr;
    bool panning_ = false;
    QPoint lastPanPos_;
    bool running_ = false;
    QUndoStack undoStack_;
    qnesto::sdk::HostContext* host_ = nullptr;
    std::unique_ptr<qnesto::sdk::Connection> viewConn_;
    QPointF dragStartPos_;
    QString projectPath_;
    std::vector<int> order_;
    size_t orderIndex_ = 0;
    int stepCount_ = 0;
    int lastExecuted_ = -1;
    int executing_ = -1;
    int pausedNode_ = -1;
    bool sessionActive_ = false;
    bool runAll_ = false;
    bool stopAtBreakpoints_ = false;
    bool feedbackGraph_ = false;
    int iteration_ = 0;
    int iterationStep_ = 0;
    int iterationsDone_ = 0;
    bool converged_ = false;
    double lastDelta_ = 0.0;
    Graph::OutputSnapshot previousOutputs_;
    bool macroStop_ = false;
    bool macroAssert_ = false;
    int macroStopNode_ = -1;
    QString macroStopTitle_;
    QString macroStopReason_;
    bool pauseAfterNode_ = false;
#if !defined(Q_OS_WASM)
    QProcess* process_ = nullptr;
    int processNodeId_ = -1;
    QString hayPath_;
#endif
    HayClient* server_ = nullptr;
    bool serverTried_ = false;
    quint64 serverToken_ = 0;
    NodeItem* draggingNode_ = nullptr;
};

} // namespace econograph
