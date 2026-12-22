// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "daemon_server.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QLocalServer>
#include <QLocalSocket>

#include "daemon_project.h"
#include "daemon_render.h"

namespace econograph {

namespace {
bool cheapPublishedKind(PortKind kind) {
    return kind == PortKind::Number || kind == PortKind::Bool ||
           kind == PortKind::Text;
}

QString portKindName(PortKind kind) {
    switch (kind) {
    case PortKind::Number: return QStringLiteral("number");
    case PortKind::Bool: return QStringLiteral("bool");
    case PortKind::Text: return QStringLiteral("text");
    case PortKind::List: return QStringLiteral("list");
    case PortKind::Matrix: return QStringLiteral("list");
    case PortKind::Series: return QStringLiteral("series");
    case PortKind::DataFrame: return QStringLiteral("dataframe");
    case PortKind::Model: return QStringLiteral("model");
    case PortKind::Json: return QStringLiteral("dict");
    }
    return QStringLiteral("dict");
}
} // namespace

DaemonServer::DaemonServer(DaemonProject* project, QObject* parent)
    : QObject(parent), project_(project) {
    if (project_) attachRunner();
}

bool DaemonServer::listen(const QString& name, QString* error) {
    if (name.isEmpty()) {
        if (error) *error = QStringLiteral("empty socket name");
        return false;
    }
    QLocalServer::removeServer(name);
    server_ = new QLocalServer(this);
    connect(server_, &QLocalServer::newConnection, this, &DaemonServer::acceptClient);
    if (!server_->listen(name)) {
        if (error) *error = server_->errorString();
        return false;
    }
    return true;
}

QString DaemonServer::socketName() const {
    return server_ ? server_->fullServerName() : QString();
}

void DaemonServer::acceptClient() {
    while (server_ && server_->hasPendingConnections()) {
        QLocalSocket* socket = server_->nextPendingConnection();
        if (!socket) continue;
        if (client_) {
            socket->disconnectFromServer();
            socket->deleteLater();
            continue;
        }
        client_ = socket;
        buffer_.clear();
        connect(client_, &QLocalSocket::readyRead, this, &DaemonServer::readClient);
        connect(client_, &QLocalSocket::disconnected, this, &DaemonServer::clientGone);
        QJsonObject ready{{QStringLiteral("event"), QStringLiteral("ready")},
                          {QStringLiteral("version"), double(version_)},
                          {QStringLiteral("project"),
                           project_ ? project_->path() : QString()},
                          {QStringLiteral("nodes"),
                           project_ && project_->graph()
                               ? int(project_->graph()->nodes.size()) : 0}};
        send(ready);
        sendState();
    }
}

void DaemonServer::readClient() {
    if (!client_) return;
    buffer_ += client_->readAll();
    int newline = -1;
    while ((newline = buffer_.indexOf('\n')) >= 0) {
        const QByteArray line = buffer_.left(newline).trimmed();
        buffer_.remove(0, newline + 1);
        if (line.isEmpty()) continue;
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            sendEvent(QStringLiteral("error"),
                      QJsonObject{{QStringLiteral("message"),
                                   QStringLiteral("invalid JSON request")}});
            continue;
        }
        handle(document.object());
    }
}

void DaemonServer::clientGone() {
    if (client_) {
        client_->deleteLater();
        client_ = nullptr;
    }
    buffer_.clear();
    // The project lives exactly as long as its client. This mirrors the GUI
    // decision that closing the project ends the session.
    QCoreApplication::quit();
}

void DaemonServer::attachRunner() {
    GraphRunner* runner = project_ ? project_->runner() : nullptr;
    if (!runner || runner == attached_) return;
    attached_ = runner;
    applyWatchFilter();
    connect(runner, &GraphRunner::logMessage, this, [this](const QString& text) {
        sendEvent(QStringLiteral("log"),
                  QJsonObject{{QStringLiteral("text"), text}});
    });
    connect(runner, &GraphRunner::runStateChanged, this, [this](bool running) {
        sendState();
        GraphRunner* current = project_ ? project_->runner() : nullptr;
        // A paused step keeps the session; publish its intermediate outputs.
        // Terminal transitions publish from their own handler so the client
        // sees the outputs before the finished/stopped event.
        if (!running && current && current->hasSession()) publish();
    });
    connect(runner, &GraphRunner::stepped, this, [this]() { sendState(); });
    connect(runner, &GraphRunner::stepExecuted, this,
            [this](int nodeId, int iteration, int step, const QString& title) {
                sendEvent(QStringLiteral("stepped"),
                          QJsonObject{{QStringLiteral("node"), nodeId},
                                      {QStringLiteral("iteration"), iteration},
                                      {QStringLiteral("step"), step},
                                      {QStringLiteral("title"), title}});
            });
    connect(runner, &GraphRunner::debugPaused, this,
            [this](int nodeId, int iteration, int step, const QString& title) {
                sendEvent(QStringLiteral("paused"),
                          QJsonObject{{QStringLiteral("node"), nodeId},
                                      {QStringLiteral("iteration"), iteration},
                                      {QStringLiteral("step"), step},
                                      {QStringLiteral("title"), title},
                                      {QStringLiteral("after"), false}});
            });
    connect(runner, &GraphRunner::debugPausedAfter, this,
            [this](int nodeId, int iteration, int step, const QString& title) {
                sendEvent(QStringLiteral("paused"),
                          QJsonObject{{QStringLiteral("node"), nodeId},
                                      {QStringLiteral("iteration"), iteration},
                                      {QStringLiteral("step"), step},
                                      {QStringLiteral("title"), title},
                                      {QStringLiteral("after"), true}});
            });
    connect(runner, &GraphRunner::dirtyStateChanged, this, [this](bool dirty) {
        sendEvent(QStringLiteral("dirty"),
                  QJsonObject{{QStringLiteral("hasDirty"), dirty}});
    });
    connect(runner, &GraphRunner::debugFinished, this, [this]() {
        publish();
        sendEvent(QStringLiteral("finished"));
    });
    connect(runner, &GraphRunner::debugStopped, this, [this]() {
        publish();
        sendEvent(QStringLiteral("stopped"));
    });
    connect(runner, &GraphRunner::debugStoppedByMacro, this,
            [this](int nodeId, int iteration, int step, const QString& title,
                   const QString& reason, bool assertFailure) {
                publish();
                sendEvent(QStringLiteral("macroStop"),
                          QJsonObject{{QStringLiteral("node"), nodeId},
                                      {QStringLiteral("iteration"), iteration},
                                      {QStringLiteral("step"), step},
                                      {QStringLiteral("title"), title},
                                      {QStringLiteral("reason"), reason},
                                      {QStringLiteral("assert"), assertFailure}});
            });
}

void DaemonServer::applyWatchFilter() {
    GraphRunner* runner = project_ ? project_->runner() : nullptr;
    if (runner) runner->setObservedOutputs(watchedOutputs_, !watchAll_);
}

bool DaemonServer::isObservedOutput(int nodeId, int port) const {
    return watchAll_ || watchedOutputs_.contains(outputKey(nodeId, port));
}

void DaemonServer::send(const QJsonObject& message) {
    if (!client_ || client_->state() != QLocalSocket::ConnectedState) return;
    client_->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    client_->flush();
}

void DaemonServer::sendEvent(const QString& event, const QJsonObject& fields) {
    QJsonObject message = fields;
    message[QStringLiteral("event")] = event;
    send(message);
}

void DaemonServer::reply(const QJsonObject& request, const QJsonObject& fields) {
    QJsonObject message = fields;
    message[QStringLiteral("id")] = request.value(QStringLiteral("id"));
    message[QStringLiteral("ok")] = true;
    send(message);
}

void DaemonServer::fail(const QJsonObject& request, const QString& error) {
    QJsonObject message{{QStringLiteral("id"), request.value(QStringLiteral("id"))},
                        {QStringLiteral("ok"), false},
                        {QStringLiteral("error"), error}};
    send(message);
}

void DaemonServer::sendState() {
    GraphRunner* runner = project_ ? project_->runner() : nullptr;
    QJsonObject state{{QStringLiteral("running"), runner && runner->isRunning()},
                      {QStringLiteral("session"), runner && runner->hasSession()},
                      {QStringLiteral("paused"),
                       runner && runner->hasSession() && !runner->isRunning()},
                      {QStringLiteral("steps"), runner ? runner->executedSteps() : 0},
                      {QStringLiteral("iteration"),
                       runner ? runner->currentIteration() : 0},
                      {QStringLiteral("version"), double(version_)}};
    sendEvent(QStringLiteral("runState"), state);
}

void DaemonServer::publish() {
    ++version_;
    QJsonArray errors;
    if (project_ && project_->graph()) {
        for (const Node& node : project_->graph()->nodes) {
            if (node.scriptError.empty()) continue;
            errors.append(QJsonObject{
                {QStringLiteral("node"), node.id},
                {QStringLiteral("title"),
                 node.title.empty() ? QStringLiteral("node")
                                    : QString::fromStdString(node.title)},
                {QStringLiteral("message"),
                 QString::fromStdString(node.scriptError)}});
        }
    }
    QJsonArray outputs;
    if (project_ && project_->graph()) {
        for (const Node& node : project_->graph()->nodes) {
            for (int port = 0; port < int(node.outputs.size()); ++port) {
                const PortValue& value = node.outputs[port];
                if (!value.hasValue) continue;
                const bool includeValue =
                    value.materialized &&
                    (isObservedOutput(node.id, port) ||
                     cheapPublishedKind(value.kind));
                QJsonObject entry{
                    {QStringLiteral("node"), node.id},
                    {QStringLiteral("port"), port + 1},
                    {QStringLiteral("hasValue"), true},
                    {QStringLiteral("kind"), portKindName(value.kind)},
                    {QStringLiteral("summary"), value.summary},
                    {QStringLiteral("materialized"), includeValue}};
                if (!value.sessionRef.isEmpty())
                    entry[QStringLiteral("sessionRef")] = value.sessionRef;
                if (port < int(node.outLabels.size()) &&
                    !node.outLabels[port].empty())
                    entry[QStringLiteral("label")] =
                        QString::fromStdString(node.outLabels[port]);
                if (includeValue)
                    entry[QStringLiteral("value")] = portValueEnvelope(value);
                outputs.append(entry);
            }
        }
    }
    QJsonObject fields{{QStringLiteral("version"), double(version_)},
                       {QStringLiteral("outputs"), outputs}};
    if (!errors.isEmpty()) fields[QStringLiteral("errors")] = errors;
    sendEvent(QStringLiteral("published"), fields);
}

void DaemonServer::replyOutput(const QJsonObject& request, int nodeId,
                               int port) {
    Node* node = project_ && project_->graph()
        ? project_->graph()->find(nodeId) : nullptr;
    if (!node || port < 1 || port > int(node->outputs.size())) {
        fail(request, QStringLiteral("unknown output"));
        return;
    }
    const PortValue& value = node->outputs[port - 1];
    QJsonObject fields{{QStringLiteral("node"), nodeId},
                       {QStringLiteral("port"), port},
                       {QStringLiteral("hasValue"), value.hasValue},
                       {QStringLiteral("materialized"), value.materialized}};
    if (port <= int(node->outLabels.size()) &&
        !node->outLabels[port - 1].empty())
        fields[QStringLiteral("label")] =
            QString::fromStdString(node->outLabels[port - 1]);
    if (value.hasValue) {
        const QJsonObject envelope = portValueEnvelope(value);
        fields[QStringLiteral("value")] = envelope;
        fields[QStringLiteral("kind")] =
            envelope.value(QStringLiteral("kind")).toString();
    }
    reply(request, fields);
}

void DaemonServer::handle(const QJsonObject& request) {
    const QString op = request.value(QStringLiteral("op")).toString();
    GraphRunner* runner = project_ ? project_->runner() : nullptr;

    if (op == QLatin1String("ping")) {
        reply(request);
        return;
    }
    if (op == QLatin1String("state")) {
        reply(request,
              QJsonObject{{QStringLiteral("version"), double(version_)},
                          {QStringLiteral("running"), runner && runner->isRunning()},
                          {QStringLiteral("session"), runner && runner->hasSession()},
                          {QStringLiteral("nodes"),
                           project_ && project_->graph()
                               ? int(project_->graph()->nodes.size()) : 0}});
        return;
    }
    if (op == QLatin1String("open")) {
        const QString path = request.value(QStringLiteral("path")).toString();
        QString error;
        if (!project_ || !project_->load(path, &error)) {
            fail(request, error.isEmpty() ? QStringLiteral("cannot open project")
                                          : error);
            return;
        }
        // The project replaced its runner; the new allocation can reuse the
        // old address, so force a fresh signal hookup.
        attached_ = nullptr;
        attachRunner();
        ++version_;
        reply(request, QJsonObject{{QStringLiteral("version"), double(version_)}});
        sendEvent(QStringLiteral("ready"),
                  QJsonObject{{QStringLiteral("version"), double(version_)},
                              {QStringLiteral("project"), path},
                              {QStringLiteral("nodes"),
                               int(project_->graph()->nodes.size())}});
        return;
    }
    if (op == QLatin1String("setGraph")) {
        QString error;
        if (!project_ ||
            !project_->setGraph(request.value(QStringLiteral("graph")).toObject(),
                                request.value(QStringLiteral("projectPath")).toString(),
                                &error)) {
            fail(request, error.isEmpty() ? QStringLiteral("invalid graph") : error);
            return;
        }
        const QJsonArray marks = request.value(QStringLiteral("breakpoints")).toArray();
        QSet<int> breakpoints;
        for (const QJsonValue& mark : marks) breakpoints.insert(mark.toInt());
        if (project_->graph()) {
            for (Node& node : project_->graph()->nodes)
                node.breakpoint = breakpoints.contains(node.id);
        }
        attached_ = nullptr;
        attachRunner();
        runner = project_->runner();
        ++version_;
        reply(request, QJsonObject{{QStringLiteral("version"), double(version_)}});
        sendEvent(QStringLiteral("reset"),
                  QJsonObject{{QStringLiteral("version"), double(version_)}});
        return;
    }
    if (op == QLatin1String("run")) {
        if (!runner) { fail(request, QStringLiteral("no graph loaded")); return; }
        reply(request);
        runner->startRun();
        return;
    }
    if (op == QLatin1String("debug")) {
        if (!runner) { fail(request, QStringLiteral("no graph loaded")); return; }
        reply(request);
        runner->startDebug();
        return;
    }
    if (op == QLatin1String("step")) {
        if (!runner) { fail(request, QStringLiteral("no graph loaded")); return; }
        reply(request);
        runner->stepOnce();
        return;
    }
    if (op == QLatin1String("stop")) {
        if (!runner) { fail(request, QStringLiteral("no graph loaded")); return; }
        reply(request);
        runner->stopRun();
        sendState();
        return;
    }
    if (op == QLatin1String("reset")) {
        if (!runner) { fail(request, QStringLiteral("no graph loaded")); return; }
        runner->resetRun();
        publish();
        reply(request, QJsonObject{{QStringLiteral("version"), double(version_)}});
        sendEvent(QStringLiteral("reset"),
                  QJsonObject{{QStringLiteral("version"), double(version_)}});
        sendState();
        return;
    }
    if (op == QLatin1String("watch")) {
        watchAll_ = request.value(QStringLiteral("all")).toBool(false);
        watchedOutputs_.clear();
        for (const QJsonValue& value :
             request.value(QStringLiteral("outputs")).toArray()) {
            const QJsonObject entry = value.toObject();
            const int nodeId = entry.value(QStringLiteral("node")).toInt(-1);
            const int port = entry.value(QStringLiteral("port")).toInt(0);
            if (nodeId >= 0 && port >= 1)
                watchedOutputs_.insert(outputKey(nodeId, port - 1));
        }
        applyWatchFilter();
        reply(request);
        return;
    }
    if (op == QLatin1String("output")) {
        if (!project_ || !project_->graph()) {
            fail(request, QStringLiteral("no graph loaded"));
            return;
        }
        const int nodeId = request.value(QStringLiteral("node")).toInt(-1);
        const int port = request.value(QStringLiteral("port")).toInt(0);
        Node* node = project_->graph()->find(nodeId);
        if (!node || port < 1 || port > int(node->outputs.size())) {
            fail(request, QStringLiteral("unknown output"));
            return;
        }
        const PortValue& value = node->outputs[port - 1];
        if (value.hasValue && !value.materialized && runner) {
            const QJsonObject requestCopy = request;
            runner->materializeOutput(
                nodeId, port - 1,
                [this, requestCopy, nodeId, port](bool ok,
                                                  const QString& error) {
                    if (!ok) {
                        fail(requestCopy, error.isEmpty()
                                              ? QStringLiteral("cannot materialize output")
                                              : error);
                        return;
                    }
                    replyOutput(requestCopy, nodeId, port);
                });
            return;
        }
        replyOutput(request, nodeId, port);
        return;
    }
    if (op == QLatin1String("render")) {
        if (!project_) {
            fail(request, QStringLiteral("no project loaded"));
            return;
        }
        GraphRenderOptions options;
        options.node =
            request.value(QStringLiteral("node")).toVariant().toString();
        options.port = request.value(QStringLiteral("port")).toInt(1);
        options.outputPath =
            request.value(QStringLiteral("path")).toString();
        options.backend =
            request.value(QStringLiteral("backend")).toString();
        if (request.contains(QStringLiteral("width")))
            options.width = request.value(QStringLiteral("width")).toInt();
        if (request.contains(QStringLiteral("height")))
            options.height = request.value(QStringLiteral("height")).toInt();
        options.dark = request.value(QStringLiteral("dark")).toBool(false);
        QString error;
        QSize renderedSize;
        if (!renderGraph(*project_, options, &error, &renderedSize)) {
            fail(request, error.isEmpty() ? QStringLiteral("render failed")
                                          : error);
            return;
        }
        reply(request,
              QJsonObject{
                  {QStringLiteral("path"), options.outputPath},
                  {QStringLiteral("bytes"),
                   double(QFileInfo(options.outputPath).size())},
                  {QStringLiteral("format"),
                   QFileInfo(options.outputPath).suffix().toLower()},
                  {QStringLiteral("width"), renderedSize.width()},
                  {QStringLiteral("height"), renderedSize.height()}});
        return;
    }
    if (op == QLatin1String("shutdown")) {
        reply(request);
        if (client_) client_->disconnectFromServer();
        QCoreApplication::quit();
        return;
    }
    fail(request, QStringLiteral("unknown op '%1'").arg(op));
}

} // namespace econograph
