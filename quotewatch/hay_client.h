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
class QTimer;

// Persistent Hayashi data-plane client (`hay-server`, JSON lines over stdin).
class HayClient : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const QJsonObject& result, const QString& error)>;

    explicit HayClient(QObject* parent = nullptr);
    ~HayClient() override;

    static bool isAvailable();
    bool start();
    bool isReady() const { return process_ && !session_.isEmpty(); }
    QString startError() const { return startError_; }

    void execute(const QString& source, const QJsonObject& inputs,
                 const QStringList& outputs, Callback callback,
                 int timeoutMs = 60000);
    void resetSession();
    void stop();

private:
    struct Pending {
        Callback callback;
        QTimer* timer = nullptr;
    };

    QString resolveProgram() const;
    bool createSession();
    void sendRequest(const QJsonObject& request);
    void readLines();
    void failPending(const QString& error);
    void finishPending(quint64 id, const QJsonObject& result, const QString& error);

    QProcess* process_ = nullptr;
    QByteArray buffer_;
    quint64 nextId_ = 1;
    QString session_;
    QString startError_;
    std::map<quint64, Pending> pending_;
};
