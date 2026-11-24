#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;

// Minimal Debug Adapter Protocol client for `hay dap <script>`.
//
// Hayashi's adapter answers initialize/launch/setBreakpoints/stackTrace/
// scopes/variables/evaluate with responses. continue/next/stepIn/stepOut/
// pause/disconnect are fire-and-forget: there is no response, only events
// (stopped/terminated/exited).
class HayDapClient : public QObject {
    Q_OBJECT
public:
    explicit HayDapClient(QObject* parent = nullptr);
    ~HayDapClient() override;

    bool start(const QString& program, const QList<int>& breakpoints);
    bool isRunning() const;
    void stop();

    void setBreakpoints(const QString& path, const QList<int>& lines);
    void continueExecution();
    void next();
    void stepIn();
    void stepOut();
    void pause();
    void disconnect();

    void requestStackTrace(int threadId = 1);
    void requestScopes(int frameId);
    void requestVariables(int reference);
    void evaluate(const QString& expression, int frameId = -1);

signals:
    void initialized();
    void stopped(const QJsonObject& body);
    void output(const QString& category, const QString& text);
    void terminated();
    void exited(int code);
    void breakpointsSet(const QJsonArray& breakpoints);
    void stackTraceReceived(const QJsonArray& frames);
    void scopesReceived(const QJsonArray& scopes);
    void variablesReceived(int reference, const QJsonArray& variables);
    void evaluateReceived(const QString& expression, const QJsonObject& body);
    void failed(const QString& message);

private:
    void sendMessage(const QJsonObject& message);
    void sendRequest(const QString& command, const QJsonObject& arguments,
                     const QJsonObject& context = QJsonObject());
    void sendControl(const QString& command, const QJsonObject& arguments = {});
    void flush();
    void handleMessage(const QJsonObject& message);
    void handleResponse(const QJsonObject& message);
    void handleEvent(const QJsonObject& message);
    QString locateHay() const;

    QProcess* process_ = nullptr;
    QByteArray buffer_;
    int nextSeq_ = 1;
    QHash<int, QJsonObject> pending_;
    QString program_;
    QString path_;
    QList<int> breakpoints_;
    bool launchSent_ = false;
    bool sessionInitialized_ = false;
    bool finished_ = false;
};
