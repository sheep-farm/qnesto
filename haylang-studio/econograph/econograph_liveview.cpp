// SPDX-License-Identifier: LGPL-3.0-or-later
#include "econograph_liveview.h"

#include "econograph_canvas.h"
#include "econograph_daemon.h"
#include "econograph_inspector.h"
#include "econograph_runtime.h"
#include "econograph_theme.h"
#include "econograph_graphview.h"
#include "../common/data_chart.h"

#include <QDateTime>
#include <QEvent>
#include <QFontDatabase>
#if !defined(Q_OS_WASM)
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#endif
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace econograph {

namespace {
constexpr int kMaxViewRows = 5000;
QList<QPointer<LiveDataFrameView>> g_liveDataFrameViews;
QList<QPointer<LiveTextView>> g_liveTextViews;

QString cssColor(const QColor& color) {
    if (color.alpha() == 255) return color.name(QColor::HexRgb);
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

QColor graphTextColor(const Graph* graph, const char* key,
                      const QColor& fallback) {
    if (graph) {
        const QJsonObject project =
            graph->style.value(QStringLiteral("text")).toObject();
        const QJsonValue value = project.value(QString::fromLatin1(key));
        if (value.isString()) {
            const QColor color(value.toString());
            if (color.isValid()) return color;
        }
    }
    return econograph::theme::appearanceColor("text", key, fallback);
}
}

DataFrameTableModel::DataFrameTableModel(QObject* parent)
    : QAbstractTableModel(parent) {}

void DataFrameTableModel::setFrame(const PortValue& value, int maxRows) {
    QStringList columns;
    const QVector<QStringList> rows =
        dataFrameTable(value, &columns, maxRows);

    if (columns != columns_) {
        beginResetModel();
        columns_ = columns;
        rows_ = rows;
        endResetModel();
        return;
    }

    if (rows.size() < rows_.size()) {
        beginRemoveRows(QModelIndex(), rows.size(), rows_.size() - 1);
        rows_.resize(rows.size());
        endRemoveRows();
    } else if (rows.size() > rows_.size()) {
        const int first = rows_.size();
        beginInsertRows(QModelIndex(), first, rows.size() - 1);
        for (int row = first; row < rows.size(); ++row) rows_.append(rows[row]);
        endInsertRows();
    }

    int firstChanged = -1;
    int lastChanged = -1;
    const int common = std::min(rows.size(), rows_.size());
    for (int row = 0; row < common; ++row) {
        if (rows_[row] == rows[row]) continue;
        rows_[row] = rows[row];
        if (firstChanged < 0) firstChanged = row;
        lastChanged = row;
    }
    if (firstChanged >= 0 && !columns_.isEmpty())
        emit dataChanged(index(firstChanged, 0),
                         index(lastChanged, columns_.size() - 1));
}

void DataFrameTableModel::clear() {
    beginResetModel();
    columns_.clear();
    rows_.clear();
    endResetModel();
}

int DataFrameTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

int DataFrameTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : columns_.size();
}

QVariant DataFrameTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        index.row() >= rows_.size() || index.column() < 0 ||
        index.column() >= columns_.size())
        return {};
    const QStringList& row = rows_[index.row()];
    const QString text = index.column() < row.size()
        ? row[index.column()] : QString();
    if (role == Qt::DisplayRole || role == Qt::EditRole) return text;
    if (role == Qt::TextAlignmentRole) {
        bool numeric = false;
        if (!text.isEmpty()) text.toDouble(&numeric);
        return int(numeric ? (Qt::AlignRight | Qt::AlignVCenter)
                           : (Qt::AlignLeft | Qt::AlignVCenter));
    }
    return {};
}

QVariant DataFrameTableModel::headerData(int section, Qt::Orientation orientation,
                                         int role) const {
    if (role != Qt::DisplayRole) return {};
    if (orientation == Qt::Horizontal)
        return section >= 0 && section < columns_.size()
            ? columns_[section] : QVariant();
    return section + 1;
}

QWidget* createLiveTextView(GraphCanvas* source, int nodeId, int port,
                            const QString& title, bool wrap) {
    return new LiveTextView(source, nodeId, port, title, wrap);
}

LiveTextView::LiveTextView(GraphCanvas* source, int nodeId, int port,
                           const QString& title, bool wrap, QWidget* parent)
    : QWidget(parent), source_(source), nodeId_(nodeId), port_(port),
      title_(title), wrap_(wrap) {
    setObjectName(QStringLiteral("econographTextViewPage"));
    setProperty("econographTextView", true);
    setProperty("econographTextNode", nodeId_);
    setProperty("econographTextPort", port_);
    setProperty("econographTextTitle", title_);
    setProperty("econographTextWrap", wrap_);
    if (source_) setProperty("econographCanvas", QVariant::fromValue<QObject*>(source_));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto* header = new QHBoxLayout;
    heading_ = new QLabel(title_, this);
    heading_->setObjectName(QStringLiteral("econographTextHeading"));
    QFont headingFont = heading_->font();
    headingFont.setBold(true);
    heading_->setFont(headingFont);
    heading_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    header->addWidget(heading_, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("econographTextStatus"));
    status_->setStyleSheet(
        econograph::theme::statusLabelStyle(status_->palette()));
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status_->setMinimumWidth(90);
    status_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    header->addWidget(status_);
    layout->addLayout(header);

    text_ = new QPlainTextEdit(this);
    text_->setObjectName(QStringLiteral("econographTextView"));
    text_->setReadOnly(true);
    text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text_->setLineWrapMode(wrap_ ? QPlainTextEdit::WidgetWidth
                                 : QPlainTextEdit::NoWrap);
    text_->setStyleSheet(
        econograph::theme::graphLogStyle(text_->palette()));
    layout->addWidget(text_, 1);

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::CoarseTimer);
    connect(timer_, &QTimer::timeout, this, [this]() {
        if (runtime_) runtime_->refreshNow();
        updateStatus();
    });
    g_liveTextViews.append(this);

    runtime_ = source_ ? source_->liveRuntime() : nullptr;
    if (runtime_) {
        connect(runtime_, &ModelRuntime::published, this,
                [this](quint64 version) {
                    if (version <= lastVersion_) return;
                    lastVersion_ = version;
                    applyText();
                    updateStatus();
                });
        connect(runtime_, &ModelRuntime::stateChanged, this,
                [this]() { updateStatus(); });
        connect(runtime_, &QObject::destroyed, this, [this]() {
            runtime_ = nullptr;
            updateStatus();
        });
    }
    if (source_) {
        connect(source_, &QObject::destroyed, this, [this]() {
            source_ = nullptr;
            setProperty("econographCanvas", QVariant());
            updateStatus();
        });
        connect(source_, &GraphCanvas::outputMaterialized, this,
                [this](int nodeId, int port) {
                    if (nodeId != nodeId_ || port != port_) return;
                    applyText();
                    updateStatus();
                });
        connect(source_, &GraphCanvas::appearanceChanged, this,
                [this]() { applyAppearance(); });
    }

    applyRefreshInterval(LiveGraphView::refreshInterval());
    lastVersion_ = runtime_ ? runtime_->version() : 0;
    applyAppearance();
    applyText();
    updateStatus();
}

void LiveTextView::applyRefreshInterval(int milliseconds) {
    refreshIntervalMs_ = std::max(0, milliseconds);
    if (timer_) {
        if (refreshIntervalMs_ > 0) timer_->start(refreshIntervalMs_);
        else timer_->stop();
    }
    updateStatus();
}

void LiveTextView::refreshAppearance() {
    applyAppearance();
}

void LiveTextView::applyAppearance() {
    if (!text_ || applyingAppearance_) return;
    applyingAppearance_ = true;
    Graph* graph = source_ ? source_->graph() : nullptr;
    const QJsonObject projectStyle = graph
        ? graph->style.value(QStringLiteral("text")).toObject()
        : QJsonObject{};
    const QJsonObject style =
        econograph::theme::mergedAppearance("text", projectStyle);
    const QPalette pal = text_->palette();
    const QColor background = graphTextColor(
        graph, "background", econograph::theme::logBackground(pal));
    const QColor foreground = graphTextColor(
        graph, "text", econograph::theme::logText(pal));
    const QColor headingColor = graphTextColor(
        graph, "heading", econograph::theme::headerText(pal));

    const QFont fixedFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QString family = style.value(QStringLiteral("fontFamily"))
                         .toString(fixedFont.family());
    if (family.isEmpty()) family = fixedFont.family();
    int pointSize = style.value(QStringLiteral("fontSize")).toInt(0);
    if (pointSize <= 0) {
        pointSize = fixedFont.pointSize() > 0 ? fixedFont.pointSize() : 10;
    }
    QFont font(family);
    font.setStyleHint(QFont::Monospace);
    font.setPointSize(pointSize);
    text_->setFont(font);
    text_->setStyleSheet(
        QStringLiteral("QPlainTextEdit { background: %1; color: %2; border: none; }")
            .arg(cssColor(background), cssColor(foreground)));
    if (heading_) {
        heading_->setStyleSheet(
            QStringLiteral("QLabel { color: %1; }").arg(cssColor(headingColor)));
    }
    setStyleSheet(
        QStringLiteral("#econographTextViewPage { background-color: %1; }")
            .arg(cssColor(background)));
    updateStatus();
    applyingAppearance_ = false;
}

void LiveTextView::applyStatusStyle(bool error) {
    if (!status_) return;
    Graph* graph = source_ ? source_->graph() : nullptr;
    const QColor custom = graphTextColor(graph, "status", QColor());
    if (custom.isValid()) {
        status_->setStyleSheet(
            QStringLiteral("QLabel { color: %1; }").arg(cssColor(custom)));
    } else {
        status_->setStyleSheet(
            econograph::theme::statusLabelStyle(status_->palette(), error));
    }
}

void LiveTextView::applyText() {
    if (!text_) return;
    if (!source_) {
        text_->setPlainText(QStringLiteral("Source project closed"));
        return;
    }
    Graph* graph = source_->graph();
    Node* node = graph ? graph->find(nodeId_) : nullptr;
    if (!node || port_ < 0 || port_ >= (int)node->outputs.size()) {
        text_->setPlainText(QStringLiteral("No text output in the last run"));
        return;
    }
    const PortValue& value = node->outputs[port_];
    if (!value.hasValue) {
        text_->setPlainText(QStringLiteral("No text output in the last run"));
        return;
    }
    if (!value.materialized) {
        source_->ensureOutputMaterialized(nodeId_, port_);
        text_->setPlainText(QStringLiteral("Loading output\u2026"));
        return;
    }
    if (value.kind != PortKind::Text) {
        text_->setPlainText(QStringLiteral("Output is not Text"));
        return;
    }
    text_->setPlainText(value.text);
}

void LiveTextView::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event && event->type() == QEvent::PaletteChange) {
        applyAppearance();
        updateStatus();
    }
}

void LiveTextView::updateStatus() {
    if (!status_) return;
    if (!runtime_ || !source_) {
        status_->setText(QStringLiteral("Source closed"));
        applyStatusStyle(true);
        return;
    }
    QString state;
    if (!runtime_->lastError().isEmpty()) {
        state = QStringLiteral("Error \u00b7 %1").arg(runtime_->lastError());
    } else if (runtime_->isRunning()) {
        state = QStringLiteral("Refreshing\u2026");
    } else if (runtime_->hasPublished()) {
        state = QStringLiteral("v%1 \u00b7 %2")
                    .arg(lastVersion_ <= 0 ? runtime_->version() : lastVersion_)
                    .arg(runtime_->updatedAt().toString(
                        QStringLiteral("HH:mm:ss")));
    } else {
        state = QStringLiteral("Snapshot");
    }
    if (refreshIntervalMs_ > 0)
        state = QStringLiteral("Live %1s \u00b7 %2")
                    .arg(refreshIntervalMs_ / 1000).arg(state);
    else
        state = QStringLiteral("Off \u00b7 %1").arg(state);
    status_->setText(state);
    status_->setToolTip(state);
    applyStatusStyle(!runtime_->lastError().isEmpty());
}

QWidget* createLiveDataFrameView(GraphCanvas* source, int nodeId, int port,
                                 const QString& title, bool chart,
                                 int maxRows) {
    return new LiveDataFrameView(source, nodeId, port, title, chart, nullptr,
                                 maxRows);
}

LiveDataFrameView::LiveDataFrameView(GraphCanvas* source, int nodeId, int port,
                                     const QString& title, bool chart,
                                     QWidget* parent, int maxRows)
    : QWidget(parent), source_(source), nodeId_(nodeId), port_(port),
      title_(title), chartMode_(chart),
      maxRows_(maxRows > 0 ? maxRows : kMaxViewRows) {
    setProperty("econographDataFrameView", true);
    setProperty("econographDataFrameNode", nodeId_);
    setProperty("econographDataFramePort", port_);
    setProperty("econographDataFrameChart", chartMode_);
    setProperty("econographDataFrameMaxRows", maxRows_);
    if (source_) setProperty("econographCanvas", QVariant::fromValue<QObject*>(source_));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto* header = new QHBoxLayout;
    heading_ = new QLabel(title_, this);
    heading_->setObjectName(QStringLiteral("econographLiveHeading"));
    QFont headingFont = heading_->font();
    headingFont.setBold(true);
    heading_->setFont(headingFont);
    heading_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    header->addWidget(heading_, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("econographLiveStatus"));
    status_->setStyleSheet(
        econograph::theme::statusLabelStyle(status_->palette()));
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status_->setMinimumWidth(90);
    header->addWidget(status_);

#if !defined(Q_OS_WASM)
    auto* exportButton = new QPushButton(QStringLiteral("Export"), this);
    exportButton->setObjectName(QStringLiteral("econographDataFrameExport"));
    exportButton->setToolTip(
        QStringLiteral("Export all DataFrames through qnesto-daemon"));
    exportButton->setAccessibleName(QStringLiteral("Export data"));
    header->addWidget(exportButton);
    connect(exportButton, &QPushButton::clicked, this,
            [this]() { exportAllDataViaDaemon(); });
#endif
    layout->addLayout(header);

    if (chartMode_) {
        chart_ = new DataChartView(this);
        layout->addWidget(chart_, 1);
    } else {
        model_ = new DataFrameTableModel(this);
        table_ = new QTableView(this);
        table_->setObjectName(QStringLiteral("econographDataFrameTable"));
        table_->setModel(model_);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->setAlternatingRowColors(true);
        table_->setSelectionBehavior(QAbstractItemView::SelectItems);
        table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        table_->verticalHeader()->setVisible(false);
        // Columns keep their content width. Stretching the last one made a
        // narrow trailing field look like the main column of the table.
        table_->horizontalHeader()->setStretchLastSection(false);
        layout->addWidget(table_, 1);
    }

    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("econographLiveNote"));
    note_->setStyleSheet(
        econograph::theme::statusLabelStyle(note_->palette()));
    layout->addWidget(note_);

    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::CoarseTimer);
    connect(timer_, &QTimer::timeout, this, [this]() {
        if (runtime_) runtime_->refreshNow();
        updateStatus();
    });
    g_liveDataFrameViews.append(this);

    runtime_ = source_ ? source_->liveRuntime() : nullptr;
    if (runtime_) {
        connect(runtime_, &ModelRuntime::published, this,
                [this](quint64 version) {
                    if (version <= lastVersion_) return;
                    lastVersion_ = version;
                    applyFrame();
                    updateStatus();
                });
        connect(runtime_, &ModelRuntime::stateChanged, this,
                [this]() { updateStatus(); });
        connect(runtime_, &QObject::destroyed, this, [this]() {
            runtime_ = nullptr;
            updateStatus();
        });
    }
    if (source_) {
        connect(source_, &QObject::destroyed, this, [this]() {
            source_ = nullptr;
            setProperty("econographCanvas", QVariant());
            updateStatus();
        });
        connect(source_, &GraphCanvas::outputMaterialized, this,
                [this](int nodeId, int port) {
                    if (nodeId != nodeId_ || port != port_) return;
                    applyFrame();
                    updateStatus();
                });
    }

    applyRefreshInterval(LiveGraphView::refreshInterval());
    applyFrame();
    lastVersion_ = runtime_ ? runtime_->version() : 0;
    updateStatus();
}

void LiveDataFrameView::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event && event->type() == QEvent::PaletteChange) {
        if (note_)
            note_->setStyleSheet(
                econograph::theme::statusLabelStyle(note_->palette()));
        updateStatus();
    }
}

void LiveDataFrameView::exportAllDataViaDaemon() {
#if !defined(Q_OS_WASM)
    if (!source_) return;
    const QString project = source_->projectPath();
    if (project.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Export failed"),
            QStringLiteral("Save the project before exporting through the daemon."));
        return;
    }
    const QString daemon = findDaemonExecutable(project);
    if (daemon.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("Export failed"),
            QStringLiteral("qnesto-daemon was not found. Set QNESTO_DAEMON."));
        return;
    }
    const QString directory = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Export all data"), QDir::homePath());
    if (directory.isEmpty()) return;
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("QT_QPA_PLATFORM"),
                       QStringLiteral("offscreen"));
    process.setProcessEnvironment(environment);
    process.start(daemon, {QStringLiteral("run"), project,
                           QStringLiteral("--out"), directory,
                           QStringLiteral("--quiet")});
    if (!process.waitForStarted(10000)) {
        QMessageBox::warning(this, QStringLiteral("Export failed"),
                             process.errorString());
        return;
    }
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished(2000);
        QMessageBox::warning(this, QStringLiteral("Export failed"),
                             QStringLiteral("The daemon timed out."));
        return;
    }
    const QString stdoutText =
        QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
    const QString stderrText =
        QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
    const QString results =
        QDir(directory).filePath(QStringLiteral("results.json"));
    const bool wroteResults =
        QFileInfo(results).isFile() && QFileInfo(results).size() > 0;
    if (!wroteResults) {
        QString error = stderrText;
        if (error.isEmpty()) error = stdoutText;
        if (error.isEmpty())
            error = QStringLiteral("The daemon could not export the data.");
        QMessageBox::warning(this, QStringLiteral("Export failed"), error);
        return;
    }
    const int csvCount =
        QDir(directory).entryList({QStringLiteral("*.csv")}, QDir::Files).size();
    QString summary =
        QStringLiteral("Exported %1 DataFrame files and results.json to %2.")
            .arg(csvCount)
            .arg(directory);
    if (process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0) {
        summary += QStringLiteral("\n\nSome nodes reported errors; see results.json.");
        QMessageBox::warning(this, QStringLiteral("Export all data"), summary);
    } else {
        QMessageBox::information(this, QStringLiteral("Export all data"),
                                 summary);
    }
#endif
}

void LiveDataFrameView::applyFrame() {
    if (!source_) {
        if (model_) model_->clear();
        if (chart_) chart_->setData(title_, {}, {});
        note_->setText(QStringLiteral("Source project closed"));
        return;
    }
    Graph* graph = source_->graph();
    Node* node = graph ? graph->find(nodeId_) : nullptr;
    const PortValue* value = nullptr;
    if (node && port_ >= 0 && port_ < (int)node->outputs.size())
        value = &node->outputs[port_];
    if (value && value->hasValue && !value->materialized) {
        if (model_) model_->clear();
        if (chart_) chart_->setData(title_, {}, {});
        heading_->setText(title_);
        appliedColumns_.clear();
        note_->setText(QStringLiteral("Loading output\u2026"));
        source_->ensureOutputMaterialized(nodeId_, port_);
        return;
    }
    if (!value || !value->hasValue ||
        value->kind != PortKind::DataFrame) {
        if (model_) model_->clear();
        if (chart_) chart_->setData(title_, {}, {});
        heading_->setText(title_);
        appliedColumns_.clear();
        note_->setText(QStringLiteral("No DataFrame output in the last run"));
        return;
    }

    QStringList columns;
    const QVector<QStringList> rows =
        dataFrameTable(*value, &columns, maxRows_);
    const int totalRows = std::max(
        value->rich.value(QStringLiteral("n")).toInt(),
        (int)rows.size());
    heading_->setText(QStringLiteral("%1  \u00b7  DataFrame %2 \u00d7 %3")
                          .arg(title_).arg(totalRows).arg(columns.size()));

    if (model_) model_->setFrame(*value, maxRows_);
    if (chart_)
        chart_->setData(QStringLiteral("%1  \u00b7  DataFrame %2 \u00d7 %3")
                            .arg(title_).arg(totalRows).arg(columns.size()),
                        columns, rows);
    if (table_ && columns != appliedColumns_) {
        table_->resizeColumnsToContents();
        for (int column = 0; column < columns.size(); ++column)
            table_->setColumnWidth(column,
                                   std::min(table_->columnWidth(column), 320));
        appliedColumns_ = columns;
    }

    if (totalRows > rows.size())
        note_->setText(QStringLiteral("Showing the first %1 of %2 rows")
                           .arg(rows.size()).arg(totalRows));
    else
        note_->setText(QStringLiteral("Projection of the current model output"));
}

void LiveDataFrameView::updateStatus() {
    if (!runtime_ || !source_) {
        status_->setText(QStringLiteral("Source closed"));
        status_->setStyleSheet(
            econograph::theme::statusLabelStyle(status_->palette(), true));
        return;
    }
    QString state;
    if (!runtime_->lastError().isEmpty()) {
        state = QStringLiteral("Error \u00b7 %1").arg(runtime_->lastError());
    } else if (runtime_->isRunning()) {
        state = QStringLiteral("Refreshing\u2026");
    } else if (runtime_->hasPublished()) {
        state = QStringLiteral("v%1 \u00b7 %2")
                    .arg(lastVersion_ <= 0 ? runtime_->version() : lastVersion_)
                    .arg(runtime_->updatedAt().toString(
                        QStringLiteral("HH:mm:ss")));
    } else {
        state = QStringLiteral("Snapshot");
    }
    if (refreshIntervalMs_ > 0)
        state = QStringLiteral("Live %1s \u00b7 %2")
                    .arg(refreshIntervalMs_ / 1000).arg(state);
    else
        state = QStringLiteral("Off \u00b7 %1").arg(state);
    status_->setText(state);
    status_->setToolTip(state);
    status_->setStyleSheet(econograph::theme::statusLabelStyle(
        status_->palette(), !runtime_->lastError().isEmpty()));
}

void LiveDataFrameView::applyRefreshInterval(int milliseconds) {
    refreshIntervalMs_ = std::max(0, milliseconds);
    if (timer_) {
        if (refreshIntervalMs_ > 0) timer_->start(refreshIntervalMs_);
        else timer_->stop();
    }
    updateStatus();
}

void applyLivePanelRefreshPolicy(int milliseconds) {
    for (int i = g_liveDataFrameViews.size() - 1; i >= 0; --i) {
        LiveDataFrameView* view = g_liveDataFrameViews.at(i);
        if (!view) g_liveDataFrameViews.removeAt(i);
        else view->applyRefreshInterval(milliseconds);
    }
    for (int i = g_liveTextViews.size() - 1; i >= 0; --i) {
        LiveTextView* view = g_liveTextViews.at(i);
        if (!view) g_liveTextViews.removeAt(i);
        else view->applyRefreshInterval(milliseconds);
    }
}

} // namespace econograph
