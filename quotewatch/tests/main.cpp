// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>

#include "chart_view.h"
#include "csv_io.h"
#include "quote_service.h"
#include "quote_store.h"
#include "quote_watch_widget.h"

#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL: %s\n", msg);                            \
            return 1;                                                           \
        }                                                                       \
        std::printf("PASS: %s\n", msg);                                         \
    } while (0)

static bool createLegacyDatabase(const QString& path)
{
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                QStringLiteral("legacy-setup"));
    db.setDatabaseName(path);
    if (!db.open()) return false;
    QSqlQuery query(db);
    bool ok = query.exec(QStringLiteral(
        "CREATE TABLE symbols (symbol TEXT PRIMARY KEY)")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE tickers (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                  "symbol TEXT NOT NULL UNIQUE COLLATE NOCASE,"
                  "name TEXT DEFAULT '', note TEXT DEFAULT '',"
                  "enabled INTEGER NOT NULL DEFAULT 1,"
                  "created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL)")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE quotes (ticker_id INTEGER NOT NULL,"
                  "fetched_at INTEGER NOT NULL, name TEXT, price REAL, change REAL,"
                  "percent REAL, currency TEXT, state TEXT, day_high REAL,"
                  "day_low REAL, volume REAL, PRIMARY KEY (ticker_id, fetched_at))")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE candles (ticker_id INTEGER NOT NULL,"
                  "interval TEXT NOT NULL, ts INTEGER NOT NULL, open REAL,"
                  "high REAL, low REAL, close REAL, volume REAL,"
                  "PRIMARY KEY (ticker_id, interval, ts))")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL)")) &&
              query.exec(QStringLiteral(
                  "INSERT INTO tickers (id, symbol, name, enabled, created_at, updated_at) "
                  "VALUES (1, 'AAPL', 'Apple', 1, 1, 1)")) &&
              query.exec(QStringLiteral(
                  "INSERT INTO candles VALUES (1, '1d', 100, 10, 12, 9, 11, 500)"));
    query.exec(QStringLiteral(
        "INSERT INTO settings (key, value) VALUES ('backfill:1', '123')"));
    db.close();
    db = QSqlDatabase();
    QSqlDatabase::removeDatabase(QStringLiteral("legacy-setup"));
    return ok;
}

static bool createBrokenV2Database(const QString& path)
{
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                QStringLiteral("v2-setup"));
    db.setDatabaseName(path);
    if (!db.open()) return false;
    QSqlQuery query(db);
    bool ok = query.exec(QStringLiteral(
        "CREATE TABLE tickers (id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "symbol TEXT NOT NULL UNIQUE COLLATE NOCASE,"
        "name TEXT DEFAULT '', note TEXT DEFAULT '',"
        "enabled INTEGER NOT NULL DEFAULT 1,"
        "created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL)")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE quotes (ticker_id INTEGER NOT NULL,"
                  "fetched_at INTEGER NOT NULL, name TEXT, price REAL, change REAL,"
                  "percent REAL, currency TEXT, state TEXT, day_high REAL,"
                  "day_low REAL, volume REAL, PRIMARY KEY (ticker_id, fetched_at))")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE candles (ticker_id INTEGER NOT NULL,"
                  "interval TEXT NOT NULL, ts INTEGER NOT NULL, open REAL,"
                  "high REAL, low REAL, close REAL, adj_close REAL, volume REAL,"
                  "source TEXT NOT NULL DEFAULT 'yahoo',"
                  "fetched_at INTEGER NOT NULL DEFAULT 0,"
                  "PRIMARY KEY (ticker_id, interval, ts))")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE corporate_actions (ticker_id INTEGER NOT NULL,"
                  "ts INTEGER NOT NULL, kind TEXT NOT NULL, value REAL NOT NULL,"
                  "PRIMARY KEY (ticker_id, kind, ts))")) &&
              query.exec(QStringLiteral(
                  "CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT NOT NULL)")) &&
              query.exec(QStringLiteral(
                  "INSERT INTO tickers (id, symbol, name, enabled, created_at, updated_at) "
                  "VALUES (1, 'MSFT', 'Microsoft', 1, 1, 1)")) &&
              query.exec(QStringLiteral(
                  "INSERT INTO candles VALUES "
                  "(1, '1d', 200, 10, 12, 9, 11, 11, 500, 'yahoo', 50)")) &&
              query.exec(QStringLiteral(
                  "INSERT INTO settings VALUES ('backfill:1', '123')")) &&
              query.exec(QStringLiteral("PRAGMA user_version = 2"));
    db.close();
    db = QSqlDatabase();
    QSqlDatabase::removeDatabase(QStringLiteral("v2-setup"));
    return ok;
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QTemporaryDir temp;
    CHECK(temp.isValid(), "temporary directory");

    // 1. Legacy database migration.
    const QString legacyPath = temp.filePath(QStringLiteral("legacy.db"));
    CHECK(createLegacyDatabase(legacyPath), "create legacy schema");
    {
        QuoteStore store;
        QString error;
        CHECK(store.open(legacyPath, &error), "open legacy database");
        CHECK(store.schemaVersion() == 3, "migration sets schema version");
        const QVector<Candle> migrated = store.candles(1, QStringLiteral("1d"));
        CHECK(migrated.size() == 1 && migrated.first().adjClose == 11.0 &&
                  migrated.first().source == QLatin1String("yahoo"),
              "legacy candles keep raw fallback and provenance");
        const DataQuality quality = store.quality(1, QStringLiteral("1d"));
        CHECK(quality.rows == 1 && quality.adjRows == 0 &&
                  quality.sources.contains(QStringLiteral("yahoo")),
              "legacy adjusted closes marked missing for refetch");
        CHECK(store.setting(QStringLiteral("backfill:1")).isEmpty(),
              "legacy backfill marker cleared");
    }
    {
        const QString v2Path = temp.filePath(QStringLiteral("v2.db"));
        CHECK(createBrokenV2Database(v2Path), "create v2 database");
        QuoteStore store;
        QString error;
        CHECK(store.open(v2Path, &error), "open v2 database");
        CHECK(store.schemaVersion() == 3, "v2 migrated to v3");
        const DataQuality quality = store.quality(1, QStringLiteral("1d"));
        CHECK(quality.rows == 1 && quality.adjRows == 0,
              "fake v2 adjusted close marked missing");
        CHECK(store.setting(QStringLiteral("backfill:1")).isEmpty(),
              "v2 backfill marker cleared");
    }
    {
        ChartPriceScale linear;
        linear.fit(1.0, 100.0, false);
        CHECK(!linear.logarithmic && linear.fractionOf(10.0) < 0.2,
              "linear scale keeps arithmetic mapping");
        ChartPriceScale logarithmic;
        logarithmic.fit(1.0, 100.0, true);
        CHECK(logarithmic.logarithmic &&
                  std::abs(logarithmic.fractionOf(10.0) - 0.5) < 1e-9,
              "log scale maps geometric mean to midpoint");
        const double a = logarithmic.valueAt(0, 3);
        const double b = logarithmic.valueAt(1, 3);
        const double c = logarithmic.valueAt(2, 3);
        CHECK(b > a && c > b && std::abs(b * b - a * c) < 1e-6 * b * b,
              "log ticks are geometrically spaced");
        ChartPriceScale fallback;
        fallback.fit(-5.0, 100.0, true);
        CHECK(!fallback.logarithmic, "log scale falls back for non-positive data");
    }

    // 2. CRUD, adjusted data, actions and cascade.
    const QString dbPath = temp.filePath(QStringLiteral("quotewatch.db"));
    {
        QuoteStore store;
        QString error;
        CHECK(store.open(dbPath, &error), "open new database");
        Ticker ticker;
        ticker.symbol = QStringLiteral(" msft ");
        ticker.name = QStringLiteral("Microsoft");
        ticker.note = QStringLiteral("test");
        const int id = store.addTicker(ticker, &error);
        CHECK(id > 0, "add ticker");
        const auto saved = store.ticker(id);
        CHECK(saved && saved->symbol == QLatin1String("MSFT"), "symbol normalized");

        Candle candle;
        candle.ts = 1000;
        candle.open = candle.high = candle.low = candle.close = 100.0;
        candle.adjClose = 95.0;
        candle.volume = 1000.0;
        CHECK(store.saveCandles(id, QStringLiteral("1d"), {candle}), "save adjusted candle");
        const QVector<Candle> loaded = store.candles(id, QStringLiteral("1d"));
        CHECK(loaded.size() == 1 && loaded.first().adjClose == 95.0 &&
                  loaded.first().source == QLatin1String("yahoo"),
              "adjusted close and source stored");

        CorporateAction dividend;
        dividend.ts = 900;
        dividend.kind = QStringLiteral("dividend");
        dividend.value = 0.5;
        CorporateAction split;
        split.ts = 800;
        split.kind = QStringLiteral("split");
        split.value = 2.0;
        CHECK(store.saveCorporateActions(id, {dividend, split}), "save corporate actions");
        CHECK(store.corporateActions(id).size() == 2, "read corporate actions");
        const DataQuality quality = store.quality(id, QStringLiteral("1d"));
        CHECK(quality.rows == 1 && quality.adjRows == 1 && quality.actions == 2,
              "quality counts adjusted rows and actions");

        // Retention pruning.
        Quote oldQuote, newQuote;
        oldQuote.symbol = newQuote.symbol = QStringLiteral("MSFT");
        oldQuote.price = newQuote.price = 10.0;
        oldQuote.fetchedAt = 100;
        newQuote.fetchedAt = QDateTime::currentSecsSinceEpoch();
        store.saveQuotes({oldQuote, newQuote});
        CHECK(store.pruneQuotes(500) == 1, "prune quotes older than cutoff");
        CHECK(store.latestQuotes().value(id).fetchedAt == newQuote.fetchedAt,
              "recent quote kept after pruning");

        // Backup.
        const QString backupPath = temp.filePath(QStringLiteral("backup.db"));
        CHECK(store.backupDatabase(backupPath, &error), "backup database");
        CHECK(QFile::exists(backupPath), "backup file exists");

        // Symbol change clears candles/actions.
        Ticker renamed = *saved;
        renamed.symbol = QStringLiteral("AAPL");
        CHECK(store.updateTicker(renamed, &error), "rename ticker");
        CHECK(store.candles(id, QStringLiteral("1d")).isEmpty(), "rename clears candles");
        CHECK(store.corporateActions(id).isEmpty(), "rename clears actions");
        CHECK(store.deleteTicker(id, &error), "delete ticker");
        CHECK(store.tickers().isEmpty(), "ticker deleted");
    }

    // 3. CSV roundtrip and import/export through the service.
    {
        const QString csvPath = temp.filePath(QStringLiteral("msft.csv"));
        QVector<Candle> rows;
        Candle a;
        a.ts = 946684800;
        a.open = 10.0;
        a.high = 11.0;
        a.low = 9.5;
        a.close = 10.5;
        a.adjClose = 9.75;
        a.volume = 123456;
        a.source = QStringLiteral("csv");
        rows.append(a);
        Candle b = a;
        b.ts = 946771200;
        b.close = 11.0;
        b.adjClose = 10.5;
        rows.append(b);
        QString error;
        CHECK(writeCandlesCsv(csvPath, rows, &error), "write CSV");
        QVector<Candle> readBack;
        int skipped = 0;
        CHECK(readCandlesCsv(csvPath, &readBack, &skipped, &error), "read CSV");
        CHECK(readBack.size() == 2 && skipped == 0 &&
                  readBack.first().adjClose == 9.75 &&
                  readBack.first().volume == 123456,
              "CSV roundtrip preserves adjusted close and volume");

        QuoteService service;
        CHECK(service.start(dbPath, &error), "start service");
        const int id = service.addTicker(QStringLiteral("MSFT"), QString(), QString(),
                                         false, &error);
        CHECK(id > 0, "add disabled ticker");
        int imported = 0;
        CHECK(service.importCandlesCsv(id, csvPath, &imported, &skipped, &error),
              "import CSV via service");
        CHECK(imported == 2 && skipped == 0, "import count");
        const DataQuality quality = service.quality(id, QStringLiteral("all"));
        CHECK(quality.rows == 2 && quality.sources.contains(QStringLiteral("csv")),
              "imported candles persist with provenance");
        const QString exportedPath = temp.filePath(QStringLiteral("export.csv"));
        CHECK(service.exportCandlesCsv(id, QStringLiteral("all"), exportedPath, &error),
              "export CSV via service");
        QVector<Candle> exported;
        CHECK(readCandlesCsv(exportedPath, &exported, nullptr, &error) &&
                  exported.size() == 2,
              "exported CSV reads back");

        CHECK(service.pollIntervalSeconds() >= 6, "poll interval setting");
        service.setPollIntervalSeconds(45);
        CHECK(service.pollIntervalSeconds() == 45, "poll interval updated");
        service.setQuoteRetentionDays(7);
        CHECK(service.quoteRetentionDays() == 7, "quote retention updated");

        // Widget smoke test (offscreen).
        QuoteWatchWidget widget(&service);
        widget.resize(1000, 600);
        widget.show();
        app.processEvents();
        CHECK(widget.selectTicker(id), "widget selects ticker");
        app.processEvents();
        auto* chart = widget.findChild<ChartView*>();
        CHECK(chart != nullptr, "widget contains chart view");
        for (QCheckBox* box : widget.findChildren<QCheckBox*>()) {
            if (box->text() == QLatin1String("Adj")) box->setChecked(true);
            if (box->text() == QLatin1String("Log")) box->setChecked(true);
        }
        app.processEvents();
        CHECK(chart->adjusted() && chart->logScale(),
              "Adj and Log checkboxes drive the chart");
        widget.close();
        service.stop();
    }

    // 4. Backup opens with data.
    {
        QuoteStore store;
        QString error;
        CHECK(store.open(temp.filePath(QStringLiteral("backup.db")), &error),
              "open backup database");
        CHECK(store.tickers().size() == 1, "backup contains ticker");
        CHECK(store.candles(1, QStringLiteral("1d")).size() == 1,
              "backup contains migrated candles");
    }
    return 0;
}
