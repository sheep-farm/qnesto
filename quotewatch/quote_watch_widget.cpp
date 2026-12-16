// SPDX-License-Identifier: LGPL-3.0-or-later
#include "quote_watch_widget.h"

#include "chart_view.h"
#include "comparison_chart.h"
#include "quote_service.h"
#include "ticker_dialog.h"
#include "ticker_model.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QFrame>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace {
class TickerFilterProxy : public QSortFilterProxyModel {
public:
    explicit TickerFilterProxy(QObject* parent = nullptr)
        : QSortFilterProxyModel(parent)
    {
        setDynamicSortFilter(true);
    }

    void setNeedle(const QString& needle)
    {
        beginFilterChange();
        needle_ = needle.trimmed();
        endFilterChange();
    }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override
    {
        if (needle_.isEmpty()) return true;
        const auto* model = qobject_cast<const TickerTableModel*>(sourceModel());
        if (!model) return true;
        const auto* row = model->rowAt(sourceRow);
        if (!row) return false;
        Q_UNUSED(sourceParent);
        return row->ticker.symbol.contains(needle_, Qt::CaseInsensitive) ||
               row->ticker.name.contains(needle_, Qt::CaseInsensitive) ||
               row->quote.name.contains(needle_, Qt::CaseInsensitive) ||
               row->ticker.note.contains(needle_, Qt::CaseInsensitive);
    }

private:
    QString needle_;
};

QString formatVolume(double volume)
{
    if (!(volume > 0.0)) return QStringLiteral("\u2014");
    if (volume >= 1e9) return QStringLiteral("%1B").arg(volume / 1e9, 0, 'f', 2);
    if (volume >= 1e6) return QStringLiteral("%1M").arg(volume / 1e6, 0, 'f', 2);
    if (volume >= 1e3) return QStringLiteral("%1K").arg(volume / 1e3, 0, 'f', 2);
    return QString::number(volume, 'f', 0);
}

QString rangeTitle(const QString& range)
{
    if (range == QLatin1String("1d")) return QStringLiteral("1D");
    if (range == QLatin1String("5d")) return QStringLiteral("5D");
    if (range == QLatin1String("1m")) return QStringLiteral("1M");
    if (range == QLatin1String("6m")) return QStringLiteral("6M");
    if (range == QLatin1String("1y")) return QStringLiteral("1Y");
    if (range == QLatin1String("5y")) return QStringLiteral("5Y");
    if (range == QLatin1String("all")) return QStringLiteral("All");
    return range.toUpper();
}
}

QuoteWatchWidget::QuoteWatchWidget(QuoteService* service, QWidget* parent)
    : QWidget(parent), service_(service)
{
    setObjectName(QStringLiteral("quoteWatchWidget"));
    setProperty("quoteWatchPage", true);
    setMinimumSize(880, 480);
    setAccessibleName(QStringLiteral("Quote Watch"));

    model_ = new TickerTableModel(this);
    auto* filter = new TickerFilterProxy(this);
    filter->setSourceModel(model_);
    filter->setSortRole(TickerTableModel::SortRole);
    filter->setSortCaseSensitivity(Qt::CaseInsensitive);
    proxy_ = filter;

    // Toolbar.
    addButton_ = new QPushButton(QStringLiteral("Add"), this);
    addButton_->setAccessibleName(QStringLiteral("Add ticker"));
    addButton_->setToolTip(QStringLiteral("Add ticker (Insert)"));
    editButton_ = new QPushButton(QStringLiteral("Edit"), this);
    editButton_->setAccessibleName(QStringLiteral("Edit ticker"));
    editButton_->setToolTip(QStringLiteral("Edit selected ticker (F2)"));
    deleteButton_ = new QPushButton(QStringLiteral("Delete"), this);
    deleteButton_->setAccessibleName(QStringLiteral("Delete ticker"));
    deleteButton_->setToolTip(QStringLiteral("Delete selected ticker (Delete)"));
    refreshButton_ = new QPushButton(QStringLiteral("Refresh"), this);
    refreshButton_->setAccessibleName(QStringLiteral("Refresh quotes"));
    refreshButton_->setToolTip(QStringLiteral("Refresh quotes and history now"));

    rangeBox_ = new QComboBox(this);
    rangeBox_->setAccessibleName(QStringLiteral("Chart range"));
    rangeBox_->setToolTip(QStringLiteral("Chart range"));
    for (const QString& range : chartRanges())
        rangeBox_->addItem(rangeTitle(range), range);
    rangeBox_->setCurrentIndex(rangeBox_->findData(QStringLiteral("1y")));

    modeBox_ = new QComboBox(this);
    modeBox_->setAccessibleName(QStringLiteral("Chart style"));
    modeBox_->setToolTip(QStringLiteral("Chart style"));
    modeBox_->addItem(QStringLiteral("Candles"), int(ChartView::Mode::Candles));
    modeBox_->addItem(QStringLiteral("Line"), int(ChartView::Mode::Line));

    adjustedCheck_ = new QCheckBox(QStringLiteral("Adj"), this);
    adjustedCheck_->setToolTip(QStringLiteral("Use adjusted close / corporate-action adjusted prices"));
    adjustedCheck_->setAccessibleName(QStringLiteral("Adjusted prices"));
    logCheck_ = new QCheckBox(QStringLiteral("Log"), this);
    logCheck_->setToolTip(QStringLiteral("Logarithmic price axis"));
    logCheck_->setAccessibleName(QStringLiteral("Logarithmic price axis"));

    optionsButton_ = new QToolButton(this);
    optionsButton_->setText(QStringLiteral("Data"));
    optionsButton_->setPopupMode(QToolButton::InstantPopup);
    optionsButton_->setAccessibleName(QStringLiteral("Data and settings menu"));
    auto* dataMenu = new QMenu(this);
    QAction* importAction = dataMenu->addAction(QStringLiteral("Import candles (CSV)\u2026"));
    QAction* exportAction = dataMenu->addAction(QStringLiteral("Export current range (CSV)\u2026"));
    QAction* panelAction = dataMenu->addAction(QStringLiteral("Export watchlist panel (CSV)\u2026"));
    QAction* tickerListAction = dataMenu->addAction(QStringLiteral("Import ticker list (CSV)\u2026"));
    dataMenu->addSeparator();
    QAction* qualityAction = dataMenu->addAction(QStringLiteral("Data quality report\u2026"));
    dataMenu->addSeparator();
    QAction* backupAction = dataMenu->addAction(QStringLiteral("Backup database\u2026"));
    QAction* settingsAction = dataMenu->addAction(QStringLiteral("Settings\u2026"));
    connect(importAction, &QAction::triggered, this, &QuoteWatchWidget::importCsv);
    connect(exportAction, &QAction::triggered, this, &QuoteWatchWidget::exportCsv);
    connect(panelAction, &QAction::triggered, this, &QuoteWatchWidget::exportPanelCsv);
    connect(tickerListAction, &QAction::triggered, this, &QuoteWatchWidget::importTickerList);
    connect(qualityAction, &QAction::triggered, this, &QuoteWatchWidget::showQualityReport);
    connect(backupAction, &QAction::triggered, this, &QuoteWatchWidget::backupDatabase);
    connect(settingsAction, &QAction::triggered, this, &QuoteWatchWidget::openSettings);
    optionsButton_->setMenu(dataMenu);

    searchEdit_ = new QLineEdit(this);
    searchEdit_->setPlaceholderText(QStringLiteral("Search tickers\u2026"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setAccessibleName(QStringLiteral("Search tickers"));
    searchEdit_->setMaximumWidth(220);

    auto* toolbar = new QHBoxLayout;
    toolbar->setSpacing(6);
    toolbar->addWidget(addButton_);
    toolbar->addWidget(editButton_);
    toolbar->addWidget(deleteButton_);
    toolbar->addSpacing(8);
    toolbar->addWidget(refreshButton_);
    auto* hayashiButton = new QPushButton(QStringLiteral("Hayashi"), this);
    hayashiButton->setToolTip(QStringLiteral("Open the Hayashi script tab (Ctrl+Shift+H)"));
    hayashiButton->setAccessibleName(QStringLiteral("Open Hayashi tab"));
    connect(hayashiButton, &QPushButton::clicked, this, &QuoteWatchWidget::hayashiRequested);
    toolbar->addWidget(hayashiButton);
    toolbar->addSpacing(12);
    toolbar->addWidget(new QLabel(QStringLiteral("Range:"), this));
    toolbar->addWidget(rangeBox_);
    toolbar->addWidget(new QLabel(QStringLiteral("Style:"), this));
    toolbar->addWidget(modeBox_);
    toolbar->addSpacing(6);
    toolbar->addWidget(adjustedCheck_);
    toolbar->addWidget(logCheck_);
    toolbar->addStretch(1);
    toolbar->addWidget(optionsButton_);
    toolbar->addWidget(searchEdit_);

    // Watchlist table.
    table_ = new QTableView(this);
    table_->setModel(proxy_);
    table_->setSortingEnabled(true);
    table_->sortByColumn(TickerTableModel::SymbolColumn, Qt::AscendingOrder);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setToolTip(QStringLiteral("Ctrl+Click selects multiple tickers to compare in the chart"));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setAlternatingRowColors(true);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    table_->verticalHeader()->setVisible(false);
    table_->verticalHeader()->setDefaultSectionSize(24);
    table_->horizontalHeader()->setStretchLastSection(false);
    table_->horizontalHeader()->setSectionResizeMode(TickerTableModel::SymbolColumn,
                                                     QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(TickerTableModel::NameColumn,
                                                     QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(TickerTableModel::PriceColumn,
                                                     QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(TickerTableModel::ChangeColumn,
                                                     QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(TickerTableModel::PercentColumn,
                                                     QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(TickerTableModel::UpdatedColumn,
                                                     QHeaderView::ResizeToContents);
    table_->setAccessibleName(QStringLiteral("Ticker watchlist"));

    // Detail panel.
    auto* detail = new QWidget(this);
    auto* detailLayout = new QVBoxLayout(detail);
    detailLayout->setContentsMargins(10, 4, 4, 4);
    detailLayout->setSpacing(4);

    symbolLabel_ = new QLabel(QStringLiteral("No ticker selected"), detail);
    QFont symbolFont = symbolLabel_->font();
    symbolFont.setPointSize(symbolFont.pointSize() + 5);
    symbolFont.setBold(true);
    symbolLabel_->setFont(symbolFont);
    symbolLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    nameLabel_ = new QLabel(detail);
    QFont nameFont = nameLabel_->font();
    nameFont.setPointSize(nameFont.pointSize() + 1);
    nameLabel_->setFont(nameFont);
    nameLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    priceLabel_ = new QLabel(detail);
    QFont priceFont = priceLabel_->font();
    priceFont.setPointSize(priceFont.pointSize() + 5);
    priceFont.setBold(true);
    priceLabel_->setFont(priceFont);
    priceLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    changeLabel_ = new QLabel(detail);
    QFont changeFont = changeLabel_->font();
    changeFont.setPointSize(changeFont.pointSize() + 1);
    changeFont.setBold(true);
    changeLabel_->setFont(changeFont);
    changeLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* header = new QHBoxLayout;
    header->setSpacing(8);
    header->addWidget(symbolLabel_);
    header->addWidget(nameLabel_, 1);
    header->addStretch(0);
    header->addWidget(priceLabel_);
    header->addWidget(changeLabel_);

    metaLabel_ = new QLabel(detail);
    metaLabel_->setWordWrap(true);
    metaLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    metaLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));

    plotStack_ = new QStackedWidget(detail);
    chart_ = new ChartView(plotStack_);
    comparisonChart_ = new ComparisonChart(plotStack_);
    plotStack_->addWidget(chart_);
    plotStack_->addWidget(comparisonChart_);
    plotStack_->setCurrentWidget(chart_);

    comparisonPanel_ = new QFrame(detail);
    comparisonPanel_->setObjectName(QStringLiteral("comparisonSummaryPanel"));
    auto* summaryLayout = new QVBoxLayout(comparisonPanel_);
    summaryLayout->setContentsMargins(0, 2, 0, 0);
    summaryLayout->setSpacing(2);
    comparisonTitleLabel_ = new QLabel(comparisonPanel_);
    QFont titleFont = comparisonTitleLabel_->font();
    titleFont.setBold(true);
    comparisonTitleLabel_->setFont(titleFont);
    comparisonTable_ = new QTableWidget(comparisonPanel_);
    comparisonTable_->setObjectName(QStringLiteral("comparisonSummaryTable"));
    comparisonTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    comparisonTable_->setSelectionMode(QAbstractItemView::NoSelection);
    comparisonTable_->setFocusPolicy(Qt::NoFocus);
    comparisonTable_->setAlternatingRowColors(true);
    comparisonTable_->verticalHeader()->setVisible(false);
    comparisonTable_->verticalHeader()->setDefaultSectionSize(22);
    comparisonTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    comparisonTable_->setMaximumHeight(150);
    comparisonTable_->setAccessibleName(QStringLiteral("Comparison summary statistics"));
    summaryLayout->addWidget(comparisonTitleLabel_);
    summaryLayout->addWidget(comparisonTable_);
    comparisonPanel_->hide();

    qualityLabel_ = new QLabel(detail);
    qualityLabel_->setWordWrap(true);
    qualityLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    qualityLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    noteLabel_ = new QLabel(detail);
    noteLabel_->setWordWrap(true);
    noteLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    noteLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));

    detailLayout->addLayout(header);
    detailLayout->addWidget(metaLabel_);
    detailLayout->addWidget(plotStack_, 1);
    detailLayout->addWidget(comparisonPanel_);
    detailLayout->addWidget(qualityLabel_);
    detailLayout->addWidget(noteLabel_);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(table_);
    splitter->addWidget(detail);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({430, 570});
    splitter->setChildrenCollapsible(false);

    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("quoteWatchStatus"));
    statusLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    statusLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    if (service_ && !service_->databasePath().isEmpty())
        statusLabel_->setText(
            QStringLiteral("Database: %1").arg(service_->databasePath()));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 6);
    layout->setSpacing(8);
    layout->addLayout(toolbar);
    layout->addWidget(splitter, 1);
    layout->addWidget(statusLabel_);

    connect(addButton_, &QPushButton::clicked, this, &QuoteWatchWidget::addTicker);
    connect(editButton_, &QPushButton::clicked, this, &QuoteWatchWidget::editTicker);
    connect(deleteButton_, &QPushButton::clicked, this, &QuoteWatchWidget::deleteTicker);
    connect(refreshButton_, &QPushButton::clicked, this, &QuoteWatchWidget::refreshNow);
    connect(rangeBox_, &QComboBox::currentIndexChanged, this,
            &QuoteWatchWidget::rangeChanged);
    connect(modeBox_, &QComboBox::currentIndexChanged, this,
            &QuoteWatchWidget::modeChanged);
    connect(adjustedCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        chart_->setAdjusted(checked);
        if (comparisonActive_) refreshComparisonChart(false);
    });
    connect(logCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        chart_->setLogScale(checked);
        comparisonChart_->setLogScale(checked);
        if (comparisonActive_) updateDetailLabels();
    });
    connect(searchEdit_, &QLineEdit::textChanged, this,
            &QuoteWatchWidget::searchChanged);
    connect(table_, &QTableView::doubleClicked, this, [this](const QModelIndex&) {
        editTicker();
    });
    connect(table_, &QTableView::customContextMenuRequested, this,
            &QuoteWatchWidget::showContextMenu);
    if (table_->selectionModel()) {
        connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged,
                this, [this](const QItemSelection&, const QItemSelection&) {
                    onSelectionChanged();
                });
    }

    auto* addShortcut = new QShortcut(QKeySequence(Qt::Key_Insert), table_);
    addShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(addShortcut, &QShortcut::activated, this, &QuoteWatchWidget::addTicker);
    auto* editShortcut = new QShortcut(QKeySequence(Qt::Key_F2), table_);
    editShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(editShortcut, &QShortcut::activated, this, &QuoteWatchWidget::editTicker);
    auto* deleteShortcut = new QShortcut(QKeySequence(Qt::Key_Delete), table_);
    deleteShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, &QuoteWatchWidget::deleteTicker);

    if (service_) {
        connect(service_, &QuoteService::tickersChanged, this,
                &QuoteWatchWidget::reloadTable);
        connect(service_, &QuoteService::quotesUpdated, this,
                &QuoteWatchWidget::reloadTable);
        connect(service_, &QuoteService::chartUpdated, this,
                &QuoteWatchWidget::onChartUpdated);
        connect(service_, &QuoteService::statusChanged, this,
                &QuoteWatchWidget::onStatusChanged);
        connect(service_, &QuoteService::errorOccurred, this,
                &QuoteWatchWidget::onErrorOccurred);
    }
    reloadTable();
}

QList<int> QuoteWatchWidget::selectedTickerIds() const
{
    QList<int> ids;
    if (!table_ || !table_->selectionModel()) return ids;
    QModelIndexList rows = table_->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        const QModelIndex current = table_->selectionModel()->currentIndex();
        if (current.isValid()) rows.append(current);
    }
    std::sort(rows.begin(), rows.end(), [](const QModelIndex& a, const QModelIndex& b) {
        return a.row() < b.row();
    });
    for (const QModelIndex& index : rows) {
        const QModelIndex source = proxy_->mapToSource(index);
        const int id = model_->idAt(source.row());
        if (id >= 0 && !ids.contains(id)) ids.append(id);
    }
    return ids;
}

int QuoteWatchWidget::selectedTickerId() const
{
    const QList<int> ids = selectedTickerIds();
    return ids.size() == 1 ? ids.first() : -1;
}

bool QuoteWatchWidget::selectTickers(const QList<int>& tickerIds)
{
    if (!table_ || !table_->selectionModel()) return false;
    QItemSelection selection;
    QModelIndex first;
    for (int id : tickerIds) {
        const int sourceRow = model_->rowForId(id);
        if (sourceRow < 0) continue;
        const QModelIndex proxyIndex = proxy_->mapFromSource(model_->index(sourceRow, 0));
        if (!proxyIndex.isValid()) continue;
        selection.select(proxyIndex, proxyIndex);
        if (!first.isValid()) first = proxyIndex;
    }
    if (!first.isValid()) return false;
    table_->selectionModel()->select(
        selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    table_->selectionModel()->setCurrentIndex(first, QItemSelectionModel::NoUpdate);
    table_->scrollTo(first, QAbstractItemView::PositionAtCenter);
    return true;
}

bool QuoteWatchWidget::selectTicker(int tickerId)
{
    return selectTickers({tickerId});
}

void QuoteWatchWidget::reloadTable()
{
    if (!service_) return;
    const QList<int> keepIds = selectedTickerIds();
    suppressSelection_ = true;
    model_->setRows(service_->tickers(false, true), service_->latestQuotes());
    bool restored = false;
    if (!keepIds.isEmpty()) restored = selectTickers(keepIds);
    if (!restored && proxy_->rowCount() > 0)
        table_->selectRow(0);
    if (proxy_->rowCount() == 0)
        table_->clearSelection();
    suppressSelection_ = false;
    refreshSelection(false);
}

void QuoteWatchWidget::onSelectionChanged()
{
    if (suppressSelection_) return;
    refreshSelection(false);
}

void QuoteWatchWidget::refreshSelection(bool forceChart)
{
    const QList<int> ids = selectedTickerIds();
    if (ids.size() >= 2) {
        comparisonActive_ = true;
        plotStack_->setCurrentWidget(comparisonChart_);
        displayedTickerId_ = -1;
        displayedRange_ = currentRange_;
        QStringList symbols;
        for (int id : ids) {
            const auto ticker = service_ ? service_->ticker(id) : std::nullopt;
            if (ticker) symbols << ticker->symbol;
        }
        const QString key = symbols.join(QLatin1Char(',')) + QLatin1Char('|') +
                            currentRange_ + QLatin1Char('|') +
                            (adjustedCheck_->isChecked() ? QStringLiteral("adj")
                                                         : QStringLiteral("raw"));
        updateDetailLabels();
        if (forceChart || key != displayedComparisonKey_) {
            displayedComparisonKey_ = key;
            refreshComparisonChart(true);
        }
        updateActions();
        return;
    }
    comparisonActive_ = false;
    displayedComparisonKey_.clear();
    plotStack_->setCurrentWidget(chart_);
    const int id = ids.size() == 1 ? ids.first() : -1;
    updateDetailLabels();
    if (forceChart || id != displayedTickerId_ || currentRange_ != displayedRange_) {
        displayedTickerId_ = id;
        displayedRange_ = currentRange_;
        loadChartForSelection();
    }
    updateActions();
}

void QuoteWatchWidget::refreshComparisonChart(bool allowRequest)
{
    if (!service_ || !comparisonActive_) return;
    const QList<int> ids = selectedTickerIds();
    QStringList symbols;
    for (int id : ids) {
        const auto ticker = service_->ticker(id);
        if (!ticker) continue;
        symbols << ticker->symbol;
        if (allowRequest && ticker->enabled &&
            service_->candles(id, currentRange_).isEmpty())
            service_->requestChart(id, currentRange_);
    }
    qint64 start = 0;
    qint64 end = 0;
    const QVector<ComparisonSeries> series =
        service_->comparisonSeries(symbols, currentRange_,
                                   adjustedCheck_->isChecked(), &start, &end);
    comparisonStart_ = start;
    comparisonEnd_ = end;
    comparisonSeriesCount_ = series.size();
    comparisonChart_->setLogScale(logCheck_->isChecked());
    comparisonChart_->setSeries(series, start, end);

    comparisonTable_->clearContents();
    comparisonTable_->setRowCount(0);
    if (!series.isEmpty()) {
        QString benchmark;
        const QVector<ComparisonStats> stats =
            service_->comparisonStats(symbols, currentRange_,
                                      adjustedCheck_->isChecked(), &benchmark);
        comparisonTitleLabel_->setText(
            QStringLiteral("Comparison summary \u00b7 Index base 100 at %1 \u00b7 %2 ticker(s) \u00b7 %3")
                .arg(QDateTime::fromSecsSinceEpoch(start)
                         .toString(QStringLiteral("yyyy-MM-dd")))
                .arg(stats.size())
                .arg(adjustedCheck_->isChecked() ? QStringLiteral("adjusted close")
                                                 : QStringLiteral("raw close")));
        comparisonTable_->setColumnCount(6);
        comparisonTable_->setHorizontalHeaderLabels(
            {QStringLiteral("Ticker"), QStringLiteral("Return"),
             QStringLiteral("Vol (ann.)"), QStringLiteral("Max DD"),
             QStringLiteral("\u03b2 vs %1").arg(benchmark),
             QStringLiteral("\u03c1 vs %1").arg(benchmark)});
        comparisonTable_->setRowCount(stats.size());
        for (int row = 0; row < stats.size(); ++row) {
            const ComparisonStats& stat = stats.at(row);
            auto* tickerItem = new QTableWidgetItem(stat.symbol);
            tickerItem->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            comparisonTable_->setItem(row, 0, tickerItem);

            auto* returnItem = new QTableWidgetItem(
                QStringLiteral("%1%2%")
                    .arg(stat.totalReturnPct > 0.0 ? QStringLiteral("+") : QString(),
                         QString::number(stat.totalReturnPct, 'f', 2)));
            returnItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            if (stat.totalReturnPct > 0.0)
                returnItem->setForeground(QColor(QStringLiteral("#2e9e6b")));
            else if (stat.totalReturnPct < 0.0)
                returnItem->setForeground(QColor(QStringLiteral("#e05252")));
            comparisonTable_->setItem(row, 1, returnItem);

            auto* volItem = new QTableWidgetItem(
                QStringLiteral("%1%").arg(stat.annualizedVolPct, 0, 'f', 1));
            volItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            comparisonTable_->setItem(row, 2, volItem);

            auto* ddItem = new QTableWidgetItem(
                QStringLiteral("%1%").arg(stat.maxDrawdownPct, 0, 'f', 1));
            ddItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            if (stat.maxDrawdownPct < 0.0)
                ddItem->setForeground(QColor(QStringLiteral("#e05252")));
            comparisonTable_->setItem(row, 3, ddItem);

            const bool showBeta = stat.hasBeta && stat.symbol != benchmark;
            auto* betaItem = new QTableWidgetItem(
                showBeta ? QString::number(stat.beta, 'f', 2)
                         : QStringLiteral("\u2014"));
            betaItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            comparisonTable_->setItem(row, 4, betaItem);

            auto* corrItem = new QTableWidgetItem(
                showBeta ? QString::number(stat.correlation, 'f', 2)
                         : QStringLiteral("\u2014"));
            corrItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            comparisonTable_->setItem(row, 5, corrItem);
        }
        comparisonTable_->setFixedHeight(
            26 + comparisonTable_->horizontalHeader()->height() +
            qMin(stats.size(), 5) * 22 + 4);
    }
    updateDetailLabels();
}

void QuoteWatchWidget::updateDetailLabels()
{
    if (comparisonPanel_) comparisonPanel_->hide();
    if (qualityLabel_) qualityLabel_->show();
    const QList<int> selectedIds = selectedTickerIds();
    if (selectedIds.size() >= 2 && service_) {
        QStringList symbols;
        for (int tickerId : selectedIds) {
            const auto ticker = service_->ticker(tickerId);
            if (ticker) symbols << ticker->symbol;
        }
        symbolLabel_->setText(
            QStringLiteral("%1 tickers selected").arg(selectedIds.size()));
        const QString joined = symbols.join(QStringLiteral(", "));
        nameLabel_->setText(joined);
        nameLabel_->setToolTip(joined);
        priceLabel_->clear();
        changeLabel_->clear();
        changeLabel_->setStyleSheet(QString());
        if (comparisonSeriesCount_ > 0 && comparisonStart_ > 0) {
            metaLabel_->setText(
                QStringLiteral("%1 series \u00b7 Index base 100 at %2 \u00b7 %3 \u00b7 %4")
                    .arg(comparisonSeriesCount_)
                    .arg(QDateTime::fromSecsSinceEpoch(comparisonStart_)
                             .toString(QStringLiteral("yyyy-MM-dd")))
                    .arg(adjustedCheck_->isChecked() ? QStringLiteral("adjusted close")
                                                     : QStringLiteral("raw close"),
                         logCheck_->isChecked() ? QStringLiteral("log scale")
                                                : QStringLiteral("linear scale")));
            comparisonPanel_->show();
            qualityLabel_->hide();
        } else {
            metaLabel_->setText(QStringLiteral(
                "No overlapping daily candles for the selected tickers in this range."));
            qualityLabel_->clear();
            comparisonPanel_->hide();
            qualityLabel_->show();
        }
        noteLabel_->clear();
        return;
    }
    const int id = selectedTickerId();
    const int sourceRow = model_->rowForId(id);
    const TickerTableModel::Row* row =
        sourceRow >= 0 ? model_->rowAt(sourceRow) : nullptr;
    if (!service_ || !row) {
        symbolLabel_->setText(proxy_->rowCount() == 0
                                  ? QStringLiteral("Watchlist is empty")
                                  : QStringLiteral("No ticker selected"));
        nameLabel_->clear();
        priceLabel_->clear();
        changeLabel_->clear();
        changeLabel_->setStyleSheet(QString());
        metaLabel_->setText(proxy_->rowCount() == 0
                                ? QStringLiteral("Use Add to track your first ticker.")
                                : QString());
        noteLabel_->clear();
        qualityLabel_->clear();
        return;
    }

    const Ticker& ticker = row->ticker;
    const Quote& quote = row->quote;
    symbolLabel_->setText(ticker.symbol);
    const QString displayName =
        ticker.name.isEmpty() ? quote.name : ticker.name;
    nameLabel_->setText(displayName);
    if (row->hasQuote) {
        priceLabel_->setText(formatPrice(quote.price));
        const QString sign = quote.change > 0 ? QStringLiteral("+") : QString();
        changeLabel_->setText(
            QStringLiteral("%1%2 (%3%4%)")
                .arg(sign, formatPrice(quote.change), sign,
                     QString::number(quote.percent, 'f', 2)));
        if (quote.change > 0.0)
            changeLabel_->setStyleSheet(QStringLiteral("color: #2e9e6b;"));
        else if (quote.change < 0.0)
            changeLabel_->setStyleSheet(QStringLiteral("color: #e05252;"));
        else
            changeLabel_->setStyleSheet(QString());
    } else {
        priceLabel_->setText(QStringLiteral("\u2014"));
        changeLabel_->setText(ticker.enabled ? QStringLiteral("Waiting for quote\u2026")
                                             : QStringLiteral("Paused"));
        changeLabel_->setStyleSheet(QString());
    }

    QStringList meta;
    if (!ticker.enabled) meta << QStringLiteral("Paused");
    if (row->hasQuote) {
        if (quote.dayLow > 0.0 && quote.dayHigh > 0.0) {
            meta << QStringLiteral("Day %1 \u2013 %2")
                        .arg(formatPrice(quote.dayLow), formatPrice(quote.dayHigh));
        }
        if (quote.volume > 0.0)
            meta << QStringLiteral("Vol %1").arg(formatVolume(quote.volume));
        QStringList tags;
        if (!quote.currency.isEmpty()) tags << quote.currency;
        if (!quote.state.isEmpty()) tags << quote.state;
        if (!tags.isEmpty()) meta << tags.join(QLatin1Char(' '));
        meta << QStringLiteral("Updated %1")
                    .arg(QDateTime::fromSecsSinceEpoch(quote.fetchedAt)
                             .toString(QStringLiteral("HH:mm:ss")));
    } else if (ticker.enabled) {
        meta << QStringLiteral("No quote yet");
    }
    metaLabel_->setText(meta.join(QStringLiteral("   \u00b7   ")));
    const DataQuality quality = service_->quality(id, currentRange_);
    if (quality.rows == 0) {
        qualityLabel_->setText(QStringLiteral("No stored candles for this range"));
    } else {
        QString text = QStringLiteral("%1 candles \u00b7 %2 \u2192 %3")
                           .arg(quality.rows)
                           .arg(QDateTime::fromSecsSinceEpoch(quality.firstTs)
                                    .toString(QStringLiteral("yyyy-MM-dd")))
                           .arg(QDateTime::fromSecsSinceEpoch(quality.lastTs)
                                    .toString(QStringLiteral("yyyy-MM-dd")));
        text += QStringLiteral(" \u00b7 adj %1/%2").arg(quality.adjRows).arg(quality.rows);
        if (quality.actions > 0)
            text += QStringLiteral(" \u00b7 %1 action(s)").arg(quality.actions);
        if (!quality.sources.isEmpty())
            text += QStringLiteral(" \u00b7 source: %1").arg(quality.sources.join(QLatin1Char('+')));
        if (quality.lastFetched > 0) {
            text += QStringLiteral(" \u00b7 fetched %1")
                        .arg(QDateTime::fromSecsSinceEpoch(quality.lastFetched)
                                 .toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        }
        qualityLabel_->setText(text);
    }
    noteLabel_->setText(ticker.note.isEmpty()
                            ? QString()
                            : QStringLiteral("Note: %1").arg(ticker.note));
}

void QuoteWatchWidget::loadChartForSelection(bool allowRequest)
{
    const int id = selectedTickerId();
    if (!service_ || id < 0) {
        chart_->setSymbol(QString());
        chart_->setCandles({}, currentRange_);
        chart_->setLoading(false);
        return;
    }
    const auto ticker = service_->ticker(id);
    if (!ticker) {
        chart_->setSymbol(QString());
        chart_->setCandles({}, currentRange_);
        chart_->setLoading(false);
        return;
    }
    chart_->setSymbol(ticker->symbol);
    const QVector<Candle> candles = service_->candles(id, currentRange_);
    chart_->setCandles(candles, currentRange_);
    if (candles.isEmpty() && ticker->enabled && allowRequest) {
        chart_->setLoading(true);
        service_->requestChart(id, currentRange_);
    } else {
        chart_->setLoading(false);
    }
}

void QuoteWatchWidget::updateActions()
{
    const bool singleSelection = selectedTickerId() >= 0;
    editButton_->setEnabled(singleSelection);
    deleteButton_->setEnabled(singleSelection);
    modeBox_->setEnabled(!comparisonActive_);
    refreshButton_->setEnabled(service_ && service_->isOpen());
}

void QuoteWatchWidget::onChartUpdated(int tickerId, const QString& range)
{
    if (range != currentRange_) return;
    if (comparisonActive_) {
        if (!selectedTickerIds().contains(tickerId)) return;
        refreshComparisonChart(false);
        return;
    }
    if (tickerId != selectedTickerId()) return;
    displayedTickerId_ = tickerId;
    displayedRange_ = range;
    loadChartForSelection(false);
    updateDetailLabels();
}

void QuoteWatchWidget::onStatusChanged(const QString& message)
{
    statusLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    statusLabel_->setText(message);
}

void QuoteWatchWidget::onErrorOccurred(const QString& message)
{
    chart_->setLoading(false);
    statusLabel_->setStyleSheet(QStringLiteral("color: #e05252;"));
    statusLabel_->setText(QStringLiteral("Error: %1").arg(message));
}

void QuoteWatchWidget::addTicker()
{
    if (!service_) return;
    TickerDialog dialog(this);
    dialog.setEditMode(false);
    if (dialog.exec() != QDialog::Accepted) return;
    QString error;
    const int id = service_->addTicker(dialog.symbol(), dialog.name(),
                                       dialog.note(), dialog.enabled(), &error);
    if (id < 0) {
        QMessageBox::warning(this, QStringLiteral("Add ticker"), error);
        return;
    }
    if (!selectTicker(id)) {
        searchEdit_->clear();
        selectTicker(id);
    }
    refreshSelection(true);
    table_->setFocus();
}

void QuoteWatchWidget::editTicker()
{
    if (!service_) return;
    const int id = selectedTickerId();
    if (id < 0) return;
    const auto existing = service_->ticker(id);
    if (!existing) return;
    TickerDialog dialog(this);
    dialog.setEditMode(true);
    dialog.setTicker(*existing);
    if (dialog.exec() != QDialog::Accepted) return;

    if (dialog.symbol().compare(existing->symbol, Qt::CaseInsensitive) != 0) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Change symbol"),
            QStringLiteral("Changing the symbol from %1 to %2 clears the stored "
                           "quotes and history for this ticker. Continue?")
                .arg(existing->symbol, dialog.symbol()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
    }
    Ticker updated = *existing;
    updated.symbol = dialog.symbol();
    updated.name = dialog.name();
    updated.note = dialog.note();
    updated.enabled = dialog.enabled();
    QString error;
    if (!service_->updateTicker(updated, &error)) {
        QMessageBox::warning(this, QStringLiteral("Edit ticker"), error);
        return;
    }
    displayedTickerId_ = -1;
    if (!selectTicker(id)) {
        searchEdit_->clear();
        selectTicker(id);
    }
    refreshSelection(true);
    table_->setFocus();
}

void QuoteWatchWidget::deleteTicker()
{
    if (!service_) return;
    const int id = selectedTickerId();
    if (id < 0) return;
    const auto existing = service_->ticker(id);
    if (!existing) return;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Delete ticker"),
        QStringLiteral("Delete %1? Its stored quotes and history will be removed.")
            .arg(existing->symbol),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) return;
    QString error;
    if (!service_->deleteTicker(id, &error)) {
        QMessageBox::warning(this, QStringLiteral("Delete ticker"), error);
        return;
    }
    table_->setFocus();
}

void QuoteWatchWidget::refreshNow()
{
    if (!service_) return;
    service_->refreshNow();
    const QList<int> ids = selectedTickerIds();
    for (int id : ids) {
        const auto ticker = service_->ticker(id);
        if (ticker && ticker->enabled) {
            if (ids.size() == 1) chart_->setLoading(true);
            service_->requestChart(id, currentRange_);
        }
    }
}

void QuoteWatchWidget::rangeChanged()
{
    const QString range = rangeBox_->currentData().toString();
    if (range.isEmpty() || range == currentRange_) return;
    currentRange_ = range;
    displayedRange_.clear();
    refreshSelection(true);
}

void QuoteWatchWidget::modeChanged()
{
    chart_->setMode(modeBox_->currentData().toInt() == int(ChartView::Mode::Line)
                        ? ChartView::Mode::Line
                        : ChartView::Mode::Candles);
}

void QuoteWatchWidget::searchChanged(const QString& text)
{
    auto* filter = static_cast<TickerFilterProxy*>(proxy_);
    filter->setNeedle(text);
    if (selectedTickerIds().isEmpty() && proxy_->rowCount() > 0)
        table_->selectRow(0);
    refreshSelection(false);
}

void QuoteWatchWidget::showContextMenu(const QPoint& pos)
{
    const QModelIndex index = table_->indexAt(pos);
    if (index.isValid() && !table_->selectionModel()->isSelected(index))
        table_->selectionModel()->setCurrentIndex(
            index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    QMenu menu(this);
    QAction* addAction = menu.addAction(QStringLiteral("Add ticker"));
    QAction* editAction = menu.addAction(QStringLiteral("Edit ticker"));
    QAction* deleteAction = menu.addAction(QStringLiteral("Delete ticker"));
    menu.addSeparator();
    QAction* refreshAction = menu.addAction(QStringLiteral("Refresh"));
    QAction* exportAction = menu.addAction(QStringLiteral("Export current range (CSV)\u2026"));
    QAction* importAction = menu.addAction(QStringLiteral("Import candles (CSV)\u2026"));
    QAction* backupAction = menu.addAction(QStringLiteral("Backup database\u2026"));
    QAction* settingsAction = menu.addAction(QStringLiteral("Settings\u2026"));
    const bool hasSelection = selectedTickerId() >= 0;
    editAction->setEnabled(hasSelection);
    deleteAction->setEnabled(hasSelection);
    exportAction->setEnabled(hasSelection);
    importAction->setEnabled(hasSelection);
    QAction* chosen = menu.exec(table_->viewport()->mapToGlobal(pos));
    if (chosen == addAction) addTicker();
    else if (chosen == editAction) editTicker();
    else if (chosen == deleteAction) deleteTicker();
    else if (chosen == refreshAction) refreshNow();
    else if (chosen == exportAction) exportCsv();
    else if (chosen == importAction) importCsv();
    else if (chosen == backupAction) backupDatabase();
    else if (chosen == settingsAction) openSettings();
}

void QuoteWatchWidget::exportCsv()
{
    if (!service_) return;
    const int id = selectedTickerId();
    if (id < 0) return;
    const auto ticker = service_->ticker(id);
    if (!ticker) return;
    const QString suggested = QDir::home().filePath(
        QStringLiteral("%1_%2.csv").arg(ticker->symbol, currentRange_));
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export candles"), suggested,
        QStringLiteral("CSV files (*.csv)"));
    if (path.isEmpty()) return;
    QString error;
    if (!service_->exportCandlesCsv(id, currentRange_, path, &error)) {
        QMessageBox::warning(this, QStringLiteral("Export CSV"), error);
        return;
    }
    QMessageBox::information(
        this, QStringLiteral("Export CSV"),
        QStringLiteral("Exported %1 %2 candles to\n%3")
            .arg(ticker->symbol, currentRange_, path));
}

void QuoteWatchWidget::importCsv()
{
    if (!service_) return;
    const int id = selectedTickerId();
    if (id < 0) {
        QMessageBox::information(
            this, QStringLiteral("Import CSV"),
            QStringLiteral("Select or add a ticker before importing candles."));
        return;
    }
    const auto ticker = service_->ticker(id);
    if (!ticker) return;
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import candles"),
        QDir::homePath(), QStringLiteral("CSV files (*.csv);;All files (*)"));
    if (path.isEmpty()) return;
    QString error;
    int imported = 0;
    int skipped = 0;
    if (!service_->importCandlesCsv(id, path, &imported, &skipped, &error)) {
        QMessageBox::warning(this, QStringLiteral("Import CSV"), error);
        return;
    }
    displayedTickerId_ = -1;
    refreshSelection(true);
    QMessageBox::information(
        this, QStringLiteral("Import CSV"),
        QStringLiteral("Imported %1 daily candles for %2 (%3 rows skipped).")
            .arg(imported)
            .arg(ticker->symbol)
            .arg(skipped));
}

void QuoteWatchWidget::backupDatabase()
{
    if (!service_) return;
    const QString suggested = QDir::home().filePath(
        QStringLiteral("quotewatch-%1.db")
            .arg(QDate::currentDate().toString(QStringLiteral("yyyyMMdd"))));
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Backup database"), suggested,
        QStringLiteral("SQLite database (*.db);;All files (*)"));
    if (path.isEmpty()) return;
    QString error;
    if (!service_->backupDatabase(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("Backup database"), error);
        return;
    }
    QMessageBox::information(
        this, QStringLiteral("Backup database"),
        QStringLiteral("Database backed up to\n%1").arg(path));
}

void QuoteWatchWidget::openSettings()
{
    if (!service_) return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Quote Watch Settings"));
    auto* pollSpin = new QSpinBox(&dialog);
    pollSpin->setRange(6, 3600);
    pollSpin->setSuffix(QStringLiteral(" s"));
    pollSpin->setValue(service_->pollIntervalSeconds());
    auto* retentionSpin = new QSpinBox(&dialog);
    retentionSpin->setRange(0, 3650);
    retentionSpin->setSuffix(QStringLiteral(" days"));
    retentionSpin->setSpecialValueText(QStringLiteral("Keep all"));
    retentionSpin->setValue(service_->quoteRetentionDays());

    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Quote poll interval:"), pollSpin);
    form->addRow(QStringLiteral("Keep quote snapshots for:"), retentionSpin);
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    service_->setPollIntervalSeconds(pollSpin->value());
    service_->setQuoteRetentionDays(retentionSpin->value());
    updateDetailLabels();
}


void QuoteWatchWidget::showQualityReport()
{
    if (!service_) return;
    const int id = selectedTickerId();
    if (id < 0) {
        QMessageBox::information(
            this, QStringLiteral("Data quality"),
            QStringLiteral("Select a ticker to inspect its data quality."));
        return;
    }
    const auto ticker = service_->ticker(id);
    if (!ticker) return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Data quality \u2014 %1").arg(ticker->symbol));
    dialog.resize(640, 440);
    auto* text = new QPlainTextEdit(&dialog);
    text->setReadOnly(true);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setPlainText(service_->qualityReport(id));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(text);
    layout->addWidget(buttons);
    dialog.exec();
}

void QuoteWatchWidget::exportPanelCsv()
{
    if (!service_) return;
    QDialog options(this);
    options.setWindowTitle(QStringLiteral("Export watchlist panel"));
    auto* fieldBox = new QComboBox(&options);
    fieldBox->addItem(QStringLiteral("Adjusted close"), true);
    fieldBox->addItem(QStringLiteral("Raw close"), false);
    auto* form = new QFormLayout;
    form->addRow(QStringLiteral("Price field:"), fieldBox);
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &options);
    connect(buttons, &QDialogButtonBox::accepted, &options, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &options, &QDialog::reject);
    auto* optionsLayout = new QVBoxLayout(&options);
    optionsLayout->addLayout(form);
    optionsLayout->addWidget(buttons);
    if (options.exec() != QDialog::Accepted) return;
    const bool adjusted = fieldBox->currentData().toBool();
    const QString suggested = QDir::home().filePath(
        adjusted ? QStringLiteral("quotewatch_panel_adjusted.csv")
                 : QStringLiteral("quotewatch_panel_close.csv"));
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Exported aligned panel"), suggested,
        QStringLiteral("CSV files (*.csv)"));
    if (path.isEmpty()) return;
    QString error;
    if (!service_->exportPanelCsv(path, adjusted, &error)) {
        QMessageBox::warning(this, QStringLiteral("Export panel"), error);
        return;
    }
    QMessageBox::information(
        this, QStringLiteral("Export panel"),
        QStringLiteral("Watchlist panel exported to\n%1").arg(path));
}

void QuoteWatchWidget::importTickerList()
{
    if (!service_) return;
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import ticker list"), QDir::homePath(),
        QStringLiteral("CSV files (*.csv);;All files (*)"));
    if (path.isEmpty()) return;
    QString error;
    int added = 0;
    int skipped = 0;
    if (!service_->importWatchlistCsv(path, true, &added, &skipped, &error)) {
        QMessageBox::warning(this, QStringLiteral("Import ticker list"), error);
        return;
    }
    QMessageBox::information(
        this, QStringLiteral("Import ticker list"),
        QStringLiteral("Added %1 ticker(s); %2 row(s) skipped (duplicates or invalid).")
            .arg(added).arg(skipped));
}
