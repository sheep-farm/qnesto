// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Shared Hayashi DAP debugger UI/session used by both the pure .hay editor
// plugin and Econograph node script editors. It owns the right-hand Debug
// panel (controls, variables tree, evaluate, DataFrame snapshots) and talks
// to `hay dap <program>` through HayDapClient.

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

#include "sdk/qnesto_contract.h"

class CodeEditor;
class DataChartView;
class HayDapClient;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QWidget;

class HayDebugSession : public QObject {
public:
    using BreakpointMapper = std::function<QList<int>(int)>;
    using LineMapper = std::function<int(int)>;

    explicit HayDebugSession(qnesto::sdk::HostContext* host,
                             QObject* parent = nullptr);
    ~HayDebugSession() override;

    void setHost(qnesto::sdk::HostContext* host) { host_ = host; }
    // Optional mapping between editor source lines and the temporary program
    // passed to the adapter (1:1 when unset).
    void setLineMapping(BreakpointMapper sourceToProgram,
                        LineMapper programToSource);

    // Starts `hay dap <programPath>` for the editor. Breakpoints are given in
    // editor source lines and mapped through setLineMapping().
    bool start(const QString& programPath, CodeEditor* editor,
               const QList<int>& sourceBreakpoints,
               const QString& workingDirectory = QString());
    void syncBreakpoints(const QList<int>& sourceBreakpoints);

    bool isActive() const;         // a DAP client exists
    bool isPaused() const { return paused_; }
    bool isRunning() const;        // active and not paused at a breakpoint
    QWidget* panelWidget() const { return page_; }

    void continueExecution();
    void next();
    void stepIn();
    void stepOut();
    void stop();
    void shutdown();

    // Called by the owning plugin when a tab is closed. Returns true when the
    // widget was a DataFrame snapshot owned by this session.
    bool handleTabClosed(QWidget* widget);

    std::function<void()> onStateChanged;
    std::function<void(const QString& category, const QString& text)> onOutput;
    std::function<void()> onTerminated;
    std::function<void()> onStopped;
    std::function<void(const QString& message)> onFailed;

private:
    struct DataFrameView {
        QPointer<QWidget> page;
        QPointer<QTableWidget> table;
        QPointer<DataChartView> chart;
        QPointer<QLabel> status;
        QString displayTitle;
    };

    bool panelAttached() const;
    void ensurePanel();
    void setControls(bool paused);
    void setStatus(const QString& text);
    void notifyState();
    QList<int> mappedBreakpoints(const QList<int>& sourceLines) const;
    int sourceLineFor(int programLine) const;
    void applyStackTrace(const QJsonArray& frames);
    void populateScopes(const QJsonArray& scopes);
    void fillVariables(int reference, const QJsonArray& variables);
    void evaluateExpression();
    bool isDataFrameItem(QTreeWidgetItem* item) const;
    void openDataFrameView(QTreeWidgetItem* item);
    void openDataFrameView(int reference, const QString& name,
                           const QString& summary, bool graph);
    void applyDataFrame(int token, const QStringList& columns,
                        const QVector<QStringList>& rows);
    void dataFrameFailed(int token, const QString& message);
    void clearEditorLine();
    void stopInternal(bool notify);

    qnesto::sdk::HostContext* host_ = nullptr;
    QPointer<HayDapClient> dap_;
    QPointer<CodeEditor> editor_;
    QPointer<QWidget> page_;
    QPointer<QLabel> status_;
    QPointer<QTreeWidget> variables_;
    QPointer<QLineEdit> expression_;
    QPointer<QPushButton> evaluate_;
    QPointer<QLabel> result_;
    QPointer<QPushButton> continueButton_;
    QPointer<QPushButton> nextButton_;
    QPointer<QPushButton> stepInButton_;
    QPointer<QPushButton> stepOutButton_;
    QPointer<QPushButton> stopButton_;
    QHash<int, QTreeWidgetItem*> variableItems_;
    QHash<int, DataFrameView> dataViews_;
    QMetaObject::Connection pageDestroyed_;
    QString programPath_;
    BreakpointMapper sourceToProgram_;
    LineMapper programToSource_;
    int frameId_ = -1;
    bool paused_ = false;
    bool finishing_ = false;
};
