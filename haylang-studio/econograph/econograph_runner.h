// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

// GraphRunner — widget-free execution of a project graph.
//
// GraphCanvas used to own both the scene and the run loop. Keeping the run
// loop here lets the same orchestration drive a headless process (the project
// daemon / CLI) and a canvas: the graph, ordering, feedback convergence,
// breakpoints and Hayashi session all live in this QObject. The canvas only
// paints what the runner reports through signals.

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "econograph_engine.h"
#include "econograph_hayclient.h"

#if !defined(Q_OS_WASM)
class QProcess;
#endif

namespace econograph {

// A DAP script debug run owned by the plugin controller. Returning a handle
// lets the runner cancel the session when the graph is stopped or destroyed.
class ScriptDebugHandle {
public:
    virtual ~ScriptDebugHandle() = default;
    virtual void cancel() = 0;
};

class GraphRunner : public QObject {
    Q_OBJECT
public:
    explicit GraphRunner(Graph* graph, QObject* parent = nullptr);
    ~GraphRunner() override;

    Graph* graph() const { return graph_; }

    // Selective output materialization. When enabled, only observed outputs
    // (and small scalar outputs) are exported from the Hay session as full
    // envelopes; other rich outputs keep their session reference and a
    // lightweight {kind, summary} descriptor. Disabled by default so headless
    // runs and legacy callers still receive every output.
    void setObservedOutputs(const QSet<quint64>& outputs, bool selective);
    using GraphExportRenderer = std::function<bool(
        const GraphSpec&, const PortValue&, const QString& path, QString* error)>;
    // Optional callback that renders an @GRAPH image for @EXPORT (*.png/svg/pdf).
    void setGraphExportRenderer(GraphExportRenderer renderer) {
        graphExportRenderer_ = std::move(renderer);
    }
    // Fetches a rich output from the Hay session after a selective run.
    void materializeOutput(int nodeId, int port,
                           std::function<void(bool, const QString&)> callback = {});

    // Dirty tracking shared with the editor.
    void markNodeDirty(int nodeId);
    void markAllDirty();
    bool hasDirtyNodes() const;
    void toggleBreakpoint(int nodeId);

    // Optional DAP hook for Node scripts. It is called for script nodes with
    // line breakpoints during a debug run, and for debugScriptNode(). The
    // callback returns an empty function when debugging is not handled (the
    // runner then falls back to the normal Hayashi execution path).
    using ScriptDebugDone = std::function<void(const QString& stdoutText,
                                               const QString& error)>;
    using ScriptDebugLauncher = std::function<std::shared_ptr<ScriptDebugHandle>(
        Node& node, const QString& title, bool stopAtBreakpoints,
        ScriptDebugDone done)>;
    void setScriptDebugLauncher(ScriptDebugLauncher launcher) {
        scriptDebugLauncher_ = std::move(launcher);
    }

    // Runs one script node under the debugger without touching upstream
    // outputs. Used by the script editor "Debug Script" action.
    void debugScriptNode(int nodeId);
    void cancelScriptDebug();
    bool scriptDebugging() const { return scriptDebugHandle_ != nullptr; }

    // Execution controls mirror the old GraphCanvas API.
    void startRun();      // F5: run all remaining nodes
    void startDebug();    // Ctrl+F5: stop at breakpoints
    void startDirtyRun(); // F6: dirty nodes and descendants
    void stepOnce();      // F10
    void stepRun();
    void stopRun();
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

signals:
    void stepped();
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
    // The canvas should repaint this node (tooltip/execution border).
    void nodeStateChanged(int nodeId);
    // The canvas should repaint every execution highlight.
    void executionStateChanged();
    // The canvas should rebuild its node items after a session reset.
    void graphReset();

private:
    void beginSession();
    void markDescendantsDirty(int nodeId);
    void notifyDirtyState();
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
    void runNodeExports(Node& node, const QString& title);
    void launchScript(Node& node);
    void finishScriptRun(int nodeId, const QString& title,
                         const QString& stdoutText, const QString& errorMessage,
                         bool ok);
    void launchScriptWithServer(Node& node, const QString& title);
    void finishServerScript(int nodeId, const QString& title,
                            const QJsonObject& result, const QString& error);
    void finishAfterSummaries(int nodeId, const QString& title,
                              const QJsonObject& result,
                              const QStringList& summaryNames, quint64 token);

    Graph* graph_ = nullptr;
    GraphExportRenderer graphExportRenderer_;
    QSet<quint64> observedOutputs_;
    bool selectiveOutputs_ = false;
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
    bool running_ = false;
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
    ScriptDebugLauncher scriptDebugLauncher_;
    std::shared_ptr<ScriptDebugHandle> scriptDebugHandle_;
    quint64 scriptDebugToken_ = 0;
    int scriptDebugForcedNode_ = -1;
};

} // namespace econograph
