// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonObject>
#include <QTableView>
#include <QTableWidget>
#include <QDir>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QTextStream>
#include <QWheelEvent>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTimer>
#include <cmath>
#include <cstdio>

#include "chart_view.h"
#include "comparison_chart.h"
#include "csv_io.h"
#include "hay_client.h"
#include "hayashi_widget.h"
#include "load_directive.h"
#include "quote_service.h"
#include "quote_store.h"
#include "quote_watch_widget.h"
#include "ticker_model.h"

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
        CHECK(store.schemaVersion() == 4, "migration sets schema version");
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
        CHECK(store.schemaVersion() == 4, "v2 migrated to v4");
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

        // Panel export (wide aligned) and ticker-list import.
        const QString panelPath = temp.filePath(QStringLiteral("panel.csv"));
        CHECK(service.exportPanelCsv(panelPath, true, &error), "export aligned panel");
        QFile panelFile(panelPath);
        CHECK(panelFile.open(QIODevice::ReadOnly), "panel file exists");
        const QString panelText = QString::fromUtf8(panelFile.readAll());
        CHECK(panelText.startsWith(QStringLiteral("date,MSFT\n")) &&
                  panelText.contains(QStringLiteral("2000-01-01")),
              "panel header and aligned dates");
        panelFile.close();

        const QString tickerListPath = temp.filePath(QStringLiteral("tickers.csv"));
        QFile tickerList(tickerListPath);
        CHECK(tickerList.open(QIODevice::WriteOnly | QIODevice::Truncate),
              "write ticker list");
        tickerList.write("symbol\nIBM\nBAD SYM\nIBM\nORCL\n");
        tickerList.close();
        int listAdded = 0;
        int listSkipped = 0;
        CHECK(service.importWatchlistCsv(tickerListPath, false, &listAdded, &listSkipped,
                                         &error),
              "import ticker list");
        CHECK(listAdded == 2 && listSkipped == 2, "ticker list counts");

        // Comparison series normalized to 100 at a common start date.
        const auto makeCsv = [&](const QString& name, const QString& content) {
            const QString path = temp.filePath(name);
            QFile f(path);
            f.open(QIODevice::WriteOnly | QIODevice::Truncate);
            f.write(content.toUtf8());
            f.close();
            return path;
        };
        const int ibmId = service.tickers().isEmpty()
                              ? -1
                              : [&]() {
                                    for (const Ticker& t : service.tickers())
                                        if (t.symbol == QLatin1String("IBM")) return t.id;
                                    return -1;
                                }();
        const int orclId = [&]() {
            for (const Ticker& t : service.tickers())
                if (t.symbol == QLatin1String("ORCL")) return t.id;
            return -1;
        }();
        CHECK(ibmId > 0 && orclId > 0, "imported tickers present");
        const QString ibmCsv = makeCsv(QStringLiteral("ibm.csv"),
            "date,close,adj_close,volume\n2020-01-01,10,10,1\n2020-01-02,20,20,1\n2020-01-03,30,30,1\n2020-01-04,33,33,1\n");
        const QString orclCsv = makeCsv(QStringLiteral("orcl.csv"),
            "date;close;adj_close;volume\n2020-01-02;100;100;1\n2020-01-03;50;50;1\n2020-01-04;60;60;1\n");
        int imp = 0;
        CHECK(service.importCandlesCsv(ibmId, ibmCsv, &imp, &skipped, &error) && imp == 4,
              "import IBM candles");
        CHECK(service.importCandlesCsv(orclId, orclCsv, &imp, &skipped, &error) && imp == 3,
              "import ORCL candles with semicolon");
        qint64 cmpStart = 0, cmpEnd = 0;
        const QVector<ComparisonSeries> cmp =
            service.comparisonSeries({QStringLiteral("IBM"), QStringLiteral("ORCL")},
                                     QStringLiteral("all"), false, &cmpStart, &cmpEnd);
        CHECK(cmp.size() == 2, "comparison series count");
        if (cmp.size() == 2) {
            CHECK(cmp.size() == 2 &&
                      cmp.at(0).points.size() == 3 && cmp.at(1).points.size() == 3 &&
                      std::abs(cmp.at(0).points.first().value - 100.0) < 1e-9 &&
                      std::abs(cmp.at(1).points.first().value - 100.0) < 1e-9,
                  "normalized base 100 at common start");
            CHECK(std::abs(cmp.at(0).points.last().value - 165.0) < 1e-9 &&
                      std::abs(cmp.at(1).points.last().value - 60.0) < 1e-9,
                  "normalized end values align by date");
            CHECK(std::abs(cmp.at(0).points.last().raw - 33.0) < 1e-9 &&
                      std::abs(cmp.at(1).points.last().raw - 60.0) < 1e-9,
                  "comparison keeps raw prices alongside normalized index");
        }
        const QString report = service.qualityReport(ibmId);
        CHECK(report.contains(QStringLiteral("Stored candles: 4")) &&
                  report.contains(QStringLiteral("missing weekdays")) &&
                  report.contains(QStringLiteral("Sources: csv")),
              "quality report contains coverage and gaps");
        QString benchmark;
        const QVector<ComparisonStats> stats =
            service.comparisonStats({QStringLiteral("IBM"), QStringLiteral("ORCL")},
                                    QStringLiteral("all"), false, &benchmark);
        CHECK(stats.size() == 2 && benchmark == QLatin1String("IBM") &&
                  std::abs(stats.at(0).totalReturnPct - 65.0) < 1e-6 &&
                  std::abs(stats.at(1).totalReturnPct + 40.0) < 1e-6,
              "comparison stats cumulative returns from common start");
        CHECK(std::abs(stats.at(0).maxDrawdownPct) < 1e-9 &&
                  std::abs(stats.at(1).maxDrawdownPct + 50.0) < 1e-6,
              "comparison stats max drawdown");
        CHECK(stats.at(0).annualizedVolPct > 0.0 &&
                  stats.at(1).annualizedVolPct > stats.at(0).annualizedVolPct,
              "comparison stats annualized volatility");
        CHECK(stats.at(1).hasBeta && stats.at(1).beta < -2.0 &&
                  stats.at(1).correlation < -0.99,
              "comparison stats beta and correlation vs benchmark");

        // @LOAD directive preprocessing.
        {
            const HayashiLoadResult r = preprocessHayashiLoads(
                QStringLiteral("df = @LOAD(MSFT)"), &service);
            CHECK(r.ok && r.script == QLatin1String("df = __qw_load_1") &&
                      r.inputs.contains(QStringLiteral("__qw_load_1")) &&
                      !r.info.isEmpty(),
                  "@LOAD single ticker preprocessed");
            const QJsonObject envelope =
                r.inputs.value(QStringLiteral("__qw_load_1")).toObject()
                    .value(QStringLiteral("value")).toObject();
            CHECK(envelope.value(QStringLiteral("kind")).toString() ==
                          QLatin1String("dataframe") &&
                      envelope.value(QStringLiteral("n")).toInt() == 2,
                  "@LOAD envelope has stored rows");
            const QJsonArray cols = envelope.value(QStringLiteral("columns")).toArray();
            CHECK(cols.size() == 7 &&
                      cols.at(0).toObject().value(QStringLiteral("name")).toString() ==
                          QLatin1String("date") &&
                      cols.at(4).toObject().value(QStringLiteral("name")).toString() ==
                          QLatin1String("close") &&
                      cols.at(5).toObject().value(QStringLiteral("name")).toString() ==
                          QLatin1String("adj_close"),
                  "@LOAD default columns");
            const QJsonArray adjValues =
                cols.at(5).toObject().value(QStringLiteral("values")).toArray();
            CHECK(std::abs(adjValues.at(0).toDouble() - 9.75) < 1e-9,
                  "@LOAD uses adjusted close values");

            const HayashiLoadResult window = preprocessHayashiLoads(
                QStringLiteral("x = @LOAD(IBM, start=2020-01-02, end=2020-01-03, "
                               "fields=[date, adj_close])"), &service);
            CHECK(window.ok, "@LOAD date/fields options accepted");
            const QJsonObject winEnv =
                window.inputs.value(QStringLiteral("__qw_load_1")).toObject()
                    .value(QStringLiteral("value")).toObject();
            CHECK(winEnv.value(QStringLiteral("n")).toInt() == 2 &&
                      winEnv.value(QStringLiteral("columns")).toArray().size() == 2 &&
                      winEnv.value(QStringLiteral("columns")).toArray().at(1)
                              .toObject().value(QStringLiteral("values")).toArray()
                              .at(0).toDouble() == 20.0,
                  "@LOAD filters dates and projects fields");

            const HayashiLoadResult mid = preprocessHayashiLoads(
                QStringLiteral("f(@LOAD(MSFT))"), &service);
            CHECK(mid.ok && mid.script == QLatin1String("f(__qw_load_1)") &&
                      mid.inputs.size() == 1,
                  "@LOAD works inside expressions");

            const HayashiLoadResult untouched = preprocessHayashiLoads(
                QStringLiteral("print(\"@LOAD(MSFT)\")\n// @LOAD(MSFT)\n"), &service);
            CHECK(untouched.ok && untouched.inputs.isEmpty() &&
                      untouched.script.contains(QStringLiteral("@LOAD(MSFT)")),
                  "@LOAD ignored in strings and comments");

            const HayashiLoadResult multi = preprocessHayashiLoads(
                QStringLiteral("d = @LOAD([IBM, ORCL], fields=[date, close])"),
                &service);
            CHECK(multi.ok, "@LOAD multiple tickers long form");
            const QJsonObject multiEnv =
                multi.inputs.value(QStringLiteral("__qw_load_1")).toObject()
                    .value(QStringLiteral("value")).toObject();
            const QJsonArray multiCols =
                multiEnv.value(QStringLiteral("columns")).toArray();
            CHECK(multiEnv.value(QStringLiteral("n")).toInt() == 7 &&
                      multiCols.size() == 3 &&
                      multiCols.at(0).toObject().value(QStringLiteral("name")).toString() ==
                          QLatin1String("ticker"),
                  "@LOAD multiple tickers adds ticker column");

            const HayashiLoadResult wideRes = preprocessHayashiLoads(
                QStringLiteral("p = @LOAD([IBM, ORCL], wide=true, fields=[close])"),
                &service);
            CHECK(wideRes.ok, "@LOAD wide panel");
            const QJsonObject wideEnv =
                wideRes.inputs.value(QStringLiteral("__qw_load_1")).toObject()
                    .value(QStringLiteral("value")).toObject();
            const QJsonArray wideCols = wideEnv.value(QStringLiteral("columns")).toArray();
            CHECK(wideEnv.value(QStringLiteral("n")).toInt() == 3 &&
                      wideCols.size() == 3 &&
                      wideCols.at(1).toObject().value(QStringLiteral("name")).toString() ==
                          QLatin1String("IBM_close") &&
                      wideCols.at(2).toObject().value(QStringLiteral("name")).toString() ==
                          QLatin1String("ORCL_close"),
                  "@LOAD wide aligns common dates with ticker_field columns");

            const HayashiLoadResult badTicker =
                preprocessHayashiLoads(QStringLiteral("@LOAD(NOPE)"), &service);
            CHECK(!badTicker.ok &&
                      badTicker.error.contains(QStringLiteral("not in the watchlist")),
                  "@LOAD rejects unknown ticker");
            const HayashiLoadResult badWide =
                preprocessHayashiLoads(QStringLiteral("@LOAD(MSFT, wide=true)"), &service);
            CHECK(!badWide.ok, "@LOAD wide requires multiple tickers");
            const HayashiLoadResult badDate = preprocessHayashiLoads(
                QStringLiteral("@LOAD(MSFT, start=2020-99-01)"), &service);
            CHECK(!badDate.ok, "@LOAD rejects invalid dates");
        }

        // @APPEND preprocessing and additive persistence.
        {
            const HayashiLoadResult appendPre = preprocessHayashiLoads(
                QStringLiteral("res = @LOAD(MSFT)\n@APPEND(res, ticker=NEWX)"),
                &service);
            CHECK(appendPre.ok &&
                      appendPre.outputs == QStringList{QStringLiteral("__qw_append_1")} &&
                      appendPre.appends.size() == 1 &&
                      appendPre.appends.first().ticker == QLatin1String("NEWX") &&
                      appendPre.appends.first().interval == QLatin1String("1d") &&
                      appendPre.appends.first().source == QLatin1String("hay") &&
                      appendPre.script.contains(
                          QStringLiteral("__qw_append_1 = (res)")),
                  "@APPEND preprocessed into output variable");

            const HayashiLoadResult appendNested = preprocessHayashiLoads(
                QStringLiteral("@APPEND(@LOAD(MSFT), ticker=NEST)"), &service);
            CHECK(appendNested.ok && appendNested.appends.size() == 1 &&
                      appendNested.inputs.size() == 1 &&
                      appendNested.script.contains(
                          QStringLiteral("__qw_append_1 = (__qw_load_1)")),
                  "@APPEND supports nested @LOAD expression");

            const HayashiLoadResult appendBad = preprocessHayashiLoads(
                QStringLiteral("@APPEND(res)"), &service);
            CHECK(!appendBad.ok && appendBad.error.contains(QStringLiteral("ticker=")),
                  "@APPEND requires ticker");
            const HayashiLoadResult appendBadInterval = preprocessHayashiLoads(
                QStringLiteral("@APPEND(res, ticker=X, interval=2m)"), &service);
            CHECK(!appendBadInterval.ok, "@APPEND rejects invalid interval");
            const HayashiLoadResult appendEmbedded = preprocessHayashiLoads(
                QStringLiteral("x = @APPEND(res, ticker=X)"), &service);
            CHECK(!appendEmbedded.ok, "@APPEND must be standalone");

            auto makeAppendEnvelope = [](const QJsonArray& dates,
                                         const QJsonArray& closes,
                                         const QJsonArray& highs,
                                         const QJsonArray& lows) {
                QJsonArray cols;
                cols.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("date")},
                                        {QStringLiteral("type"), QStringLiteral("string")},
                                        {QStringLiteral("values"), dates}});
                cols.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("close")},
                                        {QStringLiteral("type"), QStringLiteral("float")},
                                        {QStringLiteral("values"), closes}});
                cols.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("high")},
                                        {QStringLiteral("type"), QStringLiteral("float")},
                                        {QStringLiteral("values"), highs}});
                cols.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("low")},
                                        {QStringLiteral("type"), QStringLiteral("float")},
                                        {QStringLiteral("values"), lows}});
                return QJsonObject{{QStringLiteral("kind"), QStringLiteral("dataframe")},
                                   {QStringLiteral("n"), dates.size()},
                                   {QStringLiteral("columns"), cols}};
            };
            const QJsonObject firstEnvelope = makeAppendEnvelope(
                QJsonArray{QStringLiteral("2024-01-02"), QStringLiteral("2024-01-03")},
                QJsonArray{10.0, 11.0}, QJsonArray{12.0, 12.0},
                QJsonArray{9.0, 10.0});
            int inserted = 0;
            int skippedRows = 0;
            CHECK(service.appendScriptDataFrame(firstEnvelope, QStringLiteral("NEWX"),
                                                QStringLiteral("1d"), QStringLiteral("hay"),
                                                &inserted, &skippedRows, &error),
                  "@APPEND persists script DataFrame");
            CHECK(inserted == 2 && skippedRows == 0, "@APPEND inserted new rows");
            const auto newx = service.tickerBySymbol(QStringLiteral("NEWX"));
            CHECK(newx && !newx->watched &&
                      service.tickers(false, true).size() > 0 &&
                      [&]() {
                          for (const Ticker& t : service.tickers(false, true))
                              if (t.symbol == QLatin1String("NEWX")) return false;
                          return true;
                      }(),
                  "@APPEND creates base ticker outside watchlist");
            const QVector<Candle> appended = service.storedCandles(newx->id, QStringLiteral("1d"));
            CHECK(appended.size() == 2 && appended.first().close == 10.0 &&
                      appended.first().source == QLatin1String("hay"),
                  "@APPEND rows stored with source provenance");
            CHECK(service.quality(newx->id, QStringLiteral("all")).sources.contains(
                      QStringLiteral("hay")),
                  "@APPEND appears in quality report sources");

            // Existing timestamps are never overwritten.
            const QJsonObject overwriteEnvelope = makeAppendEnvelope(
                QJsonArray{QStringLiteral("2024-01-02"), QStringLiteral("2024-01-04")},
                QJsonArray{999.0, 12.0}, QJsonArray{1000.0, 13.0},
                QJsonArray{998.0, 11.0});
            inserted = 0;
            skippedRows = 0;
            CHECK(service.appendScriptDataFrame(overwriteEnvelope, QStringLiteral("NEWX"),
                                                QStringLiteral("1d"), QStringLiteral("hay"),
                                                &inserted, &skippedRows, &error),
                  "@APPEND second batch");
            CHECK(inserted == 1 && skippedRows == 1,
                  "@APPEND skips existing timestamp");
            CHECK(service.storedCandles(newx->id, QStringLiteral("1d")).first().close == 10.0,
                  "@APPEND never overwrites existing rows");

            // Invalid OHLC rows are skipped.
            const QJsonObject invalidEnvelope = makeAppendEnvelope(
                QJsonArray{QStringLiteral("2024-01-05"), QStringLiteral("2024-01-08")},
                QJsonArray{20.0, 21.0}, QJsonArray{19.0, 22.0},
                QJsonArray{18.0, 20.0});
            inserted = 0;
            skippedRows = 0;
            CHECK(service.appendScriptDataFrame(invalidEnvelope, QStringLiteral("NEWX"),
                                                QStringLiteral("1d"), QStringLiteral("hay"),
                                                &inserted, &skippedRows, &error),
                  "@APPEND skips invalid rows");
            CHECK(inserted == 1 && skippedRows == 1, "@APPEND invalid row counted");

            // @LOAD can read a base-only ticker too.
            const HayashiLoadResult readHidden = preprocessHayashiLoads(
                QStringLiteral("h = @LOAD(NEWX)"), &service);
            CHECK(readHidden.ok, "@/LOAD reads tickers outside watchlist");

            // Promoting via Add ticker keeps stored data and adds to watchlist.
            const int promotedId = service.addTicker(QStringLiteral("NEWX"),
                                                     QStringLiteral("New X"), QString(),
                                                     false, &error);
            CHECK(promotedId == newx->id, "Add promotes base ticker");
            const auto watched = service.tickerBySymbol(QStringLiteral("NEWX"));
            CHECK(watched && watched->watched && watched->name == QLatin1String("New X") &&
                      service.storedCandles(promotedId, QStringLiteral("1d")).size() == 4,
                  "promoted ticker keeps candles and enters watchlist");
        }

        // Hayashi runtime integration (skipped if hay-server is unavailable).
        if (HayClient::isAvailable()) {
            HayClient hc;
            CHECK(hc.start(), "start hay-server client");
            auto runSync = [&hc](const QString& source, const QJsonObject& inputs,
                                 const QStringList& outputs, QJsonObject* result,
                                 QString* error) {
                QEventLoop loop;
                QTimer guard;
                guard.setSingleShot(true);
                QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
                hc.execute(source, inputs, outputs,
                           [&](const QJsonObject& r, const QString& e) {
                               *result = r;
                               *error = e;
                               loop.quit();
                           });
                guard.start(15000);
                loop.exec();
            };
            QJsonObject result;
            QString error;
            runSync(QStringLiteral("let z = 41\nprint(z + 1)"), {}, {}, &result, &error);
            CHECK(error.isEmpty() &&
                      result.value(QStringLiteral("output")).toString().contains(
                          QLatin1String("42")) &&
                      result.value(QStringLiteral("error")).toString().isEmpty(),
                  "hay-server runs script and captures output");
            runSync(QStringLiteral("print(z + 2)"), {}, {}, &result, &error);
            CHECK(error.isEmpty() &&
                      result.value(QStringLiteral("output")).toString().contains(
                          QLatin1String("43")),
                  "hay-server session persists variables");
            const HayashiLoadResult loaded = preprocessHayashiLoads(
                QStringLiteral("df = @LOAD(MSFT)\nprint(df)"), &service);
            CHECK(loaded.ok, "preprocess @LOAD for hay-server");
            runSync(loaded.script, loaded.inputs, loaded.outputs, &result, &error);
            CHECK(error.isEmpty() &&
                      result.value(QStringLiteral("error")).toString().isEmpty() &&
                      result.value(QStringLiteral("output")).toString().contains(
                          QLatin1String("10.50")),
                  "@LOAD dataframe executes inside hay-server");
            const HayashiLoadResult appendLoaded = preprocessHayashiLoads(
                QStringLiteral("res = @LOAD(MSFT)\n@APPEND(res, ticker=HPIPE)"),
                &service);
            CHECK(appendLoaded.ok, "preprocess @APPEND for hay-server");
            runSync(appendLoaded.script, appendLoaded.inputs, appendLoaded.outputs,
                    &result, &error);
            CHECK(error.isEmpty() &&
                      result.value(QStringLiteral("error")).toString().isEmpty() &&
                      result.value(QStringLiteral("outputs")).toObject().contains(
                          QStringLiteral("__qw_append_1")),
                  "hay-server returns @APPEND output DataFrame");
            const QJsonObject appendEnvelope =
                result.value(QStringLiteral("outputs")).toObject()
                    .value(QStringLiteral("__qw_append_1")).toObject();
            int pipeInserted = 0;
            int pipeSkipped = 0;
            CHECK(service.appendScriptDataFrame(appendEnvelope, QStringLiteral("HPIPE"),
                                                QStringLiteral("1d"), QStringLiteral("hay"),
                                                &pipeInserted, &pipeSkipped, &error) &&
                      pipeInserted == 2,
                  "@APPEND output persisted end-to-end");
            hc.stop();
        }

        HayashiWidget hayashi(&service);
        hayashi.resize(900, 500);
        hayashi.show();
        app.processEvents();
        CHECK(hayashi.findChild<QPlainTextEdit*>() != nullptr,
              "Hayashi tab widget smoke");
        hayashi.close();

        // Widget smoke test (offscreen).
        QuoteWatchWidget widget(&service);
        widget.resize(1000, 600);
        widget.show();
        app.processEvents();
        CHECK(widget.selectTicker(id), "widget selects ticker");
        app.processEvents();
        auto* chart = widget.findChild<ChartView*>();
        CHECK(chart != nullptr, "widget contains chart view");
        // Zoom preservation across same-context updates.
        QVector<Candle> many;
        for (int i = 0; i < 120; ++i) {
            Candle row;
            row.ts = 1000000 + i * 86400;
            row.open = row.low = 100.0 + i;
            row.high = row.open + 1.0;
            row.close = row.open + 0.5;
            row.adjClose = row.close;
            many.append(row);
        }
        chart->setCandles(many, QStringLiteral("all"));
        chart->resize(600, 400);
        QWheelEvent wheel(QPointF(300, 200), QPointF(300, 200), QPoint(0, 0),
                          QPoint(0, 480), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(chart, &wheel);
        const int zoomCount = chart->visibleCount();
        CHECK(zoomCount < many.size(), "wheel zooms chart view");
        many.append(many.last());
        chart->setCandles(many, QStringLiteral("all"));
        CHECK(chart->visibleCount() == zoomCount, "same-range update preserves zoom");
        chart->setCandles(many, QStringLiteral("1y"));
        CHECK(chart->visibleCount() == many.size(), "range change resets chart view");
        auto* table = widget.findChild<QTableView*>();
        CHECK(table != nullptr, "widget contains watchlist table");
        CHECK(table->selectionMode() == QAbstractItemView::ExtendedSelection,
              "watchlist supports multi-selection");
        QAbstractItemModel* tableModel = table->model();
        int ibmRow = -1;
        int orclRow = -1;
        for (int r = 0; r < tableModel->rowCount(); ++r) {
            const QString symbol = tableModel->index(r, TickerTableModel::SymbolColumn).data().toString();
            if (symbol == QLatin1String("IBM")) ibmRow = r;
            if (symbol == QLatin1String("ORCL")) orclRow = r;
        }
        CHECK(ibmRow >= 0 && orclRow >= 0, "multi-selection rows found");
        table->selectionModel()->setCurrentIndex(
            tableModel->index(ibmRow, 0),
            QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        table->selectionModel()->select(
            tableModel->index(orclRow, 0),
            QItemSelectionModel::Select | QItemSelectionModel::Rows);
        app.processEvents();
        auto* comparison = widget.findChild<ComparisonChart*>();
        CHECK(comparison != nullptr && comparison->isVisible(),
              "multi-selection switches plot to comparison chart");
        CHECK(comparison && comparison->seriesCount() == 2,
              "comparison chart plots the selected tickers");
        auto* summary = widget.findChild<QTableWidget*>(QStringLiteral("comparisonSummaryTable"));
        CHECK(summary != nullptr && summary->isVisible() && summary->rowCount() == 2 &&
                  summary->columnCount() == 6 &&
                  summary->item(0, 1)->text().contains(QLatin1Char('%')),
              "multi-selection shows comparison summary table");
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
