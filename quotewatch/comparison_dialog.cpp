// SPDX-License-Identifier: LGPL-3.0-or-later
#include "comparison_dialog.h"

#include "comparison_chart.h"
#include "quote_service.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QSplitter>
#include <QVBoxLayout>

namespace {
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

ComparisonDialog::ComparisonDialog(QuoteService* service, QWidget* parent)
    : QDialog(parent), service_(service)
{
    setWindowTitle(QStringLiteral("Compare tickers"));
    resize(980, 620);

    rangeBox_ = new QComboBox(this);
    for (const QString& range : chartRanges())
        rangeBox_->addItem(rangeTitle(range), range);
    rangeBox_->setCurrentIndex(rangeBox_->findData(QStringLiteral("all")));
    rangeBox_->setAccessibleName(QStringLiteral("Comparison range"));

    adjustedCheck_ = new QCheckBox(QStringLiteral("Adjusted"), this);
    adjustedCheck_->setChecked(true);
    logCheck_ = new QCheckBox(QStringLiteral("Log scale"), this);

    auto* controls = new QHBoxLayout;
    controls->addWidget(new QLabel(QStringLiteral("Range:"), this));
    controls->addWidget(rangeBox_);
    controls->addWidget(adjustedCheck_);
    controls->addWidget(logCheck_);
    controls->addStretch(1);

    tickerList_ = new QListWidget(this);
    tickerList_->setMinimumWidth(150);
    tickerList_->setMaximumWidth(220);
    tickerList_->setAccessibleName(QStringLiteral("Tickers to compare"));
    int checkedCount = 0;
    if (service_) {
        const QHash<int, Quote> quotes = service_->latestQuotes();
        for (const Ticker& ticker : service_->tickers()) {
            auto* item = new QListWidgetItem(ticker.symbol, tickerList_);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setToolTip(ticker.name.isEmpty() ? ticker.note : ticker.name);
            item->setData(Qt::UserRole, ticker.id);
            const bool hasData = service_->quality(ticker.id, QStringLiteral("all")).rows > 0;
            const bool checked = ticker.enabled && hasData && checkedCount < 6;
            item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            if (checked) ++checkedCount;
        }
    }

    chart_ = new ComparisonChart(this);
    statusLabel_ = new QLabel(this);
    statusLabel_->setWordWrap(true);
    statusLabel_->setStyleSheet(QStringLiteral("color: palette(mid);"));

    auto* right = new QWidget(this);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(statusLabel_);
    rightLayout->addWidget(chart_, 1);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(tickerList_);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({180, 780});
    splitter->setChildrenCollapsible(false);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(controls);
    layout->addWidget(splitter, 1);

    connect(tickerList_, &QListWidget::itemChanged, this,
            [this](QListWidgetItem*) { refreshChart(); });
    connect(rangeBox_, &QComboBox::currentIndexChanged, this,
            [this](int) { refreshChart(); });
    connect(adjustedCheck_, &QCheckBox::toggled, this,
            [this](bool) { refreshChart(); });
    connect(logCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        chart_->setLogScale(checked);
        refreshChart();
    });
    refreshChart();
}

void ComparisonDialog::refreshChart()
{
    if (!service_) return;
    QStringList symbols;
    for (int i = 0; i < tickerList_->count(); ++i) {
        const QListWidgetItem* item = tickerList_->item(i);
        if (item->checkState() == Qt::Checked)
            symbols << item->text();
    }
    if (symbols.isEmpty()) {
        chart_->setSeries({}, 0, 0);
        statusLabel_->setText(QStringLiteral("Select at least one ticker with stored daily candles."));
        return;
    }
    const QString range = rangeBox_->currentData().toString();
    qint64 start = 0;
    qint64 end = 0;
    const QVector<ComparisonSeries> series =
        service_->comparisonSeries(symbols, range,
                                   adjustedCheck_->isChecked(), &start, &end);
    chart_->setLogScale(logCheck_->isChecked());
    chart_->setSeries(series, start, end);
    if (series.isEmpty()) {
        statusLabel_->setText(
            QStringLiteral("No stored daily candles in this range for the selected tickers."));
        return;
    }
    statusLabel_->setText(
        QStringLiteral("%1 series \u00b7 base 100 at %2 \u00b7 %3 \u00b7 %4")
            .arg(series.size())
            .arg(QDateTime::fromSecsSinceEpoch(start).toString(QStringLiteral("yyyy-MM-dd")))
            .arg(adjustedCheck_->isChecked() ? QStringLiteral("adjusted close")
                                             : QStringLiteral("raw close"),
                 logCheck_->isChecked() ? QStringLiteral("log scale")
                                        : QStringLiteral("linear scale")));
}
