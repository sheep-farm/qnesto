// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>

class QLocalServer;
class QLocalSocket;

namespace econograph {

class DaemonProject;
class GraphRunner;

// Serves one GUI client over a local socket using line-delimited JSON.
//
// Requests: open, setGraph, run, step, stop, reset, output, render, state,
// ping, shutdown. Events: ready, log, runState, stepped, published, reset.
class DaemonServer : public QObject {
    Q_OBJECT
public:
    explicit DaemonServer(DaemonProject* project, QObject* parent = nullptr);

    bool listen(const QString& name, QString* error = nullptr);
    QString socketName() const;
    quint64 version() const { return version_; }

private:
    void acceptClient();
    void readClient();
    void clientGone();
    void attachRunner();
    void handle(const QJsonObject& request);
    void send(const QJsonObject& message);
    void sendEvent(const QString& event, const QJsonObject& fields = {});
    void reply(const QJsonObject& request, const QJsonObject& fields = {});
    void fail(const QJsonObject& request, const QString& error);
    void sendState();
    void publish();

    DaemonProject* project_ = nullptr;
    QLocalServer* server_ = nullptr;
    QLocalSocket* client_ = nullptr;
    QByteArray buffer_;
    GraphRunner* attached_ = nullptr;
    quint64 version_ = 0;
};

} // namespace econograph
