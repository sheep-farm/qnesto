// SPDX-License-Identifier: LGPL-3.0-or-later
#include "quote_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>

namespace {
QString sqlError(const QSqlQuery& query)
{
    return query.lastError().text().isEmpty()
               ? QStringLiteral("database error")
               : query.lastError().text();
}

Ticker readTicker(const QSqlQuery& query)
{
    Ticker ticker;
    ticker.id = query.value(0).toInt();
    ticker.symbol = query.value(1).toString();
    ticker.name = query.value(2).toString();
    ticker.note = query.value(3).toString();
    ticker.enabled = query.value(4).toInt() != 0;
    ticker.createdAt = query.value(5).toLongLong();
    ticker.updatedAt = query.value(6).toLongLong();
    ticker.watched = query.value(7).toInt() != 0;
    return ticker;
}
}

QuoteStore::QuoteStore() = default;

QuoteStore::~QuoteStore()
{
    close();
}

bool QuoteStore::open(const QString& path, QString* error)
{
    close();
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error) *error = QStringLiteral("Cannot create %1").arg(info.absolutePath());
        return false;
    }
    connectionName_ = QStringLiteral("quotewatch-%1")
                          .arg(reinterpret_cast<quintptr>(this), 0, 16);
    db_ = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName_);
    path_ = info.absoluteFilePath();
    db_.setDatabaseName(path_);
    if (!db_.open()) {
        if (error) *error = db_.lastError().text();
        close();
        return false;
    }
    QSqlQuery pragma(db_);
    pragma.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
    pragma.exec(QStringLiteral("PRAGMA busy_timeout = 5000"));
    pragma.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
    if (!ensureSchema(error)) {
        close();
        return false;
    }
    return true;
}

void QuoteStore::close()
{
    if (db_.isValid()) {
        db_.close();
        db_ = QSqlDatabase();
    }
    if (!connectionName_.isEmpty()) {
        QSqlDatabase::removeDatabase(connectionName_);
        connectionName_.clear();
    }
    path_.clear();
}

bool QuoteStore::ensureSchema(QString* error)
{
    const QStringList schema = {
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS tickers ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "symbol TEXT NOT NULL UNIQUE COLLATE NOCASE,"
            "name TEXT DEFAULT '',"
            "note TEXT DEFAULT '',"
            "enabled INTEGER NOT NULL DEFAULT 1,"
            "watched INTEGER NOT NULL DEFAULT 1,"
            "created_at INTEGER NOT NULL,"
            "updated_at INTEGER NOT NULL)"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS quotes ("
            "ticker_id INTEGER NOT NULL REFERENCES tickers(id) ON DELETE CASCADE,"
            "fetched_at INTEGER NOT NULL,"
            "name TEXT, price REAL, change REAL, percent REAL, currency TEXT, state TEXT,"
            "day_high REAL, day_low REAL, volume REAL,"
            "PRIMARY KEY (ticker_id, fetched_at))"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS candles ("
            "ticker_id INTEGER NOT NULL REFERENCES tickers(id) ON DELETE CASCADE,"
            "interval TEXT NOT NULL, ts INTEGER NOT NULL,"
            "open REAL, high REAL, low REAL, close REAL, adj_close REAL,"
            "volume REAL, source TEXT NOT NULL DEFAULT 'yahoo',"
            "fetched_at INTEGER NOT NULL DEFAULT 0,"
            "PRIMARY KEY (ticker_id, interval, ts))"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS corporate_actions ("
            "ticker_id INTEGER NOT NULL REFERENCES tickers(id) ON DELETE CASCADE,"
            "ts INTEGER NOT NULL, kind TEXT NOT NULL, value REAL NOT NULL,"
            "PRIMARY KEY (ticker_id, kind, ts))"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS settings ("
            "key TEXT PRIMARY KEY, value TEXT NOT NULL)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_quotes_fetched ON quotes(fetched_at)")
    };
    QSqlQuery query(db_);
    for (const QString& sql : schema) {
        if (!query.exec(sql)) {
            if (error) *error = sqlError(query);
            return false;
        }
    }
    int previousVersion = 0;
    {
        QSqlQuery versionQuery(db_);
        if (versionQuery.exec(QStringLiteral("PRAGMA user_version")) &&
            versionQuery.next())
            previousVersion = versionQuery.value(0).toInt();
    }
    // Migrations for databases created before adjusted data / provenance.
    if (!ensureColumn(QStringLiteral("candles"), QStringLiteral("adj_close"),
                      QStringLiteral("REAL"), error) ||
        !ensureColumn(QStringLiteral("candles"), QStringLiteral("source"),
                      QStringLiteral("TEXT NOT NULL DEFAULT 'yahoo'"), error) ||
        !ensureColumn(QStringLiteral("candles"), QStringLiteral("fetched_at"),
                      QStringLiteral("INTEGER NOT NULL DEFAULT 0"), error))
        return false;
    if (!ensureColumn(QStringLiteral("tickers"), QStringLiteral("watched"),
                      QStringLiteral("INTEGER NOT NULL DEFAULT 1"), error))
        return false;
    if (previousVersion < 3) {
        // Older databases either lack adjusted closes or (schema v2) filled
        // them with raw close. Mark those rows as missing adjusted data and
        // drop backfill markers so the next run downloads real adjclose and
        // corporate actions once.
        if (!query.exec(QStringLiteral(
                "UPDATE candles SET adj_close = NULL "
                "WHERE adj_close IS NOT NULL AND adj_close = close"))) {
            if (error) *error = sqlError(query);
            return false;
        }
        if (!query.exec(QStringLiteral(
                "DELETE FROM settings WHERE key LIKE 'backfill:%'"))) {
            if (error) *error = sqlError(query);
            return false;
        }
    }
    query.exec(QStringLiteral("PRAGMA user_version = 4"));
    return true;
}

bool QuoteStore::ensureColumn(const QString& table, const QString& column,
                              const QString& definition, QString* error)
{
    QSqlQuery info(db_);
    if (!info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
        if (error) *error = sqlError(info);
        return false;
    }
    while (info.next()) {
        if (info.value(1).toString() == column) return true;
    }
    QSqlQuery alter(db_);
    if (!alter.exec(QStringLiteral("ALTER TABLE %1 ADD COLUMN %2 %3")
                        .arg(table, column, definition))) {
        if (error) *error = sqlError(alter);
        return false;
    }
    return true;
}

int QuoteStore::schemaVersion() const
{
    if (!db_.isOpen()) return 0;
    QSqlQuery query(db_);
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next())
        return 0;
    return query.value(0).toInt();
}

bool QuoteStore::validateTicker(const Ticker& ticker, QString* error) const
{
    if (!isValidSymbol(ticker.symbol)) {
        if (error)
            *error = QStringLiteral(
                "Invalid ticker symbol. Use uppercase letters, digits and . ^ = -");
        return false;
    }
    return true;
}

QVector<Ticker> QuoteStore::tickers(bool enabledOnly, bool watchlistOnly) const
{
    QVector<Ticker> result;
    if (!db_.isOpen()) return result;
    QStringList conditions;
    if (enabledOnly) conditions << QStringLiteral("enabled = 1");
    if (watchlistOnly) conditions << QStringLiteral("watched = 1");
    QString sql = QStringLiteral(
        "SELECT id, symbol, name, note, enabled, created_at, updated_at, watched "
        "FROM tickers");
    if (!conditions.isEmpty())
        sql += QStringLiteral(" WHERE ") + conditions.join(QStringLiteral(" AND "));
    sql += QStringLiteral(" ORDER BY symbol COLLATE NOCASE");
    QSqlQuery query(db_);
    if (!query.exec(sql)) return result;
    while (query.next())
        result.append(readTicker(query));
    return result;
}

std::optional<Ticker> QuoteStore::ticker(int id) const
{
    if (!db_.isOpen()) return std::nullopt;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "SELECT id, symbol, name, note, enabled, created_at, updated_at, watched "
        "FROM tickers WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec() || !query.next()) return std::nullopt;
    return readTicker(query);
}

std::optional<Ticker> QuoteStore::tickerBySymbol(const QString& symbol) const
{
    if (!db_.isOpen()) return std::nullopt;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "SELECT id, symbol, name, note, enabled, created_at, updated_at, watched "
        "FROM tickers WHERE symbol = ? COLLATE NOCASE"));
    query.addBindValue(normalizeSymbol(symbol));
    if (!query.exec() || !query.next()) return std::nullopt;
    return readTicker(query);
}

int QuoteStore::ensureTicker(const QString& inputSymbol, QString* error)
{
    if (!db_.isOpen()) {
        if (error) *error = QStringLiteral("Database is not open");
        return -1;
    }
    const QString symbol = normalizeSymbol(inputSymbol);
    if (error) error->clear();
    if (!isValidSymbol(symbol)) {
        if (error) *error = QStringLiteral("Invalid ticker symbol");
        return -1;
    }
    if (const auto existing = tickerBySymbol(symbol))
        return existing->id;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "INSERT INTO tickers (symbol, name, note, enabled, watched, created_at, updated_at) "
        "VALUES (?, '', '', 0, 0, ?, ?)"));
    query.addBindValue(symbol);
    query.addBindValue(now);
    query.addBindValue(now);
    if (!query.exec()) {
        if (error) *error = sqlError(query);
        return -1;
    }
    return query.lastInsertId().toInt();
}

int QuoteStore::addTicker(const Ticker& input, QString* error)
{
    if (!db_.isOpen()) {
        if (error) *error = QStringLiteral("Database is not open");
        return -1;
    }
    Ticker ticker = input;
    ticker.symbol = normalizeSymbol(ticker.symbol);
    ticker.name = ticker.name.trimmed();
    ticker.note = ticker.note.trimmed();
    if (!validateTicker(ticker, error)) return -1;
    if (tickerBySymbol(ticker.symbol)) {
        if (error) *error = QStringLiteral("%1 is already in the watchlist").arg(ticker.symbol);
        return -1;
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "INSERT INTO tickers (symbol, name, note, enabled, watched, created_at, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(ticker.symbol);
    query.addBindValue(ticker.name);
    query.addBindValue(ticker.note);
    query.addBindValue(ticker.enabled ? 1 : 0);
    query.addBindValue(ticker.watched ? 1 : 0);
    query.addBindValue(now);
    query.addBindValue(now);
    if (!query.exec()) {
        if (error) *error = sqlError(query);
        return -1;
    }
    return query.lastInsertId().toInt();
}

bool QuoteStore::updateTicker(const Ticker& input, QString* error)
{
    if (!db_.isOpen()) {
        if (error) *error = QStringLiteral("Database is not open");
        return false;
    }
    const auto existing = ticker(input.id);
    if (!existing) {
        if (error) *error = QStringLiteral("Ticker no longer exists");
        return false;
    }
    Ticker ticker = input;
    ticker.symbol = normalizeSymbol(ticker.symbol);
    ticker.name = ticker.name.trimmed();
    ticker.note = ticker.note.trimmed();
    if (!validateTicker(ticker, error)) return false;

    const bool symbolChanged = existing->symbol.compare(ticker.symbol, Qt::CaseInsensitive) != 0;
    if (symbolChanged) {
        const auto duplicate = tickerBySymbol(ticker.symbol);
        if (duplicate && duplicate->id != ticker.id) {
            if (error) *error = QStringLiteral("%1 is already in the watchlist").arg(ticker.symbol);
            return false;
        }
    }

    if (!db_.transaction()) {
        if (error) *error = db_.lastError().text();
        return false;
    }
    if (symbolChanged) {
        QSqlQuery clear(db_);
        clear.prepare(QStringLiteral("DELETE FROM quotes WHERE ticker_id = ?"));
        clear.addBindValue(ticker.id);
        if (!clear.exec()) {
            if (error) *error = sqlError(clear);
            db_.rollback();
            return false;
        }
        clear.prepare(QStringLiteral("DELETE FROM candles WHERE ticker_id = ?"));
        clear.addBindValue(ticker.id);
        if (!clear.exec()) {
            if (error) *error = sqlError(clear);
            db_.rollback();
            return false;
        }
        clear.prepare(QStringLiteral("DELETE FROM corporate_actions WHERE ticker_id = ?"));
        clear.addBindValue(ticker.id);
        if (!clear.exec()) {
            if (error) *error = sqlError(clear);
            db_.rollback();
            return false;
        }
    }
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "UPDATE tickers SET symbol = ?, name = ?, note = ?, enabled = ?, watched = ?, "
        "updated_at = ? WHERE id = ?"));
    query.addBindValue(ticker.symbol);
    query.addBindValue(ticker.name);
    query.addBindValue(ticker.note);
    query.addBindValue(ticker.enabled ? 1 : 0);
    query.addBindValue(ticker.watched ? 1 : 0);
    query.addBindValue(QDateTime::currentSecsSinceEpoch());
    query.addBindValue(ticker.id);
    if (!query.exec()) {
        if (error) *error = sqlError(query);
        db_.rollback();
        return false;
    }
    if (!db_.commit()) {
        if (error) *error = db_.lastError().text();
        return false;
    }
    return true;
}

bool QuoteStore::deleteTicker(int id, QString* error)
{
    if (!db_.isOpen()) {
        if (error) *error = QStringLiteral("Database is not open");
        return false;
    }
    QSqlQuery query(db_);
    query.prepare(QStringLiteral("DELETE FROM tickers WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        if (error) *error = sqlError(query);
        return false;
    }
    if (query.numRowsAffected() <= 0) {
        if (error) *error = QStringLiteral("Ticker no longer exists");
        return false;
    }
    return true;
}

bool QuoteStore::saveQuotes(const QVector<Quote>& quotes)
{
    if (!db_.isOpen() || quotes.isEmpty()) return false;
    bool nameFilled = false;
    if (!db_.transaction()) return false;
    QSqlQuery insert(db_);
    insert.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO quotes "
        "(ticker_id, fetched_at, name, price, change, percent, currency, state, "
        " day_high, day_low, volume) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    QSqlQuery fillName(db_);
    fillName.prepare(QStringLiteral(
        "UPDATE tickers SET name = ?, updated_at = ? "
        "WHERE id = ? AND COALESCE(TRIM(name), '') = '' AND ? <> ''"));
    for (const Quote& quote : quotes) {
        const auto ticker = tickerBySymbol(quote.symbol);
        if (!ticker) continue;
        insert.bindValue(0, ticker->id);
        insert.bindValue(1, quote.fetchedAt);
        insert.bindValue(2, quote.name);
        insert.bindValue(3, quote.price);
        insert.bindValue(4, quote.change);
        insert.bindValue(5, quote.percent);
        insert.bindValue(6, quote.currency);
        insert.bindValue(7, quote.state);
        insert.bindValue(8, quote.dayHigh);
        insert.bindValue(9, quote.dayLow);
        insert.bindValue(10, quote.volume);
        if (!insert.exec()) {
            db_.rollback();
            return nameFilled;
        }
        if (ticker->name.trimmed().isEmpty() && !quote.name.trimmed().isEmpty()) {
            fillName.bindValue(0, quote.name.trimmed());
            fillName.bindValue(1, QDateTime::currentSecsSinceEpoch());
            fillName.bindValue(2, ticker->id);
            fillName.bindValue(3, quote.name.trimmed());
            if (fillName.exec() && fillName.numRowsAffected() > 0)
                nameFilled = true;
        }
    }
    db_.commit();
    return nameFilled;
}

QHash<int, Quote> QuoteStore::latestQuotes() const
{
    QHash<int, Quote> result;
    if (!db_.isOpen()) return result;
    QSqlQuery query(db_);
    const bool ok = query.exec(QStringLiteral(
        "SELECT t.id, t.symbol, COALESCE(q.price, 0), COALESCE(q.change, 0), "
        "COALESCE(q.percent, 0), COALESCE(q.currency, ''), COALESCE(q.state, ''), "
        "COALESCE(q.day_high, 0), COALESCE(q.day_low, 0), COALESCE(q.volume, 0), "
        "COALESCE(q.fetched_at, 0), COALESCE(q.name, t.name) "
        "FROM tickers t LEFT JOIN quotes q ON q.ticker_id = t.id "
        "AND q.fetched_at = (SELECT MAX(q2.fetched_at) FROM quotes q2 "
        "WHERE q2.ticker_id = t.id)"));
    if (!ok) return result;
    while (query.next()) {
        Quote quote;
        quote.tickerId = query.value(0).toInt();
        quote.symbol = query.value(1).toString();
        quote.price = query.value(2).toDouble();
        quote.change = query.value(3).toDouble();
        quote.percent = query.value(4).toDouble();
        quote.currency = query.value(5).toString();
        quote.state = query.value(6).toString();
        quote.dayHigh = query.value(7).toDouble();
        quote.dayLow = query.value(8).toDouble();
        quote.volume = query.value(9).toDouble();
        quote.fetchedAt = query.value(10).toLongLong();
        quote.name = query.value(11).toString();
        result.insert(quote.tickerId, quote);
    }
    return result;
}

bool QuoteStore::saveCandles(int tickerId, const QString& interval,
                             const QVector<Candle>& candles,
                             const QString& defaultSource)
{
    if (!db_.isOpen() || candles.isEmpty()) return false;
    if (!db_.transaction()) return false;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO candles "
        "(ticker_id, interval, ts, open, high, low, close, adj_close, "
        " volume, source, fetched_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    for (const Candle& candle : candles) {
        query.bindValue(0, tickerId);
        query.bindValue(1, interval);
        query.bindValue(2, candle.ts);
        query.bindValue(3, candle.open);
        query.bindValue(4, candle.high);
        query.bindValue(5, candle.low);
        query.bindValue(6, candle.close);
        query.bindValue(7, candle.adjClose > 0.0 ? candle.adjClose : candle.close);
        query.bindValue(8, candle.volume);
        query.bindValue(9, candle.source.isEmpty() ? defaultSource : candle.source);
        query.bindValue(10, candle.fetchedAt > 0 ? candle.fetchedAt : now);
        if (!query.exec()) {
            db_.rollback();
            return false;
        }
    }
    return db_.commit();
}

bool QuoteStore::appendCandles(int tickerId, const QString& interval,
                               const QVector<Candle>& candles,
                               const QString& defaultSource, int* inserted,
                               int* skipped, QString* error)
{
    if (inserted) *inserted = 0;
    if (skipped) *skipped = 0;
    if (!db_.isOpen()) {
        if (error) *error = QStringLiteral("Database is not open");
        return false;
    }
    if (candles.isEmpty()) return true;
    if (!db_.transaction()) {
        if (error) *error = db_.lastError().text();
        return false;
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    int insertedRows = 0;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO candles "
        "(ticker_id, interval, ts, open, high, low, close, adj_close, "
        " volume, source, fetched_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    for (const Candle& candle : candles) {
        query.bindValue(0, tickerId);
        query.bindValue(1, interval);
        query.bindValue(2, candle.ts);
        query.bindValue(3, candle.open);
        query.bindValue(4, candle.high);
        query.bindValue(5, candle.low);
        query.bindValue(6, candle.close);
        query.bindValue(7, candle.adjClose > 0.0 ? candle.adjClose : candle.close);
        query.bindValue(8, candle.volume);
        query.bindValue(9, candle.source.isEmpty() ? defaultSource : candle.source);
        query.bindValue(10, candle.fetchedAt > 0 ? candle.fetchedAt : now);
        if (!query.exec()) {
            if (error) *error = sqlError(query);
            db_.rollback();
            return false;
        }
        insertedRows += query.numRowsAffected();
    }
    if (!db_.commit()) {
        if (error) *error = db_.lastError().text();
        return false;
    }
    if (inserted) *inserted = insertedRows;
    if (skipped) *skipped = candles.size() - insertedRows;
    return true;
}

QVector<Candle> QuoteStore::candles(int tickerId, const QString& interval) const
{
    QVector<Candle> result;
    if (!db_.isOpen()) return result;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "SELECT ts, open, high, low, close, adj_close, volume, source, fetched_at "
        "FROM candles WHERE ticker_id = ? AND interval = ? ORDER BY ts"));
    query.addBindValue(tickerId);
    query.addBindValue(interval);
    if (!query.exec()) return result;
    while (query.next()) {
        Candle candle;
        candle.ts = query.value(0).toLongLong();
        candle.open = query.value(1).toDouble();
        candle.high = query.value(2).toDouble();
        candle.low = query.value(3).toDouble();
        candle.close = query.value(4).toDouble();
        candle.adjClose = query.value(5).isNull() ? candle.close : query.value(5).toDouble();
        candle.volume = query.value(6).toDouble();
        candle.source = query.value(7).toString();
        candle.fetchedAt = query.value(8).toLongLong();
        result.append(candle);
    }
    return result;
}

bool QuoteStore::saveCorporateActions(int tickerId,
                                      const QVector<CorporateAction>& actions)
{
    if (!db_.isOpen() || actions.isEmpty()) return true;
    if (!db_.transaction()) return false;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO corporate_actions (ticker_id, ts, kind, value) "
        "VALUES (?, ?, ?, ?)"));
    for (const CorporateAction& action : actions) {
        query.bindValue(0, tickerId);
        query.bindValue(1, action.ts);
        query.bindValue(2, action.kind);
        query.bindValue(3, action.value);
        if (!query.exec()) {
            db_.rollback();
            return false;
        }
    }
    return db_.commit();
}

QVector<CorporateAction> QuoteStore::corporateActions(int tickerId) const
{
    QVector<CorporateAction> result;
    if (!db_.isOpen()) return result;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "SELECT ts, kind, value FROM corporate_actions "
        "WHERE ticker_id = ? ORDER BY ts"));
    query.addBindValue(tickerId);
    if (!query.exec()) return result;
    while (query.next()) {
        CorporateAction action;
        action.ts = query.value(0).toLongLong();
        action.kind = query.value(1).toString();
        action.value = query.value(2).toDouble();
        result.append(action);
    }
    return result;
}

DataQuality QuoteStore::quality(int tickerId, const QString& interval) const
{
    DataQuality quality;
    quality.interval = interval;
    if (!db_.isOpen()) return quality;
    {
        QSqlQuery query(db_);
        query.prepare(QStringLiteral(
            "SELECT COUNT(*), MIN(ts), MAX(ts), "
            "SUM(CASE WHEN adj_close IS NOT NULL AND adj_close > 0 THEN 1 ELSE 0 END), "
            "MAX(fetched_at) FROM candles WHERE ticker_id = ? AND interval = ?"));
        query.addBindValue(tickerId);
        query.addBindValue(interval);
        if (query.exec() && query.next()) {
            quality.rows = query.value(0).toInt();
            quality.firstTs = query.value(1).toLongLong();
            quality.lastTs = query.value(2).toLongLong();
            quality.adjRows = query.value(3).toInt();
            quality.lastFetched = query.value(4).toLongLong();
        }
    }
    {
        QSqlQuery query(db_);
        query.prepare(QStringLiteral(
            "SELECT DISTINCT source FROM candles "
            "WHERE ticker_id = ? AND interval = ? AND source <> '' ORDER BY source"));
        query.addBindValue(tickerId);
        query.addBindValue(interval);
        if (query.exec()) {
            while (query.next())
                quality.sources << query.value(0).toString();
        }
    }
    {
        QSqlQuery query(db_);
        query.prepare(QStringLiteral(
            "SELECT COUNT(*) FROM corporate_actions WHERE ticker_id = ?"));
        query.addBindValue(tickerId);
        if (query.exec() && query.next())
            quality.actions = query.value(0).toInt();
    }
    return quality;
}

int QuoteStore::pruneQuotes(qint64 olderThanTs)
{
    if (!db_.isOpen() || olderThanTs <= 0) return 0;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral("DELETE FROM quotes WHERE fetched_at < ?"));
    query.addBindValue(olderThanTs);
    if (!query.exec()) return 0;
    return query.numRowsAffected();
}

bool QuoteStore::backupDatabase(const QString& path, QString* error)
{
    if (!db_.isOpen()) {
        if (error) *error = QStringLiteral("Database is not open");
        return false;
    }
    const QString target = QFileInfo(path).absoluteFilePath();
    if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
        if (error) *error = QStringLiteral("Cannot create destination directory");
        return false;
    }
    if (QFile::exists(target) && !QFile::remove(target)) {
        if (error) *error = QStringLiteral("Cannot overwrite %1").arg(target);
        return false;
    }
    QString escaped = target;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
    QSqlQuery query(db_);
    if (!query.exec(QStringLiteral("VACUUM INTO '%1'").arg(escaped))) {
        if (error) *error = sqlError(query);
        return false;
    }
    return true;
}

QString QuoteStore::setting(const QString& key, const QString& fallback) const
{
    if (!db_.isOpen()) return fallback;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral("SELECT value FROM settings WHERE key = ?"));
    query.addBindValue(key);
    if (!query.exec() || !query.next()) return fallback;
    return query.value(0).toString();
}

bool QuoteStore::setSetting(const QString& key, const QString& value)
{
    if (!db_.isOpen()) return false;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO settings (key, value) VALUES (?, ?)"));
    query.addBindValue(key);
    query.addBindValue(value);
    return query.exec();
}

bool QuoteStore::removeSetting(const QString& key)
{
    if (!db_.isOpen()) return false;
    QSqlQuery query(db_);
    query.prepare(QStringLiteral("DELETE FROM settings WHERE key = ?"));
    query.addBindValue(key);
    return query.exec();
}
