// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "econograph_runner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextStream>

#if !defined(Q_OS_WASM)
#include <QProcess>
#endif

#include <cmath>
#include <memory>
#include <set>
#include <vector>

namespace econograph {

namespace {

QString exportField(const QString& value, QChar delimiter) {
    if (!value.contains(delimiter) && !value.contains(QLatin1Char('"')) &&
        !value.contains(QLatin1Char('\n')) && !value.contains(QLatin1Char('\r')))
        return value;
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

bool writeDataFrameDelimited(const PortValue& value, const QString& path,
                             QChar delimiter, QString* error) {
    if (value.kind != PortKind::DataFrame) {
        if (error) *error = QStringLiteral("requires a DataFrame output");
        return false;
    }
    if (!value.materialized || value.rich.isEmpty()) {
        if (error) *error = QStringLiteral("DataFrame output was not materialized");
        return false;
    }
    const QJsonArray columns =
        value.rich.value(QStringLiteral("columns")).toArray();
    if (columns.isEmpty()) {
        if (error) *error = QStringLiteral("DataFrame has no columns");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    QTextStream out(&file);
    QStringList names;
    QVector<QJsonArray> values;
    int rows = 0;
    for (const QJsonValue& entry : columns) {
        const QJsonObject column = entry.toObject();
        names << exportField(column.value(QStringLiteral("name")).toString(),
                             delimiter);
        const QJsonArray columnValues =
            column.value(QStringLiteral("values")).toArray();
        values << columnValues;
        rows = std::max(rows, int(columnValues.size()));
    }
    out << names.join(delimiter) << '\n';
    for (int row = 0; row < rows; ++row) {
        QStringList fields;
        for (const QJsonArray& column : values) {
            const QString text = row < column.size()
                ? column.at(row).toVariant().toString() : QString();
            fields << exportField(text, delimiter);
        }
        out << fields.join(delimiter) << '\n';
    }
    if (out.status() != QTextStream::Ok) {
        if (error) *error = QStringLiteral("could not write %1").arg(path);
        return false;
    }
    return true;
}

QString resolveExportPath(const Graph* graph, const QString& rawPath) {
    QString path = rawPath;
    if (path == QLatin1String("~"))
        path = QDir::homePath();
    else if (path.startsWith(QLatin1String("~/")) ||
             path.startsWith(QLatin1String("~\\")))
        path = QDir::homePath() + path.mid(1);
    if (!QDir::isRelativePath(path)) return QDir::cleanPath(path);
    const QString base = graph && !graph->macroBaseDir.isEmpty()
        ? graph->macroBaseDir : QDir::currentPath();
    return QDir::cleanPath(QDir(base).filePath(path));
}

QString exportTextContent(const PortValue& value) {
    if (value.kind == PortKind::Text) return value.text;
    return portValueText(value);
}

bool writeTextFile(const QString& path, const QString& content, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray bytes = content.toUtf8();
    if (content.isEmpty() || bytes.endsWith('\n')) {
        if (!file.write(content.toUtf8()) && file.error() != QFile::NoError) {
            if (error) *error = file.errorString();
            return false;
        }
    } else {
        const QByteArray withNewline = bytes + '\n';
        if (!file.write(withNewline) && file.error() != QFile::NoError) {
            if (error) *error = file.errorString();
            return false;
        }
    }
    return true;
}

} // namespace

GraphRunner::GraphRunner(Graph* graph, QObject* parent)
    : QObject(parent), graph_(graph) {}

GraphRunner::~GraphRunner() {
    // Cancel in-flight callbacks without emitting debug signals: the canvas
    // may already be tearing down.
    ++serverToken_;
    sessionActive_ = false;
    cancelScriptDebug();
    scriptDebugLauncher_ = nullptr;
#if !defined(Q_OS_WASM)
    if (process_) {
        process_->setProperty("cancelled", true);
        if (process_->state() != QProcess::NotRunning) {
            process_->kill();
            process_->waitForFinished(300);
        }
        process_ = nullptr;
    }
#endif
    delete server_;
    server_ = nullptr;
}

void GraphRunner::setObservedOutputs(const QSet<quint64>& outputs,
                                     bool selective) {
    observedOutputs_ = outputs;
    selectiveOutputs_ = selective;
}

void GraphRunner::materializeOutput(int nodeId, int port,
                                    std::function<void(bool, const QString&)> callback) {
    auto finish = [&callback](bool ok, const QString& error) {
        if (callback) callback(ok, error);
    };
    Node* node = graph_ ? graph_->find(nodeId) : nullptr;
    if (!node || port < 0 || port >= int(node->outputs.size())) {
        finish(false, QStringLiteral("unknown output"));
        return;
    }
    PortValue& current = node->outputs[port];
    if (!current.hasValue) {
        finish(false, QStringLiteral("output has no value"));
        return;
    }
    if (current.materialized) {
        finish(true, QString());
        return;
    }
    if (current.sessionRef.isEmpty()) {
        finish(false, QStringLiteral("output has no session reference"));
        return;
    }
    if (!server_ || !server_->isReady()) {
        finish(false, QStringLiteral("Hayashi session is not available"));
        return;
    }
    const QString reference = current.sessionRef;
    server_->get(reference, [this, nodeId, port, reference,
                             callback](const QJsonObject& result,
                                       const QString& error) {
        if (!error.isEmpty()) {
            if (callback) callback(false, error);
            return;
        }
        Node* node = graph_ ? graph_->find(nodeId) : nullptr;
        if (!node || port < 0 || port >= int(node->outputs.size())) {
            if (callback) callback(false, QStringLiteral("node no longer exists"));
            return;
        }
        PortValue value = portFromEnvelope(result);
        value.sessionRef = reference;
        value.materialized = true;
        node->outputs[port] = value;
        emit nodeStateChanged(nodeId);
        if (callback) callback(true, QString());
    });
}

static bool isCheapServerOutputKind(const QString& kind) {
    return kind == QLatin1String("number") || kind == QLatin1String("int") ||
           kind == QLatin1String("bool") || kind == QLatin1String("text");
}

void GraphRunner::beginSession() {
    if (!graph_) return;
    order_ = graph_->evaluationOrder();
    for (auto& n : graph_->nodes) {
        n.inputs.assign(n.nIn, PortValue{});
        n.outputs.assign(n.nOut, PortValue{});
        for (size_t i = 0; i < n.initialOutputs.size() && i < n.outputs.size(); ++i)
            n.outputs[i] = n.initialOutputs[i];
        n.scriptError.clear();
        n.executed = false;
    }
    orderIndex_ = 0;
    stepCount_ = 0;
    iterationStep_ = 0;
    iteration_ = 1;
    iterationsDone_ = 0;
    converged_ = false;
    lastDelta_ = 0.0;
    lastExecuted_ = -1;
    executing_ = -1;
    pausedNode_ = -1;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    sessionActive_ = false;
    feedbackGraph_ = graph_->hasFeedback();
    previousOutputs_ = graph_->snapshotOutputs();
    emit graphReset();
    if (graph_->nodes.empty()) {
        emit logMessage(QStringLiteral("debug: nothing to run"));
        return;
    }
    if (order_.size() != graph_->nodes.size()) {
        emit logMessage(QStringLiteral(
            "debug: algebraic loop without a feedback wire"));
        return;
    }
    sessionActive_ = true;
    emit logMessage(QStringLiteral("debug: %1 nodes%2")
                        .arg((int)order_.size())
                        .arg(feedbackGraph_ ? QStringLiteral(" with feedback")
                                            : QString()));
    emit iterationStarted(iteration_);
    emit stepped();
}

void GraphRunner::markDescendantsDirty(int nodeId) {
    if (!graph_) return;
    // Feedback graphs re-run as a whole, so every node is treated as dirty.
    if (graph_->hasFeedback()) {
        markAllDirty();
        return;
    }
    std::vector<int> stack{nodeId};
    std::set<int> seen{nodeId};
    while (!stack.empty()) {
        const int current = stack.back();
        stack.pop_back();
        for (const auto& edge : graph_->edges) {
            if (edge.feedback || edge.from != current) continue;
            if (Node* target = graph_->find(edge.to)) target->dirty = true;
            if (seen.insert(edge.to).second) stack.push_back(edge.to);
        }
    }
}

void GraphRunner::markNodeDirty(int nodeId) {
    if (!graph_) return;
    if (Node* node = graph_->find(nodeId)) node->dirty = true;
    markDescendantsDirty(nodeId);
    notifyDirtyState();
}

void GraphRunner::notifyDirtyState() {
    emit dirtyStateChanged(hasDirtyNodes());
}

void GraphRunner::failType(Node& node, const QString& title, const QString& message) {
    node.scriptError = message.toStdString();
    emit logMessage(QStringLiteral("[%1] type error: %2").arg(title, message));
    emit nodeStateChanged(node.id);
    stopRun();
}

void GraphRunner::markAllDirty() {
    if (!graph_) return;
    for (auto& node : graph_->nodes) node.dirty = true;
    notifyDirtyState();
}

bool GraphRunner::hasDirtyNodes() const {
    if (!graph_) return false;
    for (const auto& node : graph_->nodes)
        if (node.dirty) return true;
    return false;
}

void GraphRunner::startDirtyRun() {
    if (!graph_ || running_) return;
    if (graph_->nodes.empty()) {
        emit logMessage(QStringLiteral("debug: nothing to run"));
        return;
    }
    // A paused session must not continue with a partial order.
    if (sessionActive_) stopRun();

    if (graph_->hasFeedback()) {
        emit logMessage(QStringLiteral(
            "debug: feedback graph, incremental run falls back to all nodes"));
        startRun();
        return;
    }
    if (!hasDirtyNodes()) {
        emit logMessage(QStringLiteral("debug: no changed nodes"));
        return;
    }

    const std::vector<int> fullOrder = graph_->evaluationOrder();
    if (fullOrder.size() != graph_->nodes.size()) {
        emit logMessage(QStringLiteral(
            "debug: algebraic loop without a feedback wire"));
        return;
    }
    order_.clear();
    for (int id : fullOrder) {
        const Node* node = graph_->find(id);
        if (node && node->dirty) order_.push_back(id);
    }
    // Clean nodes keep their outputs and inputs; nothing is cleared here.
    orderIndex_ = 0;
    stepCount_ = 0;
    iterationStep_ = 0;
    iteration_ = 1;
    iterationsDone_ = 0;
    converged_ = false;
    lastDelta_ = 0.0;
    lastExecuted_ = -1;
    executing_ = -1;
    pausedNode_ = -1;
    runAll_ = true;
    stopAtBreakpoints_ = false;
    feedbackGraph_ = false;
    previousOutputs_ = graph_->snapshotOutputs();
    sessionActive_ = true;
    emit logMessage(QStringLiteral("debug: %1 changed nodes").arg((int)order_.size()));
    emit iterationStarted(iteration_);
    emit stepped();
    advance();
}

void GraphRunner::startRun() {
    if (!graph_ || running_) return;
    if (!sessionActive_) beginSession();
    if (!sessionActive_) return;
    runAll_ = true;
    stopAtBreakpoints_ = false;   // F5 runs to the end
    pausedNode_ = -1;
    advance();
}

void GraphRunner::startDebug() {
    if (!graph_ || running_) return;
    if (!sessionActive_) beginSession();
    if (!sessionActive_) return;
    runAll_ = true;
    stopAtBreakpoints_ = true;    // Ctrl+F5 stops at breakpoints
    advance();
}

void GraphRunner::stepRun() {
    if (!graph_ || running_) return;
    if (!sessionActive_) beginSession();
    if (!sessionActive_) return;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    advance();
}

void GraphRunner::stepOnce() {
    stepRun();
}

void GraphRunner::toggleBreakpoint(int nodeId) {
    Node* node = graph_ ? graph_->find(nodeId) : nullptr;
    if (!node) return;
    node->breakpoint = !node->breakpoint;
    const QString title = node->title.empty()
        ? QStringLiteral("node")
        : QString::fromStdString(node->title);
    emit logMessage(QStringLiteral("debug: breakpoint %1 at %2")
                        .arg(node->breakpoint ? QStringLiteral("set")
                                              : QStringLiteral("removed"), title));
    emit nodeStateChanged(nodeId);
}

void GraphRunner::debugScriptNode(int nodeId) {
    if (!graph_ || running_) return;
    Node* node = graph_->find(nodeId);
    if (!node || node->type != NodeType::Script || node->script.empty()) return;
    if (!scriptDebugLauncher_) return;
    if (sessionActive_) stopRun();

    order_ = {nodeId};
    orderIndex_ = 0;
    stepCount_ = 0;
    iterationStep_ = 0;
    iteration_ = 1;
    iterationsDone_ = 0;
    converged_ = false;
    lastExecuted_ = -1;
    executing_ = -1;
    pausedNode_ = -1;
    feedbackGraph_ = false;
    runAll_ = true;
    stopAtBreakpoints_ = true;
    previousOutputs_ = graph_->snapshotOutputs();
    sessionActive_ = true;
    scriptDebugForcedNode_ = nodeId;
    const QString title = node->title.empty()
        ? QStringLiteral("script")
        : QString::fromStdString(node->title);
    emit logMessage(QStringLiteral("debug: debugging %1").arg(title));
    emit iterationStarted(iteration_);
    emit stepped();
    advance();
}

void GraphRunner::cancelScriptDebug() {
    ++scriptDebugToken_;
    if (scriptDebugHandle_) {
        auto handle = std::move(scriptDebugHandle_);
        scriptDebugHandle_.reset();
        handle->cancel();
    }
    scriptDebugForcedNode_ = -1;
}

void GraphRunner::pauseExecution() {
    running_ = false;
    executing_ = -1;
    emit executionStateChanged();
    emit runStateChanged(false);
}

bool GraphRunner::finishIteration() {
    iterationsDone_ = iteration_;
    if (!feedbackGraph_) {
        finishSession();
        return false;
    }
    lastDelta_ = graph_->outputDelta(previousOutputs_);
    const double tolerance = graph_->tolerance > 0.0 ? graph_->tolerance : 1e-6;
    const int limit = graph_->maxIterations > 0 ? graph_->maxIterations : 64;
    if (lastDelta_ <= tolerance) {
        converged_ = true;
        emit logMessage(QStringLiteral("debug: converged after %1 iterations (delta %2)")
                            .arg(iteration_).arg(lastDelta_));
        finishSession();
        return false;
    }
    if (iteration_ >= limit) {
        emit logMessage(QStringLiteral("debug: iteration limit reached (%1), delta %2")
                            .arg(iteration_).arg(lastDelta_));
        finishSession();
        return false;
    }
    ++iteration_;
    orderIndex_ = 0;
    iterationStep_ = 0;
    previousOutputs_ = graph_->snapshotOutputs();
    emit logMessage(QStringLiteral("debug: iteration %1").arg(iteration_));
    return true;
}

void GraphRunner::advance() {
    if (!graph_ || !sessionActive_) return;
    while (sessionActive_) {
        if (orderIndex_ >= order_.size()) {
            if (!finishIteration()) return;
            emit iterationStarted(iteration_);
            if (!runAll_) {
                pauseExecution();
                return;
            }
            continue;
        }
        Node* node = graph_->find(order_[orderIndex_]);
        if (!node) { ++orderIndex_; continue; }
        const int nodeId = node->id;
        const QString title = node->title.empty()
            ? (node->type == NodeType::Script ? QStringLiteral("script")
                                              : QStringLiteral("node"))
            : QString::fromStdString(node->title);

        // A breakpoint pauses before the node runs; resuming executes it.
        if (stopAtBreakpoints_ && node->breakpoint && pausedNode_ != nodeId &&
            scriptDebugForcedNode_ != nodeId) {
            pausedNode_ = nodeId;
            executing_ = nodeId;
            running_ = false;
            emit executionStateChanged();
            emit logMessage(QStringLiteral("debug: breakpoint at %1").arg(title));
            emit debugPaused(nodeId, iteration_, iterationStep_ + 1, title);
            emit runStateChanged(false);
            return;
        }
        pausedNode_ = -1;
        ++orderIndex_;
        executing_ = nodeId;
        if (!running_) {
            running_ = true;
            emit runStateChanged(true);
        }
        emit executionStateChanged();
        graph_->collectInputs(*node, feedbackGraph_ ? &previousOutputs_ : nullptr);
        QString typeError;
        if (!graph_->validateInputTypes(*node, &typeError)) {
            failType(*node, title, typeError);
            return;
        }
        if (node->type == NodeType::Script && !node->script.empty()) {
            traceNode(*node, false);
            launchScript(*node);   // runs asynchronously; finishNodeRun continues
            return;
        }
        if (node->execute) node->execute(*node);
        QString outputError;
        if (!graph_->validateOutputTypes(*node, &outputError)) {
            failType(*node, title, outputError);
            return;
        }
        completeStep(nodeId, title);
        if (!runAll_) {
            if (orderIndex_ >= order_.size()) {
                if (!finishIteration()) return;
                emit iterationStarted(iteration_);
            }
            pauseExecution();
            return;
        }
    }
}

void GraphRunner::completeStep(int nodeId, const QString& title) {
    if (Node* node = graph_ ? graph_->find(nodeId) : nullptr) {
        node->executed = true;
        // A failed node stays dirty so the next incremental run retries it.
        if (node->scriptError.empty()) node->dirty = false;
    }
    notifyDirtyState();
    ++stepCount_;
    ++iterationStep_;
    lastExecuted_ = nodeId;
    executing_ = -1;
    emit executionStateChanged();
    if (feedbackGraph_)
        emit logMessage(QStringLiteral("debug: iteration %1, step %2: %3")
                            .arg(iteration_).arg(iterationStep_).arg(title));
    else
        emit logMessage(QStringLiteral("debug: step %1: %2").arg(stepCount_).arg(title));
    emit stepExecuted(nodeId, iteration_, iterationStep_, title);
    emit stepped();
}

void GraphRunner::runNodeExports(Node& node, const QString& title) {
    if (!node.exportError.isEmpty())
        emit logMessage(QStringLiteral("[%1] export error: %2")
                            .arg(title, node.exportError));
    for (const ExportSpec& spec : node.exports) {
        if (!spec.error.isEmpty()) {
            emit logMessage(QStringLiteral("[%1] export error: %2")
                                .arg(title, spec.error));
            continue;
        }
        if (spec.port < 0 || spec.port >= (int)node.outputs.size()) {
            emit logMessage(QStringLiteral("[%1] export error: %2: invalid output")
                                .arg(title, spec.path));
            continue;
        }
        const PortValue& value = node.outputs[spec.port];
        if (!value.hasValue) {
            emit logMessage(QStringLiteral("[%1] export error: %2: output has no value")
                                .arg(title, spec.path));
            continue;
        }
        const QString path = resolveExportPath(graph_, spec.path);
        const QString directory = QFileInfo(path).absolutePath();
        if (!directory.isEmpty() && !QDir().mkpath(directory)) {
            emit logMessage(QStringLiteral("[%1] export error: %2: cannot create directory %3")
                                .arg(title, path, directory));
            continue;
        }
        QString error;
        bool ok = false;
        if (spec.graph) {
            if (!graphExportRenderer_) {
                error = QStringLiteral("plot backend is not available");
            } else if (spec.port >= (int)node.outGraphs.size() ||
                       !node.outGraphs[spec.port].present) {
                error = QStringLiteral("@GRAPH spec is missing for this output");
            } else {
                ok = graphExportRenderer_(node.outGraphs[spec.port], value,
                                          path, &error);
            }
        } else if (spec.format == QLatin1String("csv") ||
                   spec.format == QLatin1String("tsv")) {
            if (value.kind != PortKind::DataFrame) {
                error = QStringLiteral(".%1 export requires a DataFrame output")
                            .arg(spec.format);
            } else {
                ok = writeDataFrameDelimited(
                    value, path,
                    spec.format == QLatin1String("tsv") ? QLatin1Char('\t')
                                                         : QLatin1Char(','),
                    &error);
            }
        } else if (spec.format == QLatin1String("json")) {
            if (value.kind == PortKind::DataFrame && value.rich.isEmpty()) {
                error = QStringLiteral("DataFrame output was not materialized");
            } else {
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    error = file.errorString();
                } else {
                    const QByteArray bytes =
                        QJsonDocument(portValueEnvelope(value)).toJson(
                            QJsonDocument::Indented);
                    if (file.write(bytes) != bytes.size()) {
                        error = file.errorString().isEmpty()
                            ? QStringLiteral("could not write %1").arg(path)
                            : file.errorString();
                    } else {
                        ok = true;
                    }
                }
            }
        } else if (spec.format == QLatin1String("txt") ||
                   spec.format == QLatin1String("md")) {
            ok = writeTextFile(path, exportTextContent(value), &error);
        } else {
            error = QStringLiteral("unsupported export extension '.%1'")
                        .arg(spec.format);
        }
        if (!ok) {
            emit logMessage(QStringLiteral("[%1] export error: %2: %3")
                                .arg(title, path,
                                     error.isEmpty()
                                         ? QStringLiteral("export failed")
                                         : error));
        } else {
            emit logMessage(QStringLiteral("[%1] exported %2")
                                .arg(title, path));
        }
    }
}

void GraphRunner::finishNodeRun(int nodeId, const QString& title) {
    if (!sessionActive_) return;
    Node* finished = graph_ ? graph_->find(nodeId) : nullptr;
    if (finished && finished->scriptError.empty())
        runNodeExports(*finished, title);
    completeStep(nodeId, title);
    if (macroStop_) {
        finishByMacro();
        return;
    }
    if (pauseAfterNode_) {
        pauseAfterNode_ = false;
        if (stopAtBreakpoints_ && runAll_) {
            running_ = false;
            executing_ = -1;
            emit executionStateChanged();
            emit logMessage(QStringLiteral("debug: paused after %1").arg(title));
            emit debugPausedAfter(nodeId, iteration_, iterationStep_, title);
            emit runStateChanged(false);
            return;
        }
    }
    if (!runAll_) {
        if (orderIndex_ >= order_.size()) {
            if (!finishIteration()) return;
            emit iterationStarted(iteration_);
        }
        pauseExecution();
        return;
    }
    advance();
}

void GraphRunner::finishSession() {
    const bool hadSession = sessionActive_;
    sessionActive_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    running_ = false;
    executing_ = -1;
    pausedNode_ = -1;
    pauseAfterNode_ = false;
    macroStop_ = false;
    macroAssert_ = false;
    scriptDebugForcedNode_ = -1;
    emit executionStateChanged();
    if (hadSession) {
        if (feedbackGraph_)
            emit logMessage(QStringLiteral("debug: finished (%1 iterations, %2 steps)")
                                .arg(iterationsDone_).arg(stepCount_));
        else
            emit logMessage(QStringLiteral("debug: finished (%1 steps)").arg(stepCount_));
        emit debugFinished();
    }
    emit runStateChanged(false);
}

void GraphRunner::stopRun() {
    ++serverToken_;
    cancelScriptDebug();
    const bool active = running_ || sessionActive_;
    running_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    sessionActive_ = false;
    executing_ = -1;
    pausedNode_ = -1;
    pauseAfterNode_ = false;
    macroStop_ = false;
    macroAssert_ = false;
#if !defined(Q_OS_WASM)
    if (process_) {
        process_->setProperty("cancelled", true);
        if (process_->state() != QProcess::NotRunning) process_->kill();
    }
#endif
    emit executionStateChanged();
    if (active) {
        emit logMessage(QStringLiteral("debug: stopped after %1 steps").arg(stepCount_));
        emit debugStopped();
        emit runStateChanged(false);
    }
}

void GraphRunner::resetRun() {
    stopRun();
    if (server_) server_->resetSession();
    if (!graph_) return;
    markAllDirty();
    for (auto& n : graph_->nodes) {
        n.inputs.assign(n.nIn, PortValue{});
        n.outputs.assign(n.nOut, PortValue{});
        for (size_t i = 0; i < n.initialOutputs.size() && i < n.outputs.size(); ++i)
            n.outputs[i] = n.initialOutputs[i];
        n.scriptError.clear();
        n.executed = false;
    }
    macroStop_ = false;
    macroAssert_ = false;
    macroStopNode_ = -1;
    macroStopTitle_.clear();
    macroStopReason_.clear();
    pauseAfterNode_ = false;
    order_.clear();
    orderIndex_ = 0;
    stepCount_ = 0;
    iterationStep_ = 0;
    iteration_ = 0;
    iterationsDone_ = 0;
    converged_ = false;
    lastDelta_ = 0.0;
    lastExecuted_ = -1;
    executing_ = -1;
    pausedNode_ = -1;
    sessionActive_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    feedbackGraph_ = false;
    previousOutputs_.clear();
    emit graphReset();
    emit stepped();
}

bool GraphRunner::traceWanted(const Node& node, bool output, int index) {
    if (node.traceAll) return true;
    QString label;
    if (output) {
        if (index < (int)node.outLabels.size())
            label = QString::fromStdString(node.outLabels[index]);
    } else {
        if (index < (int)node.inLabels.size())
            label = QString::fromStdString(node.inLabels[index]);
    }
    const QString cardinal = QString::number(index + 1);
    for (const auto& raw : node.traceTokens) {
        const QString token = QString::fromStdString(raw);
        if (token == QLatin1String("all")) return true;
        if (token == QLatin1String("in") && !output) return true;
        if (token == QLatin1String("out") && output) return true;
        if (!label.isEmpty() && token == label) return true;
        if (token == cardinal) return true;
    }
    return false;
}

void GraphRunner::traceNode(const Node& node, bool outputs) {
    if (!node.traceAll && node.traceTokens.empty()) return;
    const QString title = node.title.empty()
        ? (node.type == NodeType::Script ? QStringLiteral("script")
                                         : QStringLiteral("node"))
        : QString::fromStdString(node.title);
    QStringList parts;
    const int count = outputs ? node.nOut : node.nIn;
    for (int i = 0; i < count; ++i) {
        if (!traceWanted(node, outputs, i)) continue;
        const std::vector<std::string>& labels = outputs ? node.outLabels : node.inLabels;
        const QString label = i < (int)labels.size() && !labels[i].empty()
            ? QString::fromStdString(labels[i])
            : QString::number(i + 1);
        const PortValue& value = outputs
            ? (i < (int)node.outputs.size() ? node.outputs[i] : PortValue{})
            : (i < (int)node.inputs.size() ? node.inputs[i] : PortValue{});
        QString text = portValueText(value);
        if (text.isEmpty()) text = QStringLiteral("\u2014");
        parts << label + QStringLiteral(" = ") + text;
    }
    if (parts.isEmpty()) return;
    emit logMessage(QStringLiteral("[TRACE %1] %2: %3")
                        .arg(title, outputs ? QStringLiteral("out")
                                            : QStringLiteral("in"),
                             parts.join(QStringLiteral(", "))));
}

void GraphRunner::finishByMacro() {
    const bool assertFailure = macroAssert_;
    const QString title = macroStopTitle_;
    const QString reason = macroStopReason_;
    const int nodeId = macroStopNode_;
    const int iteration = iteration_;
    const int step = iterationStep_;

    macroStop_ = false;
    macroAssert_ = false;
    macroStopNode_ = -1;
    macroStopTitle_.clear();
    macroStopReason_.clear();
    pauseAfterNode_ = false;
    scriptDebugForcedNode_ = -1;

    sessionActive_ = false;
    runAll_ = false;
    stopAtBreakpoints_ = false;
    running_ = false;
    executing_ = -1;
    pausedNode_ = -1;
    emit executionStateChanged();

    QString message = assertFailure
        ? QStringLiteral("debug: assert failed at %1").arg(title)
        : QStringLiteral("debug: stopped by @STOP at %1").arg(title);
    if (!reason.isEmpty()) message += QStringLiteral(": ") + reason;
    emit logMessage(message);
    emit debugStoppedByMacro(nodeId, iteration, step, title, reason, assertFailure);
    emit runStateChanged(false);
}

void GraphRunner::launchScriptWithServer(Node& node, const QString& title) {
    const int nodeId = node.id;
    // Session variables are namespaced per node: every output must stay
    // addressable after later nodes run, and inputs must not collide either.
    const std::string prefix = "__n" + std::to_string(nodeId) + "_";
    const std::string scalarPrefix = prefix + "in_";
    const std::string listPrefix = prefix + "inlist_";
    const std::string outputPrefix = prefix + "out_";
    const std::string program = graph_->scriptProgramBound(
        node, scalarPrefix, listPrefix, outputPrefix);

    // Only bind the variables the script really reads. Sending a model as a
    // list, for example, is invalid in the runtime and must not happen for
    // scripts that never use @INLIST.
    QJsonObject inputs;
    for (int i = 0; i < node.nIn; ++i) {
        const PortValue& value = i < (int)node.inputs.size()
            ? node.inputs[i] : PortValue{};
        const bool wantsScalar = program.find(scalarPrefix + std::to_string(i + 1)) !=
                                 std::string::npos;
        const bool wantsList = program.find(listPrefix + std::to_string(i + 1)) !=
                               std::string::npos;
        if (!wantsScalar && !wantsList) continue;

        const QString name = QString::fromStdString(scalarPrefix) +
                             QString::number(i + 1);
        const QString listName = QString::fromStdString(listPrefix) +
                                 QString::number(i + 1);
        const bool byRef = !value.sessionRef.isEmpty() && !value.delayed;
        // Match the legacy substitution: an unconnected input reads as zero
        // unless a default was declared.
        PortValue bound = value;
        if (!bound.hasValue) {
            bound = PortValue{};
            bound.number = 0.0;
            bound.hasValue = true;
        }

        if (wantsScalar) {
            if (byRef) {
                inputs[name] = QJsonObject{{"ref", value.sessionRef}};
            } else if (value.kind == PortKind::Model && value.hasValue) {
                node.scriptError = "a model fed through a feedback edge cannot be "
                                   "serialized; remove the feedback edge";
                emit logMessage(QStringLiteral("[%1] %2")
                                    .arg(title, QString::fromStdString(node.scriptError)));
                finishNodeRun(nodeId, title);
                return;
            } else {
                inputs[name] = QJsonObject{{"value", portValueEnvelope(bound)}};
            }
        }
        if (wantsList)
            inputs[listName] = QJsonObject{{"value", listEnvelope(bound)}};
    }

    // In selective mode rich unobserved outputs stay in the session: their
    // names are cleared before the run and then inspected through
    // get_summary; small scalar outputs are still fetched in full so the
    // canvas keeps its usual scalar visibility.
    const bool selective = selectiveOutputs_ && !graph_->hasFeedback();
    QStringList outputs;
    QStringList summaryNames;
    QString prelude;
    for (int i = 0; i < node.nOut; ++i) {
        const QString name = QString::fromStdString(outputPrefix) +
                             QString::number(i + 1);
        bool exportTarget = false;
        for (const ExportSpec& spec : node.exports) {
            if (spec.port == i && spec.error.isEmpty()) {
                exportTarget = true;
                break;
            }
        }
        if (!selective || exportTarget ||
            observedOutputs_.contains(outputKey(nodeId, i))) {
            outputs << name;
        } else {
            summaryNames << name;
            prelude += name + QStringLiteral(" = nil\n");
        }
    }
    const QString source = prelude + QString::fromStdString(program);

    const quint64 token = ++serverToken_;
    emit logMessage(QStringLiteral("debug: running %1").arg(title));

    server_->execute(source, inputs, outputs,
                     [this, nodeId, title, token, summaryNames](
                         const QJsonObject& result, const QString& error) {
        if (token != serverToken_ || !sessionActive_) return;
        if (!error.isEmpty() || !result.value("error").toString().isEmpty() ||
            summaryNames.isEmpty()) {
            finishServerScript(nodeId, title, result, error);
            return;
        }
        finishAfterSummaries(nodeId, title, result, summaryNames, token);
    });
}

void GraphRunner::finishAfterSummaries(int nodeId, const QString& title,
                                       const QJsonObject& result,
                                       const QStringList& summaryNames,
                                       quint64 token) {
    auto combined = std::make_shared<QJsonObject>(
        result.value(QStringLiteral("outputs")).toObject());
    // Phase 1: collect lightweight descriptors for every unobserved output.
    auto summaries = std::make_shared<QMap<QString, QJsonObject>>();
    auto pendingSummaries = std::make_shared<int>(summaryNames.size());
    for (const QString& name : summaryNames) {
        server_->getSummary(name, [this, nodeId, title, token, result, combined,
                                   summaries, pendingSummaries, name](
                                      const QJsonObject& summary,
                                      const QString& summaryError) {
            if (token != serverToken_ || !sessionActive_) return;
            if (summaryError.isEmpty() && !summary.isEmpty())
                summaries->insert(name, summary);
            if (--(*pendingSummaries) > 0) return;

            // Phase 2: scalar outputs are cheap enough to materialize eagerly;
            // rich outputs keep only their descriptor and session reference.
            QStringList scalarNames;
            for (auto it = summaries->constBegin(); it != summaries->constEnd(); ++it) {
                const QJsonObject& summary = it.value();
                const QString kind = summary.value(QStringLiteral("kind")).toString();
                if (isCheapServerOutputKind(kind)) {
                    scalarNames.append(it.key());
                } else {
                    QJsonObject descriptor = summary;
                    descriptor[QStringLiteral("_qnestoSummaryOnly")] = true;
                    combined->insert(it.key(), descriptor);
                }
            }
            auto finish = [this, nodeId, title, token, result, combined]() {
                if (token != serverToken_ || !sessionActive_) return;
                QJsonObject patched = result;
                patched[QStringLiteral("outputs")] = *combined;
                finishServerScript(nodeId, title, patched, QString());
            };
            if (scalarNames.isEmpty()) {
                finish();
                return;
            }
            auto pendingScalars = std::make_shared<int>(scalarNames.size());
            for (const QString& scalar : scalarNames) {
                server_->get(scalar, [this, token, combined, pendingScalars,
                                      scalar, finish](const QJsonObject& value,
                                                      const QString& getError) {
                    if (token != serverToken_ || !sessionActive_) return;
                    if (getError.isEmpty() && !value.isEmpty())
                        combined->insert(scalar, value);
                    if (--(*pendingScalars) == 0) finish();
                });
            }
        });
    }
}


void GraphRunner::finishServerScript(int nodeId, const QString& title,
                                     const QJsonObject& result,
                                     const QString& error) {
    Node* node = graph_ ? graph_->find(nodeId) : nullptr;
    if (!node) return;
    if (!error.isEmpty() || !result.value("error").toString().isEmpty()) {
        const QString message = !error.isEmpty()
            ? error : result.value("error").toString();
        node->scriptError = message.toStdString();
        for (int i = 0; i < node->nOut; ++i)
            node->outputs[i] = PortValue{};
        emit logMessage(QStringLiteral("[%1] error: %2").arg(title, message));
        finishNodeRun(nodeId, title);
        return;
    }

    const QJsonObject outputs = result.value("outputs").toObject();
    const QString prefix = QStringLiteral("__n%1_out_").arg(nodeId);
    for (int i = 0; i < node->nOut; ++i) {
        const QString name = prefix + QString::number(i + 1);
        if (outputs.contains(name)) {
            const QJsonObject envelope = outputs.value(name).toObject();
            PortValue value = portFromEnvelope(envelope);
            value.sessionRef = name;
            if (envelope.value(QStringLiteral("_qnestoSummaryOnly")).toBool(false)) {
                value.materialized = false;
                value.summary = envelope.value(QStringLiteral("summary"))
                                    .toString(value.summary);
                value.rich = QJsonObject{};
            }
            node->outputs[i] = value;
        } else {
            node->outputs[i] = PortValue{};
        }
    }

    QString outputTypeError;
    if (!graph_->validateOutputTypes(*node, &outputTypeError)) {
        failType(*node, title, outputTypeError);
        return;
    }

    ScriptEvents events;
    graph_->parseScriptEvents(result.value("output").toString(), &events);
    node->scriptError.clear();
    traceNode(*node, true);
    emit logMessage(QStringLiteral("[%1] ok").arg(title));
    const QString stderrText = result.value("stderr").toString().trimmed();
    if (!stderrText.isEmpty())
        emit logMessage(QStringLiteral("[%1] %2").arg(title, stderrText));
    for (const auto& entry : events.logs)
        emit logMessage(QStringLiteral("[%1] %2 = %3")
                            .arg(title, entry.first, entry.second));
    if (!events.console.trimmed().isEmpty())
        emit logMessage(QStringLiteral("[%1]\n%2").arg(title, events.console.trimmed()));
    if (events.assertFailed) {
        macroAssert_ = true;
        macroStop_ = true;
        macroStopNode_ = nodeId;
        macroStopTitle_ = title;
        macroStopReason_ = QStringLiteral("assert: %1").arg(events.assertMessage);
        node->scriptError = macroStopReason_.toStdString();
        emit logMessage(QStringLiteral("[%1] %2").arg(title, macroStopReason_));
    } else if (events.stopRequested) {
        macroStop_ = true;
        macroStopNode_ = nodeId;
        macroStopTitle_ = title;
        macroStopReason_ = events.stopReason;
    }
    if (events.pauseRequested && stopAtBreakpoints_) {
        pauseAfterNode_ = true;
    } else if (events.pauseRequested) {
        emit logMessage(QStringLiteral("[%1] @PAUSE ignored outside debug").arg(title));
    }

    emit nodeStateChanged(nodeId);
    finishNodeRun(nodeId, title);
}

void GraphRunner::finishScriptRun(int nodeId, const QString& title,
                                  const QString& stdoutText,
                                  const QString& errorMessage, bool ok) {
    if (!sessionActive_) return;
    if (Node* n = graph_ ? graph_->find(nodeId) : nullptr) {
        if (ok) {
            ScriptEvents events;
            graph_->applyScriptOutput(*n, stdoutText, &events);
            QString outputTypeError;
            if (!graph_->validateOutputTypes(*n, &outputTypeError)) {
                failType(*n, title, outputTypeError);
                return;
            }
            n->scriptError.clear();
            traceNode(*n, true);
            emit logMessage(QStringLiteral("[%1] ok").arg(title));
            for (const auto& entry : events.logs)
                emit logMessage(QStringLiteral("[%1] %2 = %3")
                                    .arg(title, entry.first, entry.second));
            if (!events.console.trimmed().isEmpty())
                emit logMessage(QStringLiteral("[%1]\n%2")
                                    .arg(title, events.console.trimmed()));
            if (events.assertFailed) {
                macroAssert_ = true;
                macroStop_ = true;
                macroStopNode_ = nodeId;
                macroStopTitle_ = title;
                macroStopReason_ = QStringLiteral("assert: %1")
                                       .arg(events.assertMessage);
                n->scriptError = macroStopReason_.toStdString();
                emit logMessage(QStringLiteral("[%1] %2").arg(title, macroStopReason_));
            } else if (events.stopRequested) {
                macroStop_ = true;
                macroStopNode_ = nodeId;
                macroStopTitle_ = title;
                macroStopReason_ = events.stopReason;
            }
            if (events.pauseRequested && stopAtBreakpoints_) {
                pauseAfterNode_ = true;
            } else if (events.pauseRequested) {
                emit logMessage(QStringLiteral("[%1] @PAUSE ignored outside debug")
                                    .arg(title));
            }
        } else {
            QString message = errorMessage.trimmed();
            if (message.isEmpty())
                message = QStringLiteral("script failed");
            n->scriptError = message.toStdString();
            emit logMessage(QStringLiteral("[%1] error: %2").arg(title, message));
        }
        emit nodeStateChanged(nodeId);
    }
    finishNodeRun(nodeId, title);
}

void GraphRunner::launchScript(Node& node) {
    const int nodeId = node.id;
    const QString title = node.title.empty()
        ? QStringLiteral("script")
        : QString::fromStdString(node.title);

    const bool debugScript = scriptDebugLauncher_ &&
        (scriptDebugForcedNode_ == nodeId ||
         (stopAtBreakpoints_ && !node.debugBreakpoints.empty()));
    if (debugScript) {
        const quint64 token = ++scriptDebugToken_;
        auto done = [this, nodeId, title, token](const QString& stdoutText,
                                                  const QString& error) {
            if (token != scriptDebugToken_) return;
            scriptDebugHandle_.reset();
            if (!sessionActive_) return;
            finishScriptRun(nodeId, title, stdoutText, error,
                            error.trimmed().isEmpty());
        };
        auto handle = scriptDebugLauncher_(node, title, stopAtBreakpoints_, done);
        if (handle) {
            scriptDebugHandle_ = std::move(handle);
            emit logMessage(QStringLiteral("debug: running %1").arg(title));
            return;
        }
    }

    if (!serverTried_) {
        serverTried_ = true;
        auto* candidate = new HayClient(this);
        if (candidate->start()) server_ = candidate;
        else candidate->deleteLater();
    }
    if (server_ && server_->isReady()) {
        launchScriptWithServer(node, title);
        return;
    }

#if defined(Q_OS_WASM)
    node.scriptError = "Hayashi runtime is not available";
    emit logMessage(QStringLiteral("[%1] %2")
                        .arg(title, QString::fromStdString(node.scriptError)));
    finishNodeRun(nodeId, title);
    return;
#else
    if (hayPath_.isEmpty()) hayPath_ = QStandardPaths::findExecutable("hay");
    if (hayPath_.isEmpty()) {
        node.scriptError = "hay executable not found in PATH";
        emit logMessage(QStringLiteral("[%1] %2")
                            .arg(title, QString::fromStdString(node.scriptError)));
        finishNodeRun(nodeId, title);
        return;
    }

    const std::string program = graph_->scriptProgram(node);
    auto* proc = new QProcess(this);
    auto* tmp = new QTemporaryFile(QDir::tempPath() + "/econograph_XXXXXX.hay", proc);
    if (!tmp->open()) {
        node.scriptError = "cannot create temporary script file";
        emit logMessage(QStringLiteral("[%1] %2")
                            .arg(title, QString::fromStdString(node.scriptError)));
        delete proc;
        finishNodeRun(nodeId, title);
        return;
    }
    tmp->write(program.c_str(), (qint64)program.size());
    tmp->flush();

    proc->setProperty("cancelled", false);
    proc->setProperty("handled", false);
    process_ = proc;
    processNodeId_ = nodeId;
    emit logMessage(QStringLiteral("debug: running %1").arg(title));

    QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                     this, [this, proc, nodeId, title](int code, QProcess::ExitStatus status) {
        if (proc->property("handled").toBool()) return;
        proc->setProperty("handled", true);
        const bool cancelled = proc->property("cancelled").toBool();
        const QByteArray out = proc->readAllStandardOutput();
        const QByteArray err = proc->readAllStandardError();
        if (process_ == proc) {
            process_ = nullptr;
            processNodeId_ = -1;
        }
        proc->deleteLater();
        if (cancelled || !sessionActive_) return;
        const bool ok = status == QProcess::NormalExit && code == 0;
        QString message = QString::fromUtf8(err).trimmed();
        if (!ok && message.isEmpty())
            message = QStringLiteral("hay exited with code %1").arg(code);
        finishScriptRun(nodeId, title, QString::fromUtf8(out), message, ok);
    });

    QObject::connect(proc, &QProcess::errorOccurred, this,
                     [this, proc, nodeId, title](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        if (proc->property("handled").toBool()) return;
        proc->setProperty("handled", true);
        if (process_ == proc) {
            process_ = nullptr;
            processNodeId_ = -1;
        }
        if (Node* n = graph_ ? graph_->find(nodeId) : nullptr) {
            n->scriptError = "failed to start hay";
            emit logMessage(QStringLiteral("[%1] %2")
                                .arg(title, QString::fromStdString(n->scriptError)));
        }
        proc->deleteLater();
        if (sessionActive_ && !proc->property("cancelled").toBool())
            finishNodeRun(nodeId, title);
    });

    proc->start(hayPath_, QStringList{tmp->fileName()});
#endif
}


} // namespace econograph
