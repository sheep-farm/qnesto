// Copyright (C) 2026 Flavio de Vasconcellos Correa
// SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#if !defined(Q_OS_WASM)

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>

#include <functional>

class QLocalSocket;

namespace econograph {

// Client for qnesto-daemon serve. Requests are line-delimited JSON; events
// are re-emitted as Qt signals so GraphCanvas can mirror the daemon's state.
class DaemonClient : public QObject {
    Q_OBJECT
public:
    using Reply = std::function<void(bool ok, const QJsonObject& response,
                                    const QString& error)>;

    explicit DaemonClient(QObject* parent = nullptr);

    bool connectTo(const QString& name, QString* error = nullptr);
    bool isConnected() const;

    void setGraph(const QJsonObject& graph, const QList<int>& breakpoints,
                  const QString& projectPath, Reply reply = {});
    void run(Reply reply = {});
    void debug(Reply reply = {});
    void step(Reply reply = {});
    void stop(Reply reply = {});
    void reset(Reply reply = {});
    // Selects which output ports are materialized by the daemon. `outputs`
    // holds (nodeId, zero-based port) pairs; with `all` false, unobserved rich
    // outputs are published as lightweight descriptors only.
    void watch(const QList<QPair<int, int>>& outputs, bool all, Reply reply = {});
    void requestOutput(int node, int port, Reply reply = {});
    void shutdown();

signals:
    void log(const QString& text);
    void runState(bool running, bool session);
    void published(quint64 version, const QJsonArray& outputs,
                   const QJsonArray& errors);
    void stepped(int node, int iteration, int step, const QString& title);
    void paused(int node, int iteration, int step, const QString& title,
                bool after);
    void finished();
    void stopped();
    void macroStop(int node, int iteration, int step, const QString& title,
                   const QString& reason, bool assertFailure);
    void connectionLost();

private:
    void read();
    void send(QJsonObject request, Reply reply);

    QLocalSocket* socket_ = nullptr;
    QByteArray buffer_;
    quint64 nextId_ = 1;
    QHash<quint64, Reply> pending_;
};

} // namespace econograph

#endif
