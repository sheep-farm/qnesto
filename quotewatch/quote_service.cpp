// SPDX-License-Identifier: LGPL-3.0-or-later
#include "quote_service.h"
#include "yahoo_feed.h"

#include <QDateTime>
#include <QTime>
#include <QTimer>

QuoteService::QuoteService(QObject* parent)
    : QObject(parent), feed_(new YahooFeed(this))
{
    connect(feed_, &YahooFeed::quotesReady, this, &QuoteService::onQuotesReady);
    connect(feed_, &YahooFeed::chartReady, this, &QuoteService::onChartReady);
    connect(feed_, &YahooFeed::errorOccurred, this, &QuoteService::onFeedError);
}

QuoteService::~QuoteService()
{
    stop();
}

bool QuoteService::start(const QString& dbPath, QString* error)
{
    stop();
    if (!store_.open(dbPath, error)) return false;
    feed_->init();
    pollTimer_ = new QTimer(this);
    connect(pollTimer_, &QTimer::timeout, this, &QuoteService::poll);
    const int seconds = qBound(6, store_.setting(QStringLiteral("poll_interval"), QStringLiteral("30")).toInt(), 3600);
    pollTimer_->start(seconds * 1000);

    historyTimer_ = new QTimer(this);
    connect(historyTimer_, &QTimer::timeout, this, &QuoteService::scheduleHistory);
    historyTimer_->start(15 * 60 * 1000);

    refreshEnabledQuotes();
    scheduleHistory();
    emit tickersChanged();
    return true;
}

void QuoteService::stop()
{
    if (pollTimer_) {
        pollTimer_->stop();
        pollTimer_->deleteLater();
        pollTimer_ = nullptr;
    }
    if (historyTimer_) {
        historyTimer_->stop();
        historyTimer_->deleteLater();
        historyTimer_ = nullptr;
    }
    pendingCharts_.clear();
    store_.close();
}

QVector<Ticker> QuoteService::tickers(bool enabledOnly) const
{
    return store_.tickers(enabledOnly);
}

std::optional<Ticker> QuoteService::ticker(int id) const
{
    return store_.ticker(id);
}

QHash<int, Quote> QuoteService::latestQuotes() const
{
    return store_.latestQuotes();
}

QVector<Candle> QuoteService::candles(int tickerId, const QString& range) const
{
    const QVector<Candle> stored = store_.candles(tickerId, intervalForRange(range));
    const qint64 duration = rangeDurationSeconds(range);
    if (stored.isEmpty() || duration <= 0) return stored;
    const qint64 last = stored.last().ts;
    const qint64 cutoff = last - duration;
    QVector<Candle> filtered;
    filtered.reserve(stored.size());
    for (const Candle& candle : stored) {
        if (candle.ts >= cutoff) filtered.append(candle);
    }
    return filtered;
}

int QuoteService::addTicker(const QString& symbol, const QString& name,
                            const QString& note, bool enabled, QString* error)
{
    Ticker ticker;
    ticker.symbol = normalizeSymbol(symbol);
    ticker.name = name;
    ticker.note = note;
    ticker.enabled = enabled;
    const int id = store_.addTicker(ticker, error);
    if (id < 0) return -1;
    emit tickersChanged();
    if (enabled) {
        refreshEnabledQuotes();
        requestChart(id, QStringLiteral("all"));
    }
    emit statusChanged(QStringLiteral("Added %1").arg(ticker.symbol));
    return id;
}

bool QuoteService::updateTicker(const Ticker& ticker, QString* error)
{
    const auto existing = store_.ticker(ticker.id);
    if (!existing) {
        if (error) *error = QStringLiteral("Ticker no longer exists");
        return false;
    }
    const bool symbolChanged =
        existing->symbol.compare(normalizeSymbol(ticker.symbol), Qt::CaseInsensitive) != 0;
    const bool enabledNow = ticker.enabled;
    if (!store_.updateTicker(ticker, error)) return false;
    if (symbolChanged)
        store_.removeSetting(QStringLiteral("backfill:%1").arg(ticker.id));
    emit tickersChanged();
    if (enabledNow && (symbolChanged || !existing->enabled)) {
        refreshEnabledQuotes();
        requestChart(ticker.id, QStringLiteral("all"));
    }
    emit statusChanged(QStringLiteral("Updated %1").arg(normalizeSymbol(ticker.symbol)));
    return true;
}

bool QuoteService::deleteTicker(int id, QString* error)
{
    const auto existing = store_.ticker(id);
    if (!store_.deleteTicker(id, error)) return false;
    store_.removeSetting(QStringLiteral("backfill:%1").arg(id));
    if (existing) {
        const QString prefix = existing->symbol + QLatin1Char('|');
        for (auto it = pendingCharts_.begin(); it != pendingCharts_.end();) {
            if (it->startsWith(prefix)) it = pendingCharts_.erase(it);
            else ++it;
        }
        emit statusChanged(QStringLiteral("Deleted %1").arg(existing->symbol));
    }
    emit tickersChanged();
    return true;
}

void QuoteService::refreshNow()
{
    refreshEnabledQuotes();
    const auto tickers = store_.tickers(true);
    for (const Ticker& ticker : tickers)
        requestChart(ticker.id, QStringLiteral("1y"));
}

int QuoteService::pollIntervalSeconds() const
{
    return qMax(6, store_.setting(QStringLiteral("poll_interval"), QStringLiteral("30")).toInt());
}

void QuoteService::requestChart(int tickerId, const QString& range)
{
    const auto ticker = store_.ticker(tickerId);
    if (!ticker) return;
    const QString key = ticker->symbol + QLatin1Char('|') + range;
    if (pendingCharts_.contains(key)) return;
    if (range == QLatin1String("1y") &&
        pendingCharts_.contains(ticker->symbol + QLatin1Char('|') +
                                QStringLiteral("all")))
        return;
    pendingCharts_.insert(key);
    feed_->fetchChart(ticker->symbol, range);
}

void QuoteService::refreshEnabledQuotes()
{
    const auto tickers = store_.tickers(true);
    if (tickers.isEmpty()) return;
    QStringList symbols;
    for (const Ticker& ticker : tickers)
        symbols.append(ticker.symbol);
    emit statusChanged(QStringLiteral("Updating quotes\u2026"));
    feed_->refreshQuotes(symbols);
}

void QuoteService::scheduleHistory()
{
    const auto tickers = store_.tickers(true);
    for (const Ticker& ticker : tickers) {
        const bool backfilled =
            !store_.setting(QStringLiteral("backfill:%1").arg(ticker.id)).isEmpty();
        requestChart(ticker.id, backfilled ? QStringLiteral("1y")
                                           : QStringLiteral("all"));
    }
}

void QuoteService::poll()
{
    refreshEnabledQuotes();
}

void QuoteService::onQuotesReady(const QVector<Quote>& quotes)
{
    const bool namesFilled = store_.saveQuotes(quotes);
    if (namesFilled) emit tickersChanged();
    emit quotesUpdated();
    emit statusChanged(
        QStringLiteral("Updated %1 \u00b7 %2 quote(s)")
            .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")))
            .arg(quotes.size()));
}

void QuoteService::onChartReady(const QString& symbol, const QString& range,
                                const QString& interval,
                                const QVector<Candle>& candles)
{
    const QString key = normalizeSymbol(symbol) + QLatin1Char('|') + range;
    pendingCharts_.remove(key);
    const auto ticker = store_.tickerBySymbol(symbol);
    if (!ticker) return;
    if (!candles.isEmpty()) {
        store_.saveCandles(ticker->id, interval, candles);
        if (range == QLatin1String("all")) {
            store_.setSetting(QStringLiteral("backfill:%1").arg(ticker->id),
                              QString::number(QDateTime::currentSecsSinceEpoch()));
        }
    }
    emit chartUpdated(ticker->id, range);
    emit statusChanged(
        QStringLiteral("%1 %2 history updated").arg(ticker->symbol, range));
}

void QuoteService::onFeedError(const QString& context, const QString& message)
{
    if (context.startsWith(QStringLiteral("chart:"))) {
        const QStringList parts = context.split(QLatin1Char(':'));
        if (parts.size() >= 3) {
            pendingCharts_.remove(normalizeSymbol(parts.at(1)) + QLatin1Char('|') +
                                  parts.at(2));
        }
    }
    emit errorOccurred(message);
    emit statusChanged(QStringLiteral("Error: %1").arg(message));
}
