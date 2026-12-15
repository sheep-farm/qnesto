// SPDX-License-Identifier: LGPL-3.0-or-later
#include "quote_service.h"
#include "csv_io.h"
#include "yahoo_feed.h"

#include <QDateTime>
#include <QTime>
#include <QTimer>

namespace {
constexpr qint64 HISTORY_START = 946684800; // 2000-01-01T00:00:00Z

qint64 overlapForInterval(const QString& interval)
{
    if (interval == QLatin1String("15m") || interval == QLatin1String("30m") ||
        interval == QLatin1String("1h"))
        return 2 * 86400;
    if (interval == QLatin1String("1wk")) return 21 * 86400;
    return 7 * 86400;
}
}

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
    pollTimer_->start(pollIntervalSeconds() * 1000);

    historyTimer_ = new QTimer(this);
    connect(historyTimer_, &QTimer::timeout, this, &QuoteService::scheduleHistory);
    historyTimer_->start(15 * 60 * 1000);

    pruneQuotesIfNeeded();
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
    return qBound(6, store_.setting(QStringLiteral("poll_interval"),
                                    QStringLiteral("30")).toInt(),
                  3600);
}

void QuoteService::setPollIntervalSeconds(int seconds)
{
    seconds = qBound(6, seconds, 3600);
    store_.setSetting(QStringLiteral("poll_interval"), QString::number(seconds));
    if (pollTimer_) pollTimer_->start(seconds * 1000);
    emit statusChanged(QStringLiteral("Polling every %1 s").arg(seconds));
}

int QuoteService::quoteRetentionDays() const
{
    return qBound(0, store_.setting(QStringLiteral("quotes_retention_days"),
                                    QStringLiteral("0")).toInt(),
                  3650);
}

void QuoteService::setQuoteRetentionDays(int days)
{
    days = qBound(0, days, 3650);
    store_.setSetting(QStringLiteral("quotes_retention_days"), QString::number(days));
    pruneQuotesIfNeeded();
    emit statusChanged(days == 0
                           ? QStringLiteral("Keeping all quote snapshots")
                           : QStringLiteral("Keeping quote snapshots for %1 day(s)").arg(days));
}

void QuoteService::pruneQuotesIfNeeded()
{
    const int days = quoteRetentionDays();
    if (days <= 0) return;
    const qint64 cutoff = QDateTime::currentSecsSinceEpoch() - qint64(days) * 86400;
    store_.pruneQuotes(cutoff);
}

DataQuality QuoteService::quality(int tickerId, const QString& range) const
{
    return store_.quality(tickerId, intervalForRange(range));
}

bool QuoteService::exportCandlesCsv(int tickerId, const QString& range,
                                    const QString& path, QString* error)
{
    const auto ticker = store_.ticker(tickerId);
    if (!ticker) {
        if (error) *error = QStringLiteral("Ticker no longer exists");
        return false;
    }
    const QVector<Candle> rows = candles(tickerId, range);
    if (rows.isEmpty()) {
        if (error) *error = QStringLiteral("No candles stored for this range");
        return false;
    }
    if (!writeCandlesCsv(path, rows, error)) return false;
    emit statusChanged(QStringLiteral("Exported %1 %2 candle(s) for %3")
                           .arg(rows.size())
                           .arg(range, ticker->symbol));
    return true;
}

bool QuoteService::importCandlesCsv(int tickerId, const QString& path,
                                    int* importedCount, int* skippedCount,
                                    QString* error)
{
    const auto ticker = store_.ticker(tickerId);
    if (!ticker) {
        if (error) *error = QStringLiteral("Ticker no longer exists");
        return false;
    }
    QVector<Candle> rows;
    int skippedRows = 0;
    if (!readCandlesCsv(path, &rows, &skippedRows, error)) return false;
    if (!store_.saveCandles(tickerId, QStringLiteral("1d"), rows, QStringLiteral("csv"))) {
        if (error) *error = QStringLiteral("Could not store imported candles");
        return false;
    }
    // Imported history is treated as a completed backfill so a full Yahoo
    // download does not overwrite it; later refreshes only touch recent rows.
    store_.setSetting(QStringLiteral("backfill:%1").arg(tickerId),
                      QString::number(QDateTime::currentSecsSinceEpoch()));
    for (const QString& candidate : chartRanges()) {
        if (intervalForRange(candidate) == QLatin1String("1d"))
            emit chartUpdated(tickerId, candidate);
    }
    if (importedCount) *importedCount = rows.size();
    if (skippedCount) *skippedCount = skippedRows;
    emit statusChanged(QStringLiteral("Imported %1 candle(s) for %2 (%3 skipped)")
                           .arg(rows.size())
                           .arg(ticker->symbol)
                           .arg(skippedRows));
    return true;
}

bool QuoteService::backupDatabase(const QString& path, QString* error)
{
    if (!store_.backupDatabase(path, error)) return false;
    emit statusChanged(QStringLiteral("Database backed up to %1").arg(path));
    return true;
}

void QuoteService::requestChart(int tickerId, const QString& range)
{
    const auto ticker = store_.ticker(tickerId);
    if (!ticker) return;
    const QString interval = intervalForRange(range);
    const QString key = ticker->symbol + QLatin1Char('|') + interval;
    if (pendingCharts_.contains(key)) return;

    const QVector<Candle> cached = store_.candles(tickerId, interval);
    const bool backfilled =
        !store_.setting(QStringLiteral("backfill:%1").arg(tickerId)).isEmpty();
    const DataQuality quality = store_.quality(tickerId, interval);
    const bool adjustedMissing = quality.rows > 0 && quality.adjRows < quality.rows;
    const bool needFullAll = range == QLatin1String("all") &&
                             (cached.isEmpty() || !backfilled || adjustedMissing);
    qint64 since = 0;
    if (!needFullAll && !cached.isEmpty()) {
        const qint64 overlap = overlapForInterval(interval);
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        since = qMax(HISTORY_START, cached.last().ts - overlap);
        if (since >= now) since = qMax(HISTORY_START, now - overlap);
    }
    pendingCharts_.insert(key);
    feed_->fetchChart(ticker->symbol, range, since);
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
        const DataQuality quality = store_.quality(ticker.id, QStringLiteral("1d"));
        const bool adjustedMissing = quality.rows > 0 && quality.adjRows < quality.rows;
        requestChart(ticker.id, (backfilled && !adjustedMissing)
                                    ? QStringLiteral("1y")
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
    pruneQuotesIfNeeded();
    if (namesFilled) emit tickersChanged();
    emit quotesUpdated();
    emit statusChanged(
        QStringLiteral("Updated %1 \u00b7 %2 quote(s)")
            .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")))
            .arg(quotes.size()));
}

void QuoteService::onChartReady(const QString& symbol, const QString& range,
                                const QString& interval,
                                const QVector<Candle>& candles,
                                const QVector<CorporateAction>& actions)
{
    const QString key = normalizeSymbol(symbol) + QLatin1Char('|') + interval;
    pendingCharts_.remove(key);
    const auto ticker = store_.tickerBySymbol(symbol);
    if (!ticker) return;
    if (!candles.isEmpty()) {
        store_.saveCandles(ticker->id, interval, candles, QStringLiteral("yahoo"));
        store_.saveCorporateActions(ticker->id, actions);
        if (range == QLatin1String("all")) {
            store_.setSetting(QStringLiteral("backfill:%1").arg(ticker->id),
                              QString::number(QDateTime::currentSecsSinceEpoch()));
        }
    }
    // Ranges that share the same stored interval all see the new candles.
    for (const QString& candidate : chartRanges()) {
        if (intervalForRange(candidate) == interval)
            emit chartUpdated(ticker->id, candidate);
    }
    emit statusChanged(
        QStringLiteral("%1 %2 history updated").arg(ticker->symbol, range));
}

void QuoteService::onFeedError(const QString& context, const QString& message)
{
    if (context.startsWith(QStringLiteral("chart:"))) {
        const QStringList parts = context.split(QLatin1Char(':'));
        if (parts.size() >= 3) {
            const QString symbol = normalizeSymbol(parts.at(1));
            const QString range = parts.at(2);
            pendingCharts_.remove(symbol + QLatin1Char('|') +
                                  intervalForRange(range));
        }
    }
    emit errorOccurred(message);
    emit statusChanged(QStringLiteral("Error: %1").arg(message));
}
