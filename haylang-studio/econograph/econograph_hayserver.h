// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>

class QProcess;

namespace econograph {

// Client for the persistent Hayashi data-plane server (`hay-server`).
// One instance/session per graph canvas. Falls back to the legacy one-shot
// `hay` process when the server is not installed.
class HayServerClient : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const QJsonObject& result, const QString& error)>;

    explicit HayServerClient(QObject* parent = nullptr);
    ~HayServerClient() override;

    bool start();
    bool isReady() const { return process_ && !session_.isEmpty(); }
    QString sessionId() const { return session_; }

    void execute(const QString& source, const QJsonObject& inputs,
                 const QStringList& outputs, Callback callback);
    // Fetch a value (full envelope) or a lightweight {kind, summary}
    // descriptor from the persistent session after a node has run.
    void get(const QString& name, Callback callback);
    void getSummary(const QString& name, Callback callback);
    void resetSession();
    void stop();

private:
    void sendRequest(const QJsonObject& request);
    void readLines();
    void failPending(const QString& error);
    bool createSession();

    QProcess* process_ = nullptr;
    QByteArray buffer_;
    quint64 nextId_ = 1;
    QString session_;
    std::map<quint64, Callback> pending_;
};

} // namespace econograph
