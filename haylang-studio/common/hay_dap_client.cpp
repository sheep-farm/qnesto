// SPDX-License-Identifier: LGPL-3.0-or-later
#include "hay_dap_client.h"

#if defined(Q_OS_WASM)

// QProcess does not exist on Qt for WebAssembly. Debugging is a native
// desktop feature; the web build keeps the API but only reports why it is
// unavailable, so the editor UI still compiles and behaves gracefully.
#include <QJsonObject>

QString hayExecutablePath() { return {}; }

HayDapClient::HayDapClient(QObject* parent) : QObject(parent) {}
HayDapClient::~HayDapClient() = default;

bool HayDapClient::start(const QString&, const QList<int>&, const QString&) {
    emit failed(QStringLiteral("Debugging is not available in the web build"));
    return false;
}
bool HayDapClient::isRunning() const { return false; }
void HayDapClient::stop() {}
void HayDapClient::setBreakpoints(const QString&, const QList<int>&) {}
void HayDapClient::continueExecution() {}
void HayDapClient::next() {}
void HayDapClient::stepIn() {}
void HayDapClient::stepOut() {}
void HayDapClient::pause() {}
void HayDapClient::disconnect() {}
void HayDapClient::requestStackTrace(int) {}
void HayDapClient::requestScopes(int) {}
void HayDapClient::requestVariables(int) {}
void HayDapClient::evaluate(const QString&, int) {}
int HayDapClient::fetchDataFrame(int, const QString&) { return 0; }
void HayDapClient::sendMessage(const QJsonObject&) {}
void HayDapClient::sendRequest(const QString&, const QJsonObject&,
                               const QJsonObject&) {}
void HayDapClient::sendControl(const QString&, const QJsonObject&) {}
void HayDapClient::flush() {}
void HayDapClient::handleMessage(const QJsonObject&) {}
void HayDapClient::handleResponse(const QJsonObject&) {}
void HayDapClient::handleEvent(const QJsonObject&) {}
QString HayDapClient::locateHay() const { return {}; }

#else

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

HayDapClient::HayDapClient(QObject* parent) : QObject(parent) {}

HayDapClient::~HayDapClient() {
    stop();
}

QString hayExecutablePath() {
    const QString fromEnv = qEnvironmentVariable("HAY");
    if (!fromEnv.isEmpty() && QFileInfo::exists(fromEnv)) return fromEnv;
    const QString found = QStandardPaths::findExecutable("hay");
    if (!found.isEmpty()) return found;
    const QString local = QDir::homePath() + "/.local/bin/hay";
    if (QFileInfo::exists(local)) return local;
    return {};
}

QString HayDapClient::locateHay() const {
    return hayExecutablePath();
}

bool HayDapClient::start(const QString& program, const QList<int>& breakpoints,
                        const QString& workingDirectory) {
    stop();
    const QString hay = locateHay();
    if (hay.isEmpty()) {
        emit failed(QStringLiteral("hay executable not found"));
        return false;
    }
    // The adapter and its child working directory must agree on one path:
    // normalize once, so relative bus payloads cannot resolve twice.
    program_ = QFileInfo(program).absoluteFilePath();
    path_ = program_;
    breakpoints_ = breakpoints;
    launchSent_ = false;
    sessionInitialized_ = false;
    finished_ = false;
    buffer_.clear();
    pending_.clear();

    process_ = new QProcess(this);
    process_->setProcessChannelMode(QProcess::SeparateChannels);
    process_->setWorkingDirectory(workingDirectory.isEmpty()
                                      ? QFileInfo(program).absolutePath()
                                      : workingDirectory);
    connect(process_, &QProcess::readyReadStandardOutput, this, [this]() { flush(); });
    connect(process_, &QProcess::readyReadStandardError, this, [this]() {
        if (!process_) return;
        const QString text = QString::fromUtf8(process_->readAllStandardError());
        if (!text.isEmpty()) emit output(QStringLiteral("stderr"), text);
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (process_ && process_->error() != QProcess::UnknownError)
            emit failed(process_->errorString());
    });
    connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
        if (finished_) return;
        finished_ = true;
        emit exited(code);
        emit terminated();
    });

    process_->start(hay, {QStringLiteral("dap"), program});
    if (!process_->waitForStarted(3000)) {
        emit failed(QStringLiteral("failed to start hay dap"));
        process_->deleteLater();
        process_ = nullptr;
        return false;
    }

    sendRequest(QStringLiteral("initialize"), QJsonObject{
        {QStringLiteral("clientID"), QStringLiteral("qnesto-editor")},
        {QStringLiteral("adapterID"), QStringLiteral("hayashi")},
        {QStringLiteral("linesStartAt1"), true},
        {QStringLiteral("columnsStartAt1"), true},
        {QStringLiteral("pathFormat"), QStringLiteral("path")},
    });
    return true;
}

bool HayDapClient::isRunning() const {
    return process_ && process_->state() != QProcess::NotRunning;
}

void HayDapClient::stop() {
    if (!process_) return;
    sendControl(QStringLiteral("disconnect"));
    if (process_->state() != QProcess::NotRunning) {
        if (!process_->waitForFinished(400)) process_->kill();
    }
    QObject::disconnect(process_, nullptr, this, nullptr);
    process_->deleteLater();
    process_ = nullptr;
    finished_ = true;
    pending_.clear();
    for (auto it = dataFrameFetches_.begin(); it != dataFrameFetches_.end(); ++it)
        emit dataFrameFailed(it.key(), QStringLiteral("debug session ended"));
    dataFrameFetches_.clear();
}

void HayDapClient::setBreakpoints(const QString& path, const QList<int>& lines) {
    path_ = QFileInfo(path).absoluteFilePath();
    breakpoints_ = lines;
    if (!sessionInitialized_ || !process_) return;
    QJsonArray points;
    for (int line : lines) points.append(QJsonObject{{QStringLiteral("line"), line}});
    sendRequest(QStringLiteral("setBreakpoints"), QJsonObject{
        {QStringLiteral("source"), QJsonObject{{QStringLiteral("path"), path_}}},
        {QStringLiteral("breakpoints"), points},
    });
}

void HayDapClient::continueExecution() {
    sendControl(QStringLiteral("continue"));
}
void HayDapClient::next() {
    sendControl(QStringLiteral("next"));
}
void HayDapClient::stepIn() {
    sendControl(QStringLiteral("stepIn"));
}
void HayDapClient::stepOut() {
    sendControl(QStringLiteral("stepOut"));
}
void HayDapClient::pause() {
    sendControl(QStringLiteral("pause"));
}
void HayDapClient::disconnect() {
    sendControl(QStringLiteral("disconnect"));
}

void HayDapClient::requestStackTrace(int threadId) {
    sendRequest(QStringLiteral("stackTrace"), QJsonObject{
        {QStringLiteral("threadId"), threadId},
        {QStringLiteral("startFrame"), 0},
        {QStringLiteral("levels"), 32},
    }, QJsonObject{{QStringLiteral("kind"), QStringLiteral("stackTrace")}});
}

void HayDapClient::requestScopes(int frameId) {
    sendRequest(QStringLiteral("scopes"), QJsonObject{
        {QStringLiteral("frameId"), frameId},
    }, QJsonObject{{QStringLiteral("kind"), QStringLiteral("scopes")}});
}

void HayDapClient::requestVariables(int reference) {
    sendRequest(QStringLiteral("variables"), QJsonObject{
        {QStringLiteral("variablesReference"), reference},
    }, QJsonObject{{QStringLiteral("kind"), QStringLiteral("variables")},
                  {QStringLiteral("reference"), reference}});
}

int HayDapClient::fetchDataFrame(int reference, const QString& name) {
    const int token = nextDataFrameToken_++;
    DataFrameFetch fetch;
    fetch.name = name;
    dataFrameFetches_.insert(token, fetch);
    sendRequest(QStringLiteral("variables"),
                QJsonObject{{QStringLiteral("variablesReference"), reference}},
                QJsonObject{{QStringLiteral("kind"), QStringLiteral("df_columns")},
                            {QStringLiteral("df_token"), token}});
    return token;
}

void HayDapClient::startDataFrameColumns(int token, const QJsonArray& variables) {
    auto it = dataFrameFetches_.find(token);
    if (it == dataFrameFetches_.end()) return;
    it->columns.clear();
    it->values.clear();
    QVector<QPair<int, int>> requests; // variablesReference, column
    for (const auto& entry : variables) {
        const QJsonObject variable = entry.toObject();
        const int column = it->columns.size();
        it->columns << variable.value(QStringLiteral("name")).toString();
        it->values << QStringList();
        const int reference =
            variable.value(QStringLiteral("variablesReference")).toInt();
        if (reference > 0) requests.append(qMakePair(reference, column));
    }
    if (requests.isEmpty()) {
        emitDataFrame(token);
        return;
    }
    it->pending = requests.size();
    for (const auto& request : requests) {
        sendRequest(QStringLiteral("variables"),
                    QJsonObject{{QStringLiteral("variablesReference"),
                                 request.first}},
                    QJsonObject{{QStringLiteral("kind"), QStringLiteral("df_values")},
                                {QStringLiteral("df_token"), token},
                                {QStringLiteral("column"), request.second}});
    }
}

void HayDapClient::collectDataFrameColumn(int token, int column,
                                          const QJsonArray& variables) {
    auto it = dataFrameFetches_.find(token);
    if (it == dataFrameFetches_.end()) return;
    if (column < 0 || column >= it->values.size()) return;
    QStringList values;
    values.reserve(variables.size());
    for (const auto& entry : variables) {
        values << entry.toObject().value(QStringLiteral("value")).toString();
    }
    it->values[column] = values;
    if (--it->pending <= 0) emitDataFrame(token);
}

void HayDapClient::emitDataFrame(int token) {
    auto it = dataFrameFetches_.find(token);
    if (it == dataFrameFetches_.end()) return;
    const QString name = it->name;
    const QStringList columns = it->columns;
    const QVector<QStringList> values = it->values;
    dataFrameFetches_.erase(it);

    int rowCount = 0;
    for (const QStringList& column : values)
        rowCount = qMax(rowCount, column.size());
    QVector<QStringList> rows(rowCount);
    for (int row = 0; row < rowCount; ++row) {
        QStringList cells;
        cells.reserve(columns.size());
        for (int column = 0; column < columns.size(); ++column) {
            cells << (column < values.size() && row < values[column].size()
                          ? values[column][row]
                          : QString());
        }
        rows[row] = cells;
    }
    emit dataFrameReady(token, name, columns, rows);
}

void HayDapClient::evaluate(const QString& expression, int frameId) {
    QJsonObject arguments{{QStringLiteral("expression"), expression},
                          {QStringLiteral("context"), QStringLiteral("watch")}};
    if (frameId >= 0) arguments.insert(QStringLiteral("frameId"), frameId);
    sendRequest(QStringLiteral("evaluate"), arguments,
                QJsonObject{{QStringLiteral("kind"), QStringLiteral("evaluate")},
                            {QStringLiteral("expression"), expression}});
}

void HayDapClient::sendMessage(const QJsonObject& message) {
    if (!process_ || process_->state() == QProcess::NotRunning) return;
    const QByteArray body = QJsonDocument(message).toJson(QJsonDocument::Compact);
    process_->write("Content-Length: " + QByteArray::number(body.size()) +
                    "\r\n\r\n" + body);
}

void HayDapClient::sendRequest(const QString& command, const QJsonObject& arguments,
                               const QJsonObject& context) {
    const int seq = nextSeq_++;
    QJsonObject message{
        {QStringLiteral("seq"), seq},
        {QStringLiteral("type"), QStringLiteral("request")},
        {QStringLiteral("command"), command},
    };
    if (!arguments.isEmpty()) message.insert(QStringLiteral("arguments"), arguments);
    pending_.insert(seq, context);
    sendMessage(message);
}

void HayDapClient::sendControl(const QString& command, const QJsonObject& arguments) {
    // Control commands are fire-and-forget in the Hayashi adapter.
    const int seq = nextSeq_++;
    QJsonObject message{
        {QStringLiteral("seq"), seq},
        {QStringLiteral("type"), QStringLiteral("request")},
        {QStringLiteral("command"), command},
    };
    if (!arguments.isEmpty()) message.insert(QStringLiteral("arguments"), arguments);
    sendMessage(message);
}

void HayDapClient::flush() {
    if (!process_) return;
    buffer_ += process_->readAllStandardOutput();
    while (true) {
        const int headerEnd = buffer_.indexOf("\r\n\r\n");
        if (headerEnd < 0) return;
        int length = -1;
        for (const QByteArray& line : buffer_.left(headerEnd).split('\n')) {
            const QByteArray trimmed = line.trimmed();
            if (trimmed.toLower().startsWith("content-length:")) {
                length = trimmed.mid(int(trimmed.indexOf(':') + 1)).trimmed().toInt();
            }
        }
        if (length < 0) {
            buffer_.remove(0, headerEnd + 4);
            continue;
        }
        const int bodyStart = headerEnd + 4;
        if (buffer_.size() < bodyStart + length) return;
        const QByteArray body = buffer_.mid(bodyStart, length);
        buffer_.remove(0, bodyStart + length);
        const QJsonObject message = QJsonDocument::fromJson(body).object();
        if (!message.isEmpty()) handleMessage(message);
    }
}

void HayDapClient::handleMessage(const QJsonObject& message) {
    const QString type = message.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("response"))
        handleResponse(message);
    else if (type == QLatin1String("event"))
        handleEvent(message);
}

void HayDapClient::handleResponse(const QJsonObject& message) {
    const int seq = message.value(QStringLiteral("request_seq")).toInt();
    const QJsonObject context = pending_.take(seq);
    const QString command = message.value(QStringLiteral("command")).toString();
    const bool success = message.value(QStringLiteral("success")).toBool();
    const QJsonObject body = message.value(QStringLiteral("body")).toObject();
    const QString kind = context.value(QStringLiteral("kind")).toString();
    const int dfToken = context.value(QStringLiteral("df_token")).toInt(-1);
    if (!success) {
        if (dfToken >= 0) {
            // A failed table fetch is local to that tab; it must not mark the
            // whole debug session as errored.
            dataFrameFetches_.remove(dfToken);
            emit dataFrameFailed(
                dfToken, message.value(QStringLiteral("message")).toString());
            return;
        }
        emit failed(QStringLiteral("%1 failed: %2")
                        .arg(command,
                             message.value(QStringLiteral("message")).toString()));
        return;
    }
    if (kind == QLatin1String("df_columns")) {
        startDataFrameColumns(
            dfToken, body.value(QStringLiteral("variables")).toArray());
        return;
    }
    if (kind == QLatin1String("df_values")) {
        collectDataFrameColumn(
            dfToken, context.value(QStringLiteral("column")).toInt(),
            body.value(QStringLiteral("variables")).toArray());
        return;
    }
    if (command == QLatin1String("initialize")) {
        if (!launchSent_) {
            launchSent_ = true;
            sendRequest(QStringLiteral("launch"), QJsonObject{
                {QStringLiteral("program"), program_},
                {QStringLiteral("stopOnEntry"), false},
            });
        }
        return;
    }
    if (command == QLatin1String("setBreakpoints")) {
        emit breakpointsSet(body.value(QStringLiteral("breakpoints")).toArray());
        return;
    }
    if (command == QLatin1String("stackTrace")) {
        emit stackTraceReceived(body.value(QStringLiteral("stackFrames")).toArray());
        return;
    }
    if (command == QLatin1String("scopes")) {
        emit scopesReceived(body.value(QStringLiteral("scopes")).toArray());
        return;
    }
    if (command == QLatin1String("variables")) {
        emit variablesReceived(
            context.value(QStringLiteral("reference")).toInt(),
            body.value(QStringLiteral("variables")).toArray());
        return;
    }
    if (command == QLatin1String("evaluate")) {
        emit evaluateReceived(context.value(QStringLiteral("expression")).toString(),
                              body);
        return;
    }
}

void HayDapClient::handleEvent(const QJsonObject& message) {
    const QString event = message.value(QStringLiteral("event")).toString();
    const QJsonObject body = message.value(QStringLiteral("body")).toObject();
    if (event == QLatin1String("initialized")) {
        sessionInitialized_ = true;
        QJsonArray points;
        for (int line : breakpoints_)
            points.append(QJsonObject{{QStringLiteral("line"), line}});
        sendRequest(QStringLiteral("setBreakpoints"), QJsonObject{
            {QStringLiteral("source"), QJsonObject{{QStringLiteral("path"), path_}}},
            {QStringLiteral("breakpoints"), points},
        });
        sendRequest(QStringLiteral("configurationDone"), QJsonObject());
        emit initialized();
    } else if (event == QLatin1String("stopped")) {
        emit stopped(body);
    } else if (event == QLatin1String("output")) {
        emit output(body.value(QStringLiteral("category")).toString(),
                    body.value(QStringLiteral("output")).toString());
    } else if (event == QLatin1String("terminated")) {
        if (!finished_) {
            finished_ = true;
            emit terminated();
        }
    } else if (event == QLatin1String("exited")) {
        emit exited(body.value(QStringLiteral("exitCode")).toInt());
    }
}

#endif // Q_OS_WASM
