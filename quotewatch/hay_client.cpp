// SPDX-License-Identifier: LGPL-3.0-or-later
#include "hay_client.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

HayClient::HayClient(QObject* parent)
    : QObject(parent)
{
}

HayClient::~HayClient()
{
    stop();
}

QString HayClient::resolveProgram() const
{
    QString program = qEnvironmentVariable("HAY_SERVER");
    if (program.isEmpty())
        program = QStandardPaths::findExecutable(QStringLiteral("hay-server"));
    if (program.isEmpty()) {
        const QString bundled =
            QCoreApplication::applicationDirPath() + QStringLiteral("/hay-server");
        if (QFileInfo::exists(bundled)) program = bundled;
    }
    return program;
}

bool HayClient::isAvailable()
{
    QString program = qEnvironmentVariable("HAY_SERVER");
    if (!program.isEmpty()) return QFileInfo::exists(program);
    if (!QStandardPaths::findExecutable(QStringLiteral("hay-server")).isEmpty())
        return true;
    const QString bundled =
        QCoreApplication::applicationDirPath() + QStringLiteral("/hay-server");
    return QFileInfo::exists(bundled);
}

bool HayClient::start()
{
    if (process_) return isReady();
    startError_.clear();
    const QString program = resolveProgram();
    if (program.isEmpty()) {
        startError_ = QStringLiteral(
            "hay-server not found. Install Hayashi or set HAY_SERVER.");
        return false;
    }
    process_ = new QProcess(this);
    process_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process_, &QProcess::readyReadStandardOutput, this,
            [this]() { readLines(); });
    connect(process_, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        startError_ = QStringLiteral("hay-server exited");
        failPending(startError_);
        session_.clear();
        if (process_) process_->deleteLater();
        process_ = nullptr;
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        startError_ = QStringLiteral("hay-server process error");
        failPending(startError_);
    });
    process_->start(program, {});
    if (!process_->waitForStarted(3000)) {
        startError_ = QStringLiteral("could not start hay-server (%1)").arg(program);
        process_->deleteLater();
        process_ = nullptr;
        return false;
    }
    if (!createSession()) {
        if (startError_.isEmpty())
            startError_ = QStringLiteral("hay-server did not create a session");
        stop();
        return false;
    }
    return true;
}

bool HayClient::createSession()
{
    const quint64 id = nextId_++;
    QEventLoop loop;
    bool succeeded = false;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    Pending pending;
    pending.callback = [this, &loop, &succeeded](const QJsonObject& result,
                                                 const QString& error) {
        if (error.isEmpty()) {
            session_ = result.value(QStringLiteral("session")).toString();
            succeeded = !session_.isEmpty();
        }
        loop.quit();
    };
    pending_.emplace(id, std::move(pending));
    sendRequest(QJsonObject{{QStringLiteral("id"), qint64(id)},
                            {QStringLiteral("cmd"), QStringLiteral("create")}});
    guard.start(5000);
    loop.exec();
    pending_.erase(id);
    return succeeded;
}

void HayClient::execute(const QString& source, const QJsonObject& inputs,
                        const QStringList& outputs, Callback callback,
                        int timeoutMs)
{
    if (!isReady()) {
        if (callback) callback({}, startError_.isEmpty()
                                       ? QStringLiteral("hay-server is not ready")
                                       : startError_);
        return;
    }
    const quint64 id = nextId_++;
    QJsonArray outputArray;
    for (const QString& name : outputs) outputArray.append(name);
    Pending pending;
    pending.callback = std::move(callback);
    if (timeoutMs > 0) {
        auto* timer = new QTimer(this);
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, this, [this, id]() {
            auto it = pending_.find(id);
            if (it == pending_.end()) return;
            Callback cb = std::move(it->second.callback);
            if (it->second.timer) {
                it->second.timer->stop();
                it->second.timer->deleteLater();
            }
            pending_.erase(it);
            stop();
            if (cb)
                cb({}, QStringLiteral("Hayashi execution timed out; session reset"));
        });
        pending.timer = timer;
        timer->start(timeoutMs);
    }
    pending_.emplace(id, std::move(pending));
    QJsonObject request{{QStringLiteral("id"), qint64(id)},
                        {QStringLiteral("cmd"), QStringLiteral("execute")},
                        {QStringLiteral("session"), session_},
                        {QStringLiteral("source"), source},
                        {QStringLiteral("inputs"), inputs},
                        {QStringLiteral("outputs"), outputArray}};
    sendRequest(request);
}

void HayClient::resetSession()
{
    if (!isReady()) return;
    sendRequest(QJsonObject{{QStringLiteral("id"), qint64(nextId_++)},
                            {QStringLiteral("cmd"), QStringLiteral("reset")},
                            {QStringLiteral("session"), session_}});
}

void HayClient::stop()
{
    failPending(QStringLiteral("hay-server stopped"));
    if (!process_) {
        session_.clear();
        buffer_.clear();
        return;
    }
    disconnect(process_, nullptr, this, nullptr);
    if (process_->state() != QProcess::NotRunning) {
        process_->kill();
        process_->waitForFinished(500);
    }
    process_->deleteLater();
    process_ = nullptr;
    buffer_.clear();
    session_.clear();
}

void HayClient::sendRequest(const QJsonObject& request)
{
    if (!process_) return;
    const QByteArray line =
        QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    process_->write(line);
    process_->waitForBytesWritten(100);
}

void HayClient::readLines()
{
    if (!process_) return;
    buffer_ += process_->readAllStandardOutput();
    int newline = buffer_.indexOf('\n');
    while (newline >= 0) {
        const QByteArray line = buffer_.left(newline);
        buffer_.remove(0, newline + 1);
        const QJsonObject response = QJsonDocument::fromJson(line).object();
        const quint64 id =
            static_cast<quint64>(response.value(QStringLiteral("id")).toDouble());
        const bool ok = response.value(QStringLiteral("ok")).toBool();
        const QJsonObject result = response.value(QStringLiteral("result")).toObject();
        const QString error =
            ok ? QString() : response.value(QStringLiteral("error")).toString();
        finishPending(id, ok ? result : QJsonObject{}, error);
        newline = buffer_.indexOf('\n');
    }
}

void HayClient::finishPending(quint64 id, const QJsonObject& result,
                              const QString& error)
{
    auto it = pending_.find(id);
    if (it == pending_.end()) return;
    Callback callback = std::move(it->second.callback);
    if (it->second.timer) {
        it->second.timer->stop();
        it->second.timer->deleteLater();
    }
    pending_.erase(it);
    if (callback) callback(result, error);
}

void HayClient::failPending(const QString& error)
{
    auto pending = std::move(pending_);
    pending_.clear();
    for (auto& [id, item] : pending) {
        if (item.timer) {
            item.timer->stop();
            item.timer->deleteLater();
        }
        if (item.callback) item.callback({}, error);
    }
}
