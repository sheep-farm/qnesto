// SPDX-License-Identifier: LGPL-3.0-or-later
#include "quote_service.h"
#include "csv_io.h"
#include "yahoo_feed.h"

#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QSet>
#include <QTime>
#include <QTimeZone>
#include <QTimer>
#include <cmath>
#include <limits>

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

QVector<Ticker> QuoteService::tickers(bool enabledOnly, bool watchlistOnly) const
{
    return store_.tickers(enabledOnly, watchlistOnly);
}

std::optional<Ticker> QuoteService::ticker(int id) const
{
    return store_.ticker(id);
}

std::optional<Ticker> QuoteService::tickerBySymbol(const QString& symbol) const
{
    return store_.tickerBySymbol(symbol);
}

QVector<Candle> QuoteService::storedCandles(int tickerId, const QString& interval) const
{
    return store_.candles(tickerId, interval);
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
    const auto existing = store_.tickerBySymbol(ticker.symbol);
    if (existing && !existing->watched) {
        // Promote a base-only ticker (e.g. created by @APPEND) into the watchlist.
        Ticker promoted = *existing;
        promoted.watched = true;
        promoted.enabled = enabled;
        if (!ticker.name.trimmed().isEmpty()) promoted.name = ticker.name;
        if (!ticker.note.trimmed().isEmpty()) promoted.note = ticker.note;
        if (!store_.updateTicker(promoted, error)) return -1;
        emit tickersChanged();
        if (enabled) {
            refreshEnabledQuotes();
            requestChart(existing->id, QStringLiteral("all"));
        }
        emit statusChanged(QStringLiteral("Added %1").arg(promoted.symbol));
        return existing->id;
    }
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

bool QuoteService::importWatchlistCsv(const QString& path, bool enable,
                                      int* addedCount, int* skippedCount,
                                      QString* error)
{
    QStringList symbols;
    int skipped = 0;
    if (!readTickerSymbolsCsv(path, &symbols, &skipped, error)) return false;
    int added = 0;
    QVector<int> newIds;
    for (const QString& symbol : symbols) {
        if (const auto existing = store_.tickerBySymbol(symbol)) {
            if (existing->watched) {
                ++skipped;
                continue;
            }
            Ticker promoted = *existing;
            promoted.watched = true;
            promoted.enabled = enable;
            QString addError;
            if (!store_.updateTicker(promoted, &addError)) {
                ++skipped;
                continue;
            }
            ++added;
            if (enable) newIds.append(existing->id);
            continue;
        }
        Ticker ticker;
        ticker.symbol = symbol;
        ticker.enabled = enable;
        QString addError;
        const int id = store_.addTicker(ticker, &addError);
        if (id < 0) {
            ++skipped;
            continue;
        }
        ++added;
        if (enable) newIds.append(id);
    }
    if (added > 0) {
        emit tickersChanged();
        if (enable) {
            refreshEnabledQuotes();
            for (int id : newIds)
                requestChart(id, QStringLiteral("all"));
        }
    }
    if (addedCount) *addedCount = added;
    if (skippedCount) *skippedCount = skipped;
    emit statusChanged(QStringLiteral("Imported %1 ticker(s) (%2 skipped)")
                           .arg(added).arg(skipped));
    return true;
}

bool QuoteService::exportPanelCsv(const QString& path, bool adjusted, QString* error)
{
    const QVector<Ticker> tickers = store_.tickers();
    QStringList columns;
    QVector<QHash<QString, double>> maps;
    QSet<QString> dateSet;
    for (const Ticker& ticker : tickers) {
        const QVector<Candle> rows = store_.candles(ticker.id, QStringLiteral("1d"));
        if (rows.isEmpty()) continue;
        QHash<QString, double> values;
        for (const Candle& candle : rows) {
            const QString date = QDateTime::fromSecsSinceEpoch(candle.ts, QTimeZone::UTC)
                                     .date().toString(Qt::ISODate);
            const double value = adjusted
                                     ? (candle.adjClose > 0.0 ? candle.adjClose : candle.close)
                                     : candle.close;
            values.insert(date, value);
            dateSet.insert(date);
        }
        columns.append(ticker.symbol);
        maps.append(values);
    }
    if (columns.isEmpty()) {
        if (error) *error = QStringLiteral("No daily candles stored to export");
        return false;
    }
    QStringList dates = dateSet.values();
    std::sort(dates.begin(), dates.end());
    QVector<QVector<double>> rows;
    rows.reserve(dates.size());
    const double missing = std::numeric_limits<double>::quiet_NaN();
    for (const QString& date : dates) {
        QVector<double> row;
        row.reserve(columns.size());
        for (const QHash<QString, double>& values : maps)
            row.append(values.contains(date) ? values.value(date) : missing);
        rows.append(row);
    }
    if (!writePanelCsv(path, columns, dates, rows, error)) return false;
    emit statusChanged(QStringLiteral("Exported panel: %1 dates x %2 ticker(s)")
                           .arg(dates.size())
                           .arg(columns.size()));
    return true;
}

QString QuoteService::qualityReport(int tickerId) const
{
    const auto ticker = store_.ticker(tickerId);
    if (!ticker) return QStringLiteral("Ticker no longer exists.");
    const QVector<Candle> rows = store_.candles(tickerId, QStringLiteral("1d"));
    const DataQuality quality = store_.quality(tickerId, QStringLiteral("1d"));
    const QVector<CorporateAction> actions = store_.corporateActions(tickerId);
    QStringList lines;
    lines << QStringLiteral("Ticker: %1%2")
                 .arg(ticker->symbol,
                      ticker->name.isEmpty() ? QString()
                                             : QStringLiteral(" \u2014 ") + ticker->name);
    lines << QStringLiteral("Interval: 1d (daily)");
    lines << QStringLiteral("Stored candles: %1").arg(quality.rows);
    if (quality.rows > 0) {
        lines << QStringLiteral("Coverage: %1 \u2192 %2")
                     .arg(QDateTime::fromSecsSinceEpoch(quality.firstTs)
                              .toString(QStringLiteral("yyyy-MM-dd")))
                     .arg(QDateTime::fromSecsSinceEpoch(quality.lastTs)
                              .toString(QStringLiteral("yyyy-MM-dd")));
    }
    lines << QStringLiteral("Adjusted rows: %1 / %2")
                 .arg(quality.adjRows).arg(quality.rows);
    if (quality.lastFetched > 0) {
        lines << QStringLiteral("Last fetched: %1")
                     .arg(QDateTime::fromSecsSinceEpoch(quality.lastFetched)
                              .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
    }

    QMap<QString, int> sourceCounts;
    QSet<QString> dates;
    int duplicateDates = 0;
    int invalidOhlc = 0;
    int nonPositive = 0;
    for (const Candle& candle : rows) {
        sourceCounts[candle.source.isEmpty() ? QStringLiteral("unknown") : candle.source]++;
        const QString date = QDateTime::fromSecsSinceEpoch(candle.ts, QTimeZone::UTC)
                                 .date().toString(Qt::ISODate);
        if (dates.contains(date)) ++duplicateDates;
        dates.insert(date);
        if (!qIsFinite(candle.open) || !qIsFinite(candle.high) ||
            !qIsFinite(candle.low) || !qIsFinite(candle.close) ||
            candle.high + 1e-9 < candle.low || candle.high + 1e-9 < candle.open ||
            candle.high + 1e-9 < candle.close || candle.low - 1e-9 > candle.open ||
            candle.low - 1e-9 > candle.close)
            ++invalidOhlc;
        if (candle.close <= 0.0) ++nonPositive;
    }
    QStringList sourceParts;
    for (auto it = sourceCounts.constBegin(); it != sourceCounts.constEnd(); ++it)
        sourceParts << QStringLiteral("%1 (%2)").arg(it.key()).arg(it.value());
    lines << QStringLiteral("Sources: %1")
                 .arg(sourceParts.isEmpty() ? QStringLiteral("none")
                                            : sourceParts.join(QStringLiteral(", ")));
    int dividends = 0;
    int splits = 0;
    for (const CorporateAction& action : actions) {
        if (action.kind == QLatin1String("dividend")) ++dividends;
        else if (action.kind == QLatin1String("split")) ++splits;
    }
    lines << QStringLiteral("Corporate actions: %1 dividend(s), %2 split(s)")
                 .arg(dividends).arg(splits);

    if (!rows.isEmpty()) {
        const QDate first = QDateTime::fromSecsSinceEpoch(rows.first().ts, QTimeZone::UTC).date();
        const QDate last = QDateTime::fromSecsSinceEpoch(rows.last().ts, QTimeZone::UTC).date();
        int expectedWeekdays = 0;
        int missingWeekdays = 0;
        QStringList missing;
        for (QDate date = first; date <= last; date = date.addDays(1)) {
            if (date.dayOfWeek() >= 6) continue;
            ++expectedWeekdays;
            if (!dates.contains(date.toString(Qt::ISODate))) {
                ++missingWeekdays;
                if (missing.size() < 15) missing << date.toString(Qt::ISODate);
                else if (missing.size() == 15) missing << QStringLiteral("...");
            }
        }
        lines << QStringLiteral("Weekdays in span: %1; missing weekdays: %2")
                     .arg(expectedWeekdays).arg(missingWeekdays);
        if (!missing.isEmpty())
            lines << QStringLiteral("First missing weekdays: %1")
                         .arg(missing.join(QStringLiteral(", ")));
    }
    lines << QStringLiteral("Rows with duplicate dates: %1").arg(duplicateDates);
    lines << QStringLiteral("Rows with invalid OHLC: %1").arg(invalidOhlc);
    lines << QStringLiteral("Rows with non-positive close: %1").arg(nonPositive);
    lines << QStringLiteral("Schema version: %1").arg(store_.schemaVersion());
    return lines.join(QLatin1Char('\n'));
}

QVector<ComparisonSeries> QuoteService::comparisonSeries(const QStringList& symbols,
                                                         const QString& range,
                                                         bool adjusted,
                                                         qint64* startTs,
                                                         qint64* endTs) const
{
    struct RawSeries {
        QString symbol;
        QVector<QPair<qint64, double>> points;
    };
    QVector<RawSeries> raw;
    qint64 commonStart = -1;
    for (const QString& symbol : symbols) {
        const auto ticker = store_.tickerBySymbol(symbol);
        if (!ticker) continue;
        const QVector<Candle> rows = candles(ticker->id, range);
        RawSeries series;
        series.symbol = ticker->symbol;
        for (const Candle& candle : rows) {
            const double value = adjusted
                                     ? (candle.adjClose > 0.0 ? candle.adjClose : candle.close)
                                     : candle.close;
            if (value > 0.0 && qIsFinite(value))
                series.points.append({candle.ts, value});
        }
        if (series.points.size() < 2) continue;
        commonStart = qMax(commonStart, series.points.first().first);
        raw.append(series);
    }
    QVector<ComparisonSeries> result;
    qint64 overallStart = 0;
    qint64 overallEnd = 0;
    for (const RawSeries& series : raw) {
        int firstIndex = 0;
        while (firstIndex < series.points.size() &&
               series.points.at(firstIndex).first < commonStart)
            ++firstIndex;
        if (series.points.size() - firstIndex < 2) continue;
        const double base = series.points.at(firstIndex).second;
        if (!(base > 0.0)) continue;
        ComparisonSeries normalized;
        normalized.symbol = series.symbol;
        for (int i = firstIndex; i < series.points.size(); ++i) {
            ComparisonPoint point;
            point.ts = series.points.at(i).first;
            point.raw = series.points.at(i).second;
            point.value = point.raw / base * 100.0;
            normalized.points.append(point);
        }
        if (normalized.points.isEmpty()) continue;
        if (overallStart == 0 || normalized.points.first().ts < overallStart)
            overallStart = normalized.points.first().ts;
        if (normalized.points.last().ts > overallEnd)
            overallEnd = normalized.points.last().ts;
        result.append(normalized);
    }
    if (startTs) *startTs = overallStart;
    if (endTs) *endTs = overallEnd;
    return result;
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


QVector<ComparisonStats> QuoteService::comparisonStats(const QStringList& symbols,
                                                       const QString& range,
                                                       bool adjusted,
                                                       QString* benchmarkSymbol) const
{
    const QVector<ComparisonSeries> series =
        comparisonSeries(symbols, range, adjusted);
    QVector<ComparisonStats> stats;
    if (series.isEmpty()) return stats;
    if (benchmarkSymbol) *benchmarkSymbol = series.first().symbol;

    struct Returns {
        QMap<qint64, double> logReturns;
    };
    QVector<Returns> returns;
    returns.reserve(series.size());
    const double secondsPerYear = 252.0 * 86400.0;
    for (const ComparisonSeries& item : series) {
        ComparisonStats stat;
        stat.symbol = item.symbol;
        if (item.points.size() >= 2) {
            const double firstRaw = item.points.first().raw;
            const double lastRaw = item.points.last().raw;
            if (firstRaw > 0.0)
                stat.totalReturnPct = (lastRaw / firstRaw - 1.0) * 100.0;
            double peak = item.points.first().raw;
            double maxDrawdown = 0.0;
            QVector<qint64> deltas;
            Returns seriesReturns;
            double prev = item.points.first().raw;
            for (int i = 0; i < item.points.size(); ++i) {
                const double raw = item.points.at(i).raw;
                if (raw > peak) peak = raw;
                if (peak > 0.0) {
                    const double drawdown = (raw / peak - 1.0) * 100.0;
                    if (drawdown < maxDrawdown) maxDrawdown = drawdown;
                }
                if (i > 0) {
                    if (prev > 0.0 && raw > 0.0)
                        seriesReturns.logReturns.insert(
                            item.points.at(i).ts, std::log(raw / prev));
                    deltas.append(item.points.at(i).ts - item.points.at(i - 1).ts);
                    prev = raw;
                }
            }
            stat.maxDrawdownPct = maxDrawdown;
            if (seriesReturns.logReturns.size() >= 2 && !deltas.isEmpty()) {
                std::sort(deltas.begin(), deltas.end());
                const qint64 medianDelta = deltas.at(deltas.size() / 2);
                if (medianDelta > 0) {
                    const double periodsPerYear =
                        secondsPerYear / double(medianDelta);
                    double sum = 0.0;
                    for (double r : seriesReturns.logReturns) sum += r;
                    const double mean = sum / seriesReturns.logReturns.size();
                    double variance = 0.0;
                    for (double r : seriesReturns.logReturns)
                        variance += (r - mean) * (r - mean);
                    variance /= double(seriesReturns.logReturns.size() - 1);
                    stat.annualizedVolPct =
                        std::sqrt(std::max(0.0, variance * periodsPerYear)) * 100.0;
                }
            }
            returns.append(seriesReturns);
        } else {
            returns.append(Returns{});
        }
        stats.append(stat);
    }

    if (!returns.isEmpty()) {
        const Returns& benchReturns = returns.first();
        for (int i = 1; i < returns.size(); ++i) {
            QVector<QPair<double, double>> pairs;
            for (auto it = benchReturns.logReturns.constBegin();
                 it != benchReturns.logReturns.constEnd(); ++it) {
                const auto found = returns.at(i).logReturns.constFind(it.key());
                if (found != returns.at(i).logReturns.constEnd())
                    pairs.append({it.value(), found.value()});
            }
            if (pairs.size() < 2) continue;
            double meanX = 0.0;
            double meanY = 0.0;
            for (const auto& pair : pairs) {
                meanX += pair.first;
                meanY += pair.second;
            }
            meanX /= pairs.size();
            meanY /= pairs.size();
            double cov = 0.0;
            double varX = 0.0;
            double varY = 0.0;
            for (const auto& pair : pairs) {
                const double dx = pair.first - meanX;
                const double dy = pair.second - meanY;
                cov += dx * dy;
                varX += dx * dx;
                varY += dy * dy;
            }
            if (varX <= 0.0 || varY <= 0.0) continue;
            stats[i].hasBeta = true;
            stats[i].beta = cov / varX;
            stats[i].correlation = cov / std::sqrt(varX * varY);
        }
    }
    return stats;
}


bool QuoteService::appendScriptDataFrame(const QJsonObject& envelope,
                                         const QString& tickerSymbol,
                                         const QString& interval,
                                         const QString& source,
                                         int* insertedCount, int* skippedCount,
                                         QString* error)
{
    if (insertedCount) *insertedCount = 0;
    if (skippedCount) *skippedCount = 0;
    const QString symbol = normalizeSymbol(tickerSymbol);
    if (!isValidSymbol(symbol)) {
        if (error) *error = QStringLiteral("invalid ticker symbol '%1'").arg(tickerSymbol);
        return false;
    }
    const QStringList allowedIntervals = {
        QStringLiteral("15m"), QStringLiteral("30m"), QStringLiteral("1h"),
        QStringLiteral("1d"), QStringLiteral("1wk")
    };
    if (!allowedIntervals.contains(interval)) {
        if (error) *error = QStringLiteral("unsupported interval '%1'").arg(interval);
        return false;
    }
    if (envelope.value(QStringLiteral("kind")).toString() != QLatin1String("dataframe")) {
        if (error) *error = QStringLiteral("@APPEND expected a DataFrame value");
        return false;
    }
    const QJsonArray columns = envelope.value(QStringLiteral("columns")).toArray();
    if (columns.isEmpty()) {
        if (error) *error = QStringLiteral("@APPEND DataFrame has no columns");
        return false;
    }
    int rowCount = envelope.value(QStringLiteral("n")).toInt();
    QHash<QString, QJsonArray> arrays;
    for (const QJsonValue& value : columns) {
        const QJsonObject column = value.toObject();
        const QString name = column.value(QStringLiteral("name")).toString()
                                 .trimmed().toLower();
        if (name.isEmpty()) continue;
        const QJsonArray values = column.value(QStringLiteral("values")).toArray();
        arrays.insert(name, values);
        rowCount = qMax(rowCount, values.size());
    }
    if (rowCount <= 0 || rowCount > 2000000) {
        if (error) *error = QStringLiteral("@APPEND DataFrame has an invalid row count");
        return false;
    }
    auto columnArray = [&](std::initializer_list<const char*> names) -> QJsonArray {
        for (const char* name : names) {
            const auto it = arrays.constFind(QString::fromLatin1(name));
            if (it != arrays.constEnd()) return it.value();
        }
        return {};
    };
    const QJsonArray dateCol = columnArray({"date", "datetime", "day"});
    const QJsonArray tsCol = columnArray({"ts", "timestamp", "t", "epoch"});
    const QJsonArray openCol = columnArray({"open", "o"});
    const QJsonArray highCol = columnArray({"high", "h"});
    const QJsonArray lowCol = columnArray({"low", "l"});
    const QJsonArray closeCol = columnArray({"close", "c", "price"});
    const QJsonArray adjCol = columnArray({"adj_close", "adjclose", "adjusted_close", "adj"});
    const QJsonArray volumeCol = columnArray({"volume", "vol", "v"});
    if (dateCol.isEmpty() && tsCol.isEmpty()) {
        if (error) *error = QStringLiteral("@APPEND DataFrame needs a date or ts column");
        return false;
    }
    if (closeCol.isEmpty()) {
        if (error) *error = QStringLiteral("@APPEND DataFrame needs a close column");
        return false;
    }

    auto numeric = [](const QJsonValue& value, double* out) {
        if (value.isDouble()) {
            const double v = value.toDouble();
            if (!qIsFinite(v)) return false;
            *out = v;
            return true;
        }
        if (value.isString()) {
            bool ok = false;
            const double v = value.toString().trimmed().toDouble(&ok);
            if (!ok || !qIsFinite(v)) return false;
            *out = v;
            return true;
        }
        return false;
    };
    auto parseDate = [](const QJsonValue& value, qint64* out) {
        if (value.isDouble()) {
            const double v = value.toDouble();
            if (!qIsFinite(v)) return false;
            *out = static_cast<qint64>(v);
            return true;
        }
        if (!value.isString()) return false;
        const QString text = value.toString().trimmed();
        if (text.isEmpty()) return false;
        bool ok = false;
        const double numericValue = text.toDouble(&ok);
        if (ok && qIsFinite(numericValue)) {
            *out = static_cast<qint64>(numericValue);
            return true;
        }
        if (text.size() == 10) {
            const QDate date = QDate::fromString(text, QStringLiteral("yyyy-MM-dd"));
            if (date.isValid()) {
                *out = QDateTime(date, QTime(0, 0), QTimeZone::UTC).toSecsSinceEpoch();
                return true;
            }
        }
        QDateTime dt = QDateTime::fromString(text, Qt::ISODate);
        if (!dt.isValid())
            dt = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (!dt.isValid()) return false;
        if (dt.timeSpec() == Qt::LocalTime) dt.setTimeZone(QTimeZone::UTC);
        *out = dt.toSecsSinceEpoch();
        return true;
    };

    int invalidRows = 0;
    QVector<Candle> rows;
    rows.reserve(rowCount);
    const QString sourceTag = source.trimmed().isEmpty() ? QStringLiteral("hay")
                                                         : source.trimmed();
    for (int row = 0; row < rowCount; ++row) {
        auto valueAt = [&](const QJsonArray& array) -> QJsonValue {
            return row < array.size() ? array.at(row) : QJsonValue(QJsonValue::Undefined);
        };
        qint64 ts = 0;
        bool haveTs = false;
        if (!tsCol.isEmpty()) haveTs = parseDate(valueAt(tsCol), &ts);
        if (!haveTs && !dateCol.isEmpty()) haveTs = parseDate(valueAt(dateCol), &ts);
        if (!haveTs || ts <= 0) {
            ++invalidRows;
            continue;
        }
        double close = 0.0;
        if (!numeric(valueAt(closeCol), &close) || close <= 0.0) {
            ++invalidRows;
            continue;
        }
        auto optionalValue = [&](const QJsonArray& array, double fallback,
                                 bool* ok) {
            if (array.isEmpty()) return fallback;
            const QJsonValue value = valueAt(array);
            if (value.isUndefined() || value.isNull()) return fallback;
            double parsed = 0.0;
            if (!numeric(value, &parsed) || parsed <= 0.0) {
                *ok = false;
                return fallback;
            }
            return parsed;
        };
        bool ok = true;
        const double open = optionalValue(openCol, close, &ok);
        const double high = optionalValue(highCol, close, &ok);
        const double low = optionalValue(lowCol, close, &ok);
        double adj = optionalValue(adjCol, close, &ok);
        if (!ok) {
            ++invalidRows;
            continue;
        }
        double volume = 0.0;
        if (!volumeCol.isEmpty()) {
            const QJsonValue value = valueAt(volumeCol);
            if (!value.isUndefined() && !value.isNull() &&
                !numeric(value, &volume)) {
                ++invalidRows;
                continue;
            }
        }
        if (high + 1e-9 < low || high + 1e-9 < open || high + 1e-9 < close ||
            low - 1e-9 > open || low - 1e-9 > close) {
            ++invalidRows;
            continue;
        }
        Candle candle;
        candle.ts = ts;
        candle.open = open;
        candle.high = high;
        candle.low = low;
        candle.close = close;
        candle.adjClose = adj > 0.0 ? adj : close;
        candle.volume = qMax(0.0, volume);
        candle.source = sourceTag;
        rows.append(candle);
    }
    if (rows.isEmpty()) {
        if (error) *error = QStringLiteral("@APPEND DataFrame has no valid candle rows");
        if (skippedCount) *skippedCount = invalidRows;
        return false;
    }

    QString ensureError;
    const int tickerId = store_.ensureTicker(symbol, &ensureError);
    if (tickerId < 0) {
        if (error) *error = ensureError.isEmpty()
                                ? QStringLiteral("could not resolve ticker '%1'").arg(symbol)
                                : ensureError;
        return false;
    }
    int inserted = 0;
    int conflicts = 0;
    if (!store_.appendCandles(tickerId, interval, rows, sourceTag,
                              &inserted, &conflicts, error))
        return false;
    if (insertedCount) *insertedCount = inserted;
    if (skippedCount) *skippedCount = invalidRows + conflicts;
    if (inserted > 0) {
        for (const QString& candidate : chartRanges()) {
            if (intervalForRange(candidate) == interval)
                emit chartUpdated(tickerId, candidate);
        }
    }
    emit statusChanged(QStringLiteral("@APPEND %1 %2: %3 inserted, %4 skipped")
                           .arg(symbol, interval)
                           .arg(inserted)
                           .arg(invalidRows + conflicts));
    return true;
}
