// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "econograph_daemonclient.h"

#if !defined(Q_OS_WASM)

#include <QJsonDocument>
#include <QLocalSocket>

namespace econograph {

DaemonClient::DaemonClient(QObject* parent) : QObject(parent) {
    socket_ = new QLocalSocket(this);
    connect(socket_, &QLocalSocket::readyRead, this, &DaemonClient::read);
    connect(socket_, &QLocalSocket::disconnected, this, [this]() {
        const auto pending = pending_;
        pending_.clear();
        for (const auto& callback : pending)
            if (callback)
                callback(false, QJsonObject{},
                         QStringLiteral("daemon disconnected"));
        emit connectionLost();
    });
}

bool DaemonClient::connectTo(const QString& name, QString* error) {
    if (!socket_) return false;
    if (socket_->state() == QLocalSocket::ConnectedState) return true;
    socket_->connectToServer(name);
    if (!socket_->waitForConnected(3000)) {
        if (error) *error = socket_->errorString();
        return false;
    }
    return true;
}

bool DaemonClient::isConnected() const {
    return socket_ && socket_->state() == QLocalSocket::ConnectedState;
}

void DaemonClient::send(QJsonObject request, Reply reply) {
    if (!isConnected()) {
        if (reply)
            reply(false, QJsonObject{},
                  QStringLiteral("daemon is not connected"));
        return;
    }
    const quint64 id = nextId_++;
    request[QStringLiteral("id")] = double(id);
    pending_.insert(id, std::move(reply));
    socket_->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    socket_->flush();
}

void DaemonClient::setGraph(const QJsonObject& graph,
                            const QList<int>& breakpoints,
                            const QString& projectPath, Reply reply) {
    QJsonArray marks;
    for (int id : breakpoints) marks.append(id);
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("setGraph")},
                     {QStringLiteral("graph"), graph},
                     {QStringLiteral("breakpoints"), marks},
                     {QStringLiteral("projectPath"), projectPath}},
         std::move(reply));
}

void DaemonClient::run(Reply reply) {
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("run")}},
         std::move(reply));
}

void DaemonClient::debug(Reply reply) {
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("debug")}},
         std::move(reply));
}

void DaemonClient::step(Reply reply) {
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("step")}},
         std::move(reply));
}

void DaemonClient::stop(Reply reply) {
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("stop")}},
         std::move(reply));
}

void DaemonClient::reset(Reply reply) {
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("reset")}},
         std::move(reply));
}

void DaemonClient::watch(const QList<QPair<int, int>>& outputs, bool all,
                         Reply reply) {
    QJsonArray array;
    for (const auto& entry : outputs) {
        array.append(QJsonObject{{QStringLiteral("node"), entry.first},
                                 {QStringLiteral("port"), entry.second + 1}});
    }
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("watch")},
                     {QStringLiteral("all"), all},
                     {QStringLiteral("outputs"), array}},
         std::move(reply));
}

void DaemonClient::requestOutput(int node, int port, Reply reply) {
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("output")},
                     {QStringLiteral("node"), node},
                     {QStringLiteral("port"), port}},
         std::move(reply));
}

void DaemonClient::shutdown() {
    send(QJsonObject{{QStringLiteral("op"), QStringLiteral("shutdown")}}, {});
    if (socket_) socket_->disconnectFromServer();
}

void DaemonClient::read() {
    if (!socket_) return;
    buffer_ += socket_->readAll();
    int newline = -1;
    while ((newline = buffer_.indexOf('\n')) >= 0) {
        const QByteArray line = buffer_.left(newline).trimmed();
        buffer_.remove(0, newline + 1);
        if (line.isEmpty()) continue;
        const QJsonDocument document = QJsonDocument::fromJson(line);
        if (!document.isObject()) continue;
        const QJsonObject message = document.object();

        if (message.contains(QStringLiteral("id"))) {
            const quint64 id = quint64(message.value(QStringLiteral("id"))
                                           .toDouble());
            const Reply callback = pending_.take(id);
            if (callback) {
                const bool ok = message.value(QStringLiteral("ok")).toBool(false);
                callback(ok, message,
                         message.value(QStringLiteral("error")).toString());
            }
            continue;
        }

        const QString event = message.value(QStringLiteral("event")).toString();
        if (event == QLatin1String("log")) {
            emit log(message.value(QStringLiteral("text")).toString());
        } else if (event == QLatin1String("runState")) {
            emit runState(message.value(QStringLiteral("running")).toBool(),
                          message.value(QStringLiteral("session")).toBool());
        } else if (event == QLatin1String("published")) {
            emit published(quint64(message.value(QStringLiteral("version"))
                                       .toDouble()),
                           message.value(QStringLiteral("outputs")).toArray(),
                           message.value(QStringLiteral("errors")).toArray());
        } else if (event == QLatin1String("stepped")) {
            emit stepped(message.value(QStringLiteral("node")).toInt(),
                         message.value(QStringLiteral("iteration")).toInt(),
                         message.value(QStringLiteral("step")).toInt(),
                         message.value(QStringLiteral("title")).toString());
        } else if (event == QLatin1String("paused")) {
            emit paused(message.value(QStringLiteral("node")).toInt(),
                        message.value(QStringLiteral("iteration")).toInt(),
                        message.value(QStringLiteral("step")).toInt(),
                        message.value(QStringLiteral("title")).toString(),
                        message.value(QStringLiteral("after")).toBool());
        } else if (event == QLatin1String("finished")) {
            emit finished();
        } else if (event == QLatin1String("stopped")) {
            emit stopped();
        } else if (event == QLatin1String("macroStop")) {
            emit macroStop(message.value(QStringLiteral("node")).toInt(),
                           message.value(QStringLiteral("iteration")).toInt(),
                           message.value(QStringLiteral("step")).toInt(),
                           message.value(QStringLiteral("title")).toString(),
                           message.value(QStringLiteral("reason")).toString(),
                           message.value(QStringLiteral("assert")).toBool());
        }
    }
}

} // namespace econograph

#endif
