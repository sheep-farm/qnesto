// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_hayserver.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

namespace econograph {

HayServerClient::HayServerClient(QObject* parent) : QObject(parent) {}

HayServerClient::~HayServerClient() {
    stop();
}

bool HayServerClient::start() {
    if (process_) return isReady();

    QString program = qEnvironmentVariable("HAY_SERVER");
    if (program.isEmpty())
        program = QStandardPaths::findExecutable("hay-server");
    if (program.isEmpty()) {
        const QString bundled = QCoreApplication::applicationDirPath() + "/hay-server";
        if (QFileInfo::exists(bundled)) program = bundled;
    }
    if (program.isEmpty()) return false;

    process_ = new QProcess(this);
    process_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process_, &QProcess::readyReadStandardOutput, this, [this]() { readLines(); });
    connect(process_, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        failPending(QStringLiteral("hay-server exited"));
        session_.clear();
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        failPending(QStringLiteral("hay-server error"));
    });
    process_->start(program, {});
    if (!process_->waitForStarted(2000)) {
        process_->deleteLater();
        process_ = nullptr;
        return false;
    }
    if (!createSession()) {
        stop();
        return false;
    }
    return true;
}

bool HayServerClient::createSession() {
    const quint64 id = nextId_++;
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    pending_[id] = [this, &loop](const QJsonObject& result, const QString& error) {
        if (error.isEmpty())
            session_ = result.value(QStringLiteral("session")).toString();
        loop.quit();
    };
    sendRequest(QJsonObject{{QStringLiteral("id"), (qint64)id},
                            {QStringLiteral("cmd"), QStringLiteral("create")}});
    guard.start(5000);
    loop.exec();
    pending_.erase(id);
    return !session_.isEmpty();
}

void HayServerClient::execute(const QString& source, const QJsonObject& inputs,
                              const QStringList& outputs, Callback callback) {
    if (!isReady()) {
        if (callback) callback({}, QStringLiteral("hay-server is not ready"));
        return;
    }
    const quint64 id = nextId_++;
    pending_[id] = std::move(callback);
    QJsonArray outputArray;
    for (const QString& name : outputs) outputArray.append(name);
    sendRequest(QJsonObject{{QStringLiteral("id"), (qint64)id},
                            {QStringLiteral("cmd"), QStringLiteral("execute")},
                            {QStringLiteral("session"), session_},
                            {QStringLiteral("source"), source},
                            {QStringLiteral("inputs"), inputs},
                            {QStringLiteral("outputs"), outputArray}});
}

void HayServerClient::get(const QString& name, Callback callback) {
    if (!isReady()) {
        if (callback) callback({}, QStringLiteral("hay-server is not ready"));
        return;
    }
    const quint64 id = nextId_++;
    pending_[id] = std::move(callback);
    sendRequest(QJsonObject{{QStringLiteral("id"), (qint64)id},
                            {QStringLiteral("cmd"), QStringLiteral("get")},
                            {QStringLiteral("session"), session_},
                            {QStringLiteral("name"), name}});
}

void HayServerClient::getSummary(const QString& name, Callback callback) {
    if (!isReady()) {
        if (callback) callback({}, QStringLiteral("hay-server is not ready"));
        return;
    }
    const quint64 id = nextId_++;
    pending_[id] = std::move(callback);
    sendRequest(QJsonObject{{QStringLiteral("id"), (qint64)id},
                            {QStringLiteral("cmd"), QStringLiteral("get_summary")},
                            {QStringLiteral("session"), session_},
                            {QStringLiteral("name"), name}});
}

void HayServerClient::resetSession() {
    if (!isReady()) return;
    sendRequest(QJsonObject{{QStringLiteral("id"), (qint64)nextId_++},
                            {QStringLiteral("cmd"), QStringLiteral("reset")},
                            {QStringLiteral("session"), session_}});
}

void HayServerClient::stop() {
    if (!process_) return;
    disconnect(process_, nullptr, this, nullptr);
    if (process_->state() != QProcess::NotRunning) {
        process_->kill();
        process_->waitForFinished(500);
    }
    process_->deleteLater();
    process_ = nullptr;
    buffer_.clear();
    session_.clear();
    failPending(QStringLiteral("hay-server stopped"));
}

void HayServerClient::sendRequest(const QJsonObject& request) {
    if (!process_) return;
    const QByteArray line = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    process_->write(line);
    process_->waitForBytesWritten(100);
}

void HayServerClient::readLines() {
    if (!process_) return;
    buffer_ += process_->readAllStandardOutput();
    int newline = buffer_.indexOf('\n');
    while (newline >= 0) {
        const QByteArray line = buffer_.left(newline);
        buffer_.remove(0, newline + 1);
        const QJsonObject response = QJsonDocument::fromJson(line).object();
        const qint64 id = (qint64)response.value(QStringLiteral("id")).toDouble();
        auto it = pending_.find((quint64)id);
        if (it != pending_.end()) {
            Callback callback = std::move(it->second);
            pending_.erase(it);
            const bool ok = response.value(QStringLiteral("ok")).toBool();
            const QJsonObject result = response.value(QStringLiteral("result")).toObject();
            const QString error = ok ? QString()
                                     : response.value(QStringLiteral("error")).toString();
            if (callback) callback(ok ? result : QJsonObject{}, error);
        }
        newline = buffer_.indexOf('\n');
    }
}

void HayServerClient::failPending(const QString& error) {
    auto pending = std::move(pending_);
    pending_.clear();
    for (auto& [id, callback] : pending) {
        if (callback) callback({}, error);
    }
}

} // namespace econograph
