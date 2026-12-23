// SPDX-License-Identifier: LGPL-3.0-or-later
#include "hay_debug_session.h"

#include <QComboBox>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include "code_editor.h"
#include "data_chart.h"
#include "hay_dap_client.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_shell.h"

using qnesto::sdk::HostContext;

namespace {

// Desktop icon lookup with an explicit fallback theme. Some icon themes
// have no debug artwork, while Breeze ships the canonical freedesktop names.
QIcon desktopIcon(const QString& name) {
    const QIcon themeIcon = QIcon::fromTheme(name);
    if (!themeIcon.isNull()) return themeIcon;
    static const QStringList themes = {
        QStringLiteral("breeze-dark"), QStringLiteral("breeze"),
        QStringLiteral("Papirus-Dark"), QStringLiteral("Papirus")};
    static const QStringList sizes = {
        QStringLiteral("16"), QStringLiteral("22"),
        QStringLiteral("24"), QStringLiteral("32")};
    for (const QString& root : QIcon::themeSearchPaths()) {
        for (const QString& theme : themes) {
            for (const QString& size : sizes) {
                const QString base = root + QLatin1Char('/') + theme +
                                     QStringLiteral("/actions/") + size +
                                     QLatin1Char('/') + name;
                if (QFileInfo::exists(base + QStringLiteral(".svg")))
                    return QIcon(base + QStringLiteral(".svg"));
                if (QFileInfo::exists(base + QStringLiteral(".png")))
                    return QIcon(base + QStringLiteral(".png"));
            }
        }
    }
    return {};
}

} // namespace

HayDebugSession::HayDebugSession(HostContext* host, QObject* parent)
    : QObject(parent), host_(host) {}

HayDebugSession::~HayDebugSession() {
    shutdown();
}

void HayDebugSession::setLineMapping(BreakpointMapper sourceToProgram,
                                     LineMapper programToSource) {
    sourceToProgram_ = std::move(sourceToProgram);
    programToSource_ = std::move(programToSource);
}

bool HayDebugSession::isActive() const {
    return !dap_.isNull();
}

bool HayDebugSession::isRunning() const {
    return dap_ && !paused_;
}

bool HayDebugSession::panelAttached() const {
    if (!page_ || !host_ || !host_->shell() || !host_->shell()->window())
        return false;
    for (QTabWidget* tabs :
         host_->shell()->window()->findChildren<QTabWidget*>())
        if (tabs->indexOf(page_) >= 0) return true;
    return false;
}

void HayDebugSession::setControls(bool paused) {
    if (continueButton_) continueButton_->setEnabled(paused && dap_);
    if (nextButton_) nextButton_->setEnabled(paused && dap_);
    if (stepInButton_) stepInButton_->setEnabled(paused && dap_);
    if (stepOutButton_) stepOutButton_->setEnabled(paused && dap_);
    if (stopButton_) stopButton_->setEnabled(dap_ != nullptr);
    if (expression_) expression_->setEnabled(paused);
    if (evaluate_) evaluate_->setEnabled(paused);
}

void HayDebugSession::setStatus(const QString& text) {
    if (status_) status_->setText(text);
    notifyState();
}

void HayDebugSession::notifyState() {
    if (onStateChanged) onStateChanged();
}

void HayDebugSession::ensurePanel() {
    if (!host_ || !host_->shell()) return;
    if (page_) {
        // Closing the panel tab only detaches it; re-show the same page so
        // the widgets, output and variable item map stay valid.
        if (!panelAttached())
            host_->shell()->addRightWidget(page_, QStringLiteral("Debug"), 1 | 2);
        return;
    }

    auto* page = new QWidget;
    page->setObjectName(QStringLiteral("hayDebugPage"));
    page->setProperty("qnestDebug", true);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QVBoxLayout;
    header->setContentsMargins(6, 4, 6, 4);
    header->setSpacing(2);
    auto* status = new QLabel(QStringLiteral("Debug ready"), page);
    status->setObjectName(QStringLiteral("hayDebugStatus"));
    QFont statusFont = status->font();
    statusFont.setBold(true);
    status->setFont(statusFont);
    header->addWidget(status);

    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(2);
    header->addLayout(toolbar);

    auto colorizedIcon = [page](QStyle::StandardPixmap standard) {
        QPixmap pixmap =
            page->style()->standardIcon(standard).pixmap(QSize(16, 16));
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), page->palette().color(QPalette::ButtonText));
        painter.end();
        return QIcon(pixmap);
    };

    auto addIconButton = [&](const QString& iconName,
                             QStyle::StandardPixmap fallback,
                             const QString& name, const QString& tooltip,
                             std::function<void()> action) {
        auto* button = new QPushButton(page);
        button->setFlat(true);
        QIcon icon = desktopIcon(iconName);
        if (icon.isNull()) icon = colorizedIcon(fallback);
        button->setIcon(icon);
        button->setIconSize(QSize(16, 16));
        button->setFixedSize(28, 24);
        button->setToolTip(tooltip);
        button->setAccessibleName(name);
        QObject::connect(button, &QPushButton::clicked, page,
                         [action]() { action(); });
        toolbar->addWidget(button);
        return button;
    };

    continueButton_ = addIconButton(
        QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay,
        QStringLiteral("Continue"), QStringLiteral("Continue (F5)"),
        [this]() { continueExecution(); });
    stopButton_ = addIconButton(
        QStringLiteral("media-playback-stop"), QStyle::SP_MediaStop,
        QStringLiteral("Stop"), QStringLiteral("Stop (Shift+F5)"),
        [this]() { stop(); });
    toolbar->addSpacing(8);
    nextButton_ = addIconButton(
        QStringLiteral("debug-step-over"), QStyle::SP_ArrowRight,
        QStringLiteral("Step Over"), QStringLiteral("Step Over (F10)"),
        [this]() { next(); });
    stepInButton_ = addIconButton(
        QStringLiteral("debug-step-into"), QStyle::SP_ArrowDown,
        QStringLiteral("Step Into"), QStringLiteral("Step Into (Ctrl+F11)"),
        [this]() { stepIn(); });
    stepOutButton_ = addIconButton(
        QStringLiteral("debug-step-out"), QStyle::SP_ArrowUp,
        QStringLiteral("Step Out"), QStringLiteral("Step Out (Shift+F11)"),
        [this]() { stepOut(); });
    toolbar->addStretch();
    layout->addLayout(header);

    auto* variables = new QTreeWidget(page);
    variables->setObjectName(QStringLiteral("hayDebugVariables"));
    variables->setColumnCount(2);
    variables->setHeaderLabels(
        {QStringLiteral("Variable"), QStringLiteral("Value")});
    variables->setRootIsDecorated(true);
    variables->setUniformRowHeights(true);
    variables->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    variables->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    variables->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(variables, 1);

    QObject::connect(variables, &QTreeWidget::customContextMenuRequested, page,
                     [this, page](const QPoint& pos) {
        QTreeWidgetItem* item = variables_ ? variables_->itemAt(pos) : nullptr;
        if (!isDataFrameItem(item) || !dap_) return;
        const int reference = item->data(0, Qt::UserRole).toInt();
        const QString name = item->text(0);
        const QString summary = item->text(1);
        auto* menu = new QMenu(variables_);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        QAction* tableAction =
            menu->addAction(QStringLiteral("View DataFrame..."));
        QAction* chartAction = menu->addAction(QStringLiteral("View Graph..."));
        QObject::connect(tableAction, &QAction::triggered, page,
                         [this, reference, name, summary]() {
            openDataFrameView(reference, name, summary, false);
        });
        QObject::connect(chartAction, &QAction::triggered, page,
                         [this, reference, name, summary]() {
            openDataFrameView(reference, name, summary, true);
        });
        menu->popup(variables_->viewport()->mapToGlobal(pos));
    });
    QObject::connect(variables, &QTreeWidget::itemDoubleClicked, page,
                     [this](QTreeWidgetItem* item, int) {
        if (isDataFrameItem(item) && dap_) openDataFrameView(item);
    });

    auto* evaluateRow = new QHBoxLayout;
    evaluateRow->setContentsMargins(6, 4, 6, 4);
    auto* expression = new QLineEdit(page);
    expression->setObjectName(QStringLiteral("hayDebugExpression"));
    expression->setPlaceholderText(QStringLiteral("Evaluate expression"));
    auto* evaluateButton = new QPushButton(QStringLiteral("Evaluate"), page);
    evaluateButton->setObjectName(QStringLiteral("hayDebugEvaluate"));
    evaluateRow->addWidget(expression, 1);
    evaluateRow->addWidget(evaluateButton);
    layout->addLayout(evaluateRow);
    auto* result = new QLabel(page);
    result->setObjectName(QStringLiteral("hayDebugResult"));
    result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    result->setWordWrap(true);
    result->setContentsMargins(6, 0, 6, 4);
    layout->addWidget(result);

    QObject::connect(variables, &QTreeWidget::itemExpanded, page,
                     [this](QTreeWidgetItem* item) {
        if (!item || !dap_) return;
        const int reference = item->data(0, Qt::UserRole).toInt();
        if (reference > 0 && !item->data(0, Qt::UserRole + 2).toBool())
            dap_->requestVariables(reference);
    });
    QObject::connect(evaluateButton, &QPushButton::clicked, page,
                     [this]() { evaluateExpression(); });
    QObject::connect(expression, &QLineEdit::returnPressed, page,
                     [this]() { evaluateExpression(); });

    pageDestroyed_ = QObject::connect(
        page, &QObject::destroyed, page, [this]() {
            // Window teardown: the menu registry and shell may already be
            // gone, so never refresh menu state from here.
            pageDestroyed_ = {};
            onStateChanged = nullptr;
            page_ = nullptr;
            status_ = nullptr;
            variables_ = nullptr;
            expression_ = nullptr;
            evaluate_ = nullptr;
            result_ = nullptr;
            continueButton_ = nullptr;
            nextButton_ = nullptr;
            stepInButton_ = nullptr;
            stepOutButton_ = nullptr;
            stopButton_ = nullptr;
            stop();
        });

    page_ = page;
    status_ = status;
    variables_ = variables;
    expression_ = expression;
    evaluate_ = evaluateButton;
    result_ = result;
    host_->shell()->addRightWidget(page, QStringLiteral("Debug"), 1 | 2);
    setControls(false);
}

QList<int> HayDebugSession::mappedBreakpoints(const QList<int>& sourceLines) const {
    QList<int> mapped;
    for (int line : sourceLines) {
        if (!sourceToProgram_) {
            mapped.append(line);
            continue;
        }
        for (int programLine : sourceToProgram_(line))
            if (programLine > 0 && !mapped.contains(programLine))
                mapped.append(programLine);
    }
    return mapped;
}

int HayDebugSession::sourceLineFor(int programLine) const {
    return programToSource_ ? programToSource_(programLine) : programLine;
}

bool HayDebugSession::start(const QString& programPath, CodeEditor* editor,
                            const QList<int>& sourceBreakpoints,
                            const QString& workingDirectory) {
    if (!host_ || !host_->shell() || !editor) return false;
    stopInternal(false);
    ensurePanel();
    if (!page_) return false;

    programPath_ = QFileInfo(programPath).absoluteFilePath();
    editor_ = editor;
    frameId_ = -1;
    paused_ = false;
    finishing_ = false;
    if (variables_) variables_->clear();
    if (result_) result_->clear();
    variableItems_.clear();
    setControls(false);
    setStatus(QStringLiteral("Starting\u2026"));

    dap_ = new HayDapClient(page_);
    QObject::connect(dap_, &HayDapClient::initialized, page_, [this]() {
        setStatus(QStringLiteral("Running\u2026"));
    });
    QObject::connect(dap_, &HayDapClient::stopped, page_,
                     [this](const QJsonObject& body) {
        paused_ = true;
        const QString reason = body.value(QStringLiteral("reason")).toString();
        setStatus(QStringLiteral("Paused (%1)").arg(reason));
        setControls(true);
        if (dap_) dap_->requestStackTrace();
    });
    QObject::connect(dap_, &HayDapClient::stackTraceReceived, page_,
                     [this](const QJsonArray& frames) { applyStackTrace(frames); });
    QObject::connect(dap_, &HayDapClient::scopesReceived, page_,
                     [this](const QJsonArray& scopes) { populateScopes(scopes); });
    QObject::connect(dap_, &HayDapClient::variablesReceived, page_,
                     [this](int reference, const QJsonArray& variables) {
        fillVariables(reference, variables);
    });
    QObject::connect(dap_, &HayDapClient::dataFrameReady, page_,
                     [this](int token, const QString&,
                            const QStringList& columns,
                            const QVector<QStringList>& rows) {
        applyDataFrame(token, columns, rows);
    });
    QObject::connect(dap_, &HayDapClient::dataFrameFailed, page_,
                     [this](int token, const QString& message) {
        dataFrameFailed(token, message);
    });
    QObject::connect(dap_, &HayDapClient::evaluateReceived, page_,
                     [this](const QString& expression, const QJsonObject& body) {
        if (!result_) return;
        const QString value = body.value(QStringLiteral("result")).toString();
        const QString type = body.value(QStringLiteral("type")).toString();
        result_->setText(type.isEmpty()
                             ? QStringLiteral("%1 = %2").arg(expression, value)
                             : QStringLiteral("%1 = %2 (%3)")
                                   .arg(expression, value, type));
    });
    QObject::connect(dap_, &HayDapClient::output, page_,
                     [this](const QString& category, const QString& text) {
        if (finishing_) return;
        if (onOutput) onOutput(category, text);
    });
    QObject::connect(dap_, &HayDapClient::terminated, page_, [this]() {
        if (finishing_) return;
        finishing_ = true;
        clearEditorLine();
        editor_ = nullptr;
        frameId_ = -1;
        paused_ = false;
        variableItems_.clear();
        if (variables_) variables_->clear();
        for (auto it = dataViews_.begin(); it != dataViews_.end(); ++it)
            if (it->status)
                it->status->setText(QStringLiteral("Debug session ended"));
        dataViews_.clear();
        if (dap_) {
            HayDapClient* client = dap_;
            dap_ = nullptr;
            client->deleteLater();
        }
        setControls(false);
        setStatus(QStringLiteral("Finished"));
        if (onTerminated) onTerminated();
    });
    QObject::connect(dap_, &HayDapClient::failed, page_,
                     [this](const QString& message) {
        setStatus(QStringLiteral("Debug error: %1").arg(message));
        if (onFailed) onFailed(message);
    });

    const bool started =
        dap_ && dap_->start(programPath_, mappedBreakpoints(sourceBreakpoints),
                            workingDirectory);
    if (!started) {
        if (dap_) {
            HayDapClient* client = dap_;
            dap_ = nullptr;
            client->deleteLater();
        }
        editor_ = nullptr;
        paused_ = false;
        setControls(false);
        notifyState();
        return false;
    }
    notifyState();
    return true;
}

void HayDebugSession::syncBreakpoints(const QList<int>& sourceBreakpoints) {
    if (!dap_ || programPath_.isEmpty()) return;
    dap_->setBreakpoints(programPath_, mappedBreakpoints(sourceBreakpoints));
}

void HayDebugSession::clearEditorLine() {
    if (editor_) editor_->clearDebugLine();
}

void HayDebugSession::continueExecution() {
    if (!dap_ || !paused_) return;
    paused_ = false;
    clearEditorLine();
    setControls(false);
    setStatus(QStringLiteral("Running\u2026"));
    dap_->continueExecution();
}

void HayDebugSession::next() {
    if (!dap_ || !paused_) return;
    paused_ = false;
    clearEditorLine();
    setControls(false);
    setStatus(QStringLiteral("Running\u2026"));
    dap_->next();
}

void HayDebugSession::stepIn() {
    if (!dap_ || !paused_) return;
    paused_ = false;
    clearEditorLine();
    setControls(false);
    setStatus(QStringLiteral("Running\u2026"));
    dap_->stepIn();
}

void HayDebugSession::stepOut() {
    if (!dap_ || !paused_) return;
    paused_ = false;
    clearEditorLine();
    setControls(false);
    setStatus(QStringLiteral("Running\u2026"));
    dap_->stepOut();
}

void HayDebugSession::stop() {
    stopInternal(true);
}

void HayDebugSession::stopInternal(bool notify) {
    const bool wasActive = !dap_.isNull();
    finishing_ = true;
    if (dap_) {
        HayDapClient* client = dap_;
        dap_ = nullptr; // stop() can synchronously deliver terminated()
        client->stop();
        client->deleteLater();
    }
    clearEditorLine();
    editor_ = nullptr;
    frameId_ = -1;
    paused_ = false;
    variableItems_.clear();
    if (variables_) variables_->clear();
    for (auto it = dataViews_.begin(); it != dataViews_.end(); ++it)
        if (it->status)
            it->status->setText(QStringLiteral("Debug session ended"));
    dataViews_.clear();
    setControls(false);
    if (status_) setStatus(QStringLiteral("Stopped"));
    else notifyState();
    if (notify && wasActive && onStopped) onStopped();
}

void HayDebugSession::shutdown() {
    if (pageDestroyed_) {
        QObject::disconnect(pageDestroyed_);
        pageDestroyed_ = {};
    }
    onStateChanged = nullptr;
    onOutput = nullptr;
    onTerminated = nullptr;
    onStopped = nullptr;
    onFailed = nullptr;
    stopInternal(false);
}

void HayDebugSession::applyStackTrace(const QJsonArray& frames) {
    if (frames.isEmpty()) {
        frameId_ = -1;
        variableItems_.clear();
        if (variables_) variables_->clear();
        return;
    }
    const QJsonObject frame = frames.first().toObject();
    frameId_ = (int)frame.value(QStringLiteral("id")).toDouble();
    const int programLine = frame.value(QStringLiteral("line")).toInt();
    const int sourceLine = sourceLineFor(programLine);
    if (editor_ && sourceLine > 0) editor_->setDebugLine(sourceLine);
    variableItems_.clear();
    if (variables_) variables_->clear();
    if (dap_ && frameId_ >= 0) dap_->requestScopes(frameId_);
}

void HayDebugSession::populateScopes(const QJsonArray& scopes) {
    if (!variables_) return;
    variables_->clear();
    variableItems_.clear();
    for (const auto& entry : scopes) {
        const QJsonObject scope = entry.toObject();
        const int reference =
            (int)scope.value(QStringLiteral("variablesReference")).toDouble();
        if (reference <= 0) continue;
        auto* item = new QTreeWidgetItem(variables_);
        item->setText(0, scope.value(QStringLiteral("name")).toString());
        item->setData(0, Qt::UserRole, reference);
        item->setData(0, Qt::UserRole + 2, false);
        new QTreeWidgetItem(item);
        variableItems_.insert(reference, item);
        if (scope.value(QStringLiteral("name")).toString() ==
            QLatin1String("Locals"))
            variables_->expandItem(item);
    }
}

void HayDebugSession::fillVariables(int reference, const QJsonArray& variables) {
    QTreeWidgetItem* parent = variableItems_.value(reference, nullptr);
    if (!parent) return;
    for (QTreeWidgetItem* child : parent->takeChildren()) delete child;
    for (const auto& entry : variables) {
        const QJsonObject variable = entry.toObject();
        auto* item = new QTreeWidgetItem(parent);
        item->setText(0, variable.value(QStringLiteral("name")).toString());
        item->setText(1, variable.value(QStringLiteral("value")).toString());
        item->setData(0, Qt::UserRole + 3,
                      variable.value(QStringLiteral("type")).toString());
        item->setData(0, Qt::UserRole + 4,
                      variable.value(QStringLiteral("value")).toString());
        if (isDataFrameItem(item))
            item->setToolTip(0, QStringLiteral(
                "Double-click for the table; right-click for table or graph"));
        const int childRef =
            (int)variable.value(QStringLiteral("variablesReference")).toDouble();
        if (childRef > 0) {
            item->setData(0, Qt::UserRole, childRef);
            item->setData(0, Qt::UserRole + 2, false);
            new QTreeWidgetItem(item);
            variableItems_.insert(childRef, item);
        }
    }
    parent->setData(0, Qt::UserRole + 2, true);
}

void HayDebugSession::evaluateExpression() {
    if (!dap_ || !paused_ || !expression_) return;
    const QString expression = expression_->text().trimmed();
    if (expression.isEmpty()) return;
    dap_->evaluate(expression, frameId_);
}

bool HayDebugSession::isDataFrameItem(QTreeWidgetItem* item) const {
    if (!item) return false;
    return item->data(0, Qt::UserRole + 3).toString() ==
               QLatin1String("DataFrame") ||
           item->text(1).startsWith(QLatin1String("DataFrame("));
}

void HayDebugSession::openDataFrameView(QTreeWidgetItem* item) {
    if (!item) return;
    openDataFrameView(item->data(0, Qt::UserRole).toInt(), item->text(0),
                      item->text(1), false);
}

void HayDebugSession::openDataFrameView(int reference, const QString& name,
                                        const QString& summary, bool graph) {
    if (!dap_ || !host_ || !host_->shell() || reference <= 0) return;

    auto* page = new QWidget;
    page->setProperty("hayDataFrameView", true);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 6, 6, 6);
    auto* status = new QLabel(QStringLiteral("Loading\u2026"), page);
    status->setObjectName(QStringLiteral("hayDataFrameStatus"));
    const QString displayTitle =
        QStringLiteral("%1  \u00b7  %2").arg(name, summary);

    DataChartView* chart = nullptr;
    QTableWidget* table = nullptr;
    if (graph) {
        chart = new DataChartView(page);
        auto* styleRow = new QHBoxLayout;
        styleRow->addWidget(new QLabel(QStringLiteral("Style:"), page));
        auto* style = new QComboBox(page);
        style->addItems({QStringLiteral("Auto"), QStringLiteral("Lines"),
                         QStringLiteral("Points")});
        styleRow->addWidget(style);
        styleRow->addStretch();
        layout->addLayout(styleRow);
        layout->addWidget(chart, 1);
        layout->addWidget(status);
        QObject::connect(style, QOverload<int>::of(&QComboBox::currentIndexChanged),
                         chart, [chart](int index) {
            chart->setSeriesMode(index == 1 ? DataChartView::SeriesMode::Lines
                                 : index == 2 ? DataChartView::SeriesMode::Points
                                              : DataChartView::SeriesMode::Auto);
        });
    } else {
        auto* title = new QLabel(displayTitle, page);
        QFont titleFont = title->font();
        titleFont.setBold(true);
        title->setFont(titleFont);
        table = new QTableWidget(page);
        table->setObjectName(QStringLiteral("hayDataFrameTable"));
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setAlternatingRowColors(true);
        table->setSelectionBehavior(QAbstractItemView::SelectItems);
        table->setSelectionMode(QAbstractItemView::ExtendedSelection);
        table->verticalHeader()->setVisible(false);
        layout->addWidget(title);
        layout->addWidget(status);
        layout->addWidget(table, 1);
    }

    QString tabTitle = name.isEmpty() ? QStringLiteral("DataFrame") : name;
    if (graph) tabTitle += QStringLiteral(" (graph)");
    host_->shell()->addTopComponent("center", page, tabTitle,
                                    qnesto::sdk::caps::Closeable);

    const int token = dap_->fetchDataFrame(reference, name);
    DataFrameView view;
    view.page = page;
    view.table = table;
    view.chart = chart;
    view.status = status;
    view.displayTitle = displayTitle;
    dataViews_.insert(token, view);
}

void HayDebugSession::applyDataFrame(int token, const QStringList& columns,
                                     const QVector<QStringList>& rows) {
    auto it = dataViews_.find(token);
    if (it == dataViews_.end()) return;
    QLabel* status = it->status.data();
    QString note = QStringLiteral("%1 rows \u00d7 %2 columns \u2014 snapshot while paused")
                       .arg(rows.size()).arg(columns.size());
    if (rows.size() >= 100)
        note += QStringLiteral(" (adapter cap: 100 rows per column)");

    if (DataChartView* chart = it->chart.data()) {
        chart->setData(it->displayTitle, columns, rows);
        if (status) status->setText(note);
        dataViews_.remove(token);
        return;
    }

    QTableWidget* table = it->table.data();
    if (!table || !status) return;
    table->setColumnCount(columns.size());
    table->setHorizontalHeaderLabels(columns);
    table->setRowCount(rows.size());
    for (int row = 0; row < rows.size(); ++row) {
        for (int column = 0; column < columns.size(); ++column) {
            const QString text =
                column < rows[row].size() ? rows[row][column] : QString();
            auto* cell = new QTableWidgetItem(text);
            bool numeric = false;
            if (!text.isEmpty()) text.toDouble(&numeric);
            cell->setTextAlignment(
                numeric ? (Qt::AlignRight | Qt::AlignVCenter)
                        : (Qt::AlignLeft | Qt::AlignVCenter));
            table->setItem(row, column, cell);
        }
    }
    table->resizeColumnsToContents();
    for (int column = 0; column < columns.size(); ++column)
        table->setColumnWidth(column, qMin(table->columnWidth(column), 320));
    status->setText(note);
    dataViews_.remove(token); // the tab now owns its data
}

void HayDebugSession::dataFrameFailed(int token, const QString& message) {
    auto it = dataViews_.find(token);
    if (it == dataViews_.end()) return;
    if (it->status)
        it->status->setText(
            QStringLiteral("Could not read the table: %1").arg(message));
    dataViews_.remove(token);
}

bool HayDebugSession::handleTabClosed(QWidget* widget) {
    if (!widget || !widget->property("hayDataFrameView").toBool()) return false;
    for (auto it = dataViews_.begin(); it != dataViews_.end(); ) {
        if (it->page == widget) it = dataViews_.erase(it);
        else ++it;
    }
    widget->deleteLater();
    return true;
}

