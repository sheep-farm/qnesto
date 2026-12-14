// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QDateTime>
#include <QDir>
#include <QObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QString>
#include <QTimer>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include "Stock.h"
#include "YahooFinance.h"

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_daemon.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::Daemon;
using qnesto::sdk::DaemonStop;
using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::register_daemons;

namespace {
constexpr int QUOTE_POLL_MS = 60 * 1000;
constexpr int HISTORY_POLL_MS = 15 * 60 * 1000;
constexpr const char *HISTORY_RANGE = "1y";

QStringList defaultSymbols()
{
    return {"BTC-USD", "AAPL", "MSFT", "NVDA", "GOOGL", "AMZN", "PETR4", "VALE3", "ITUB4"};
}
}

class StockDaemonController : public QObject {
    Q_OBJECT
public:
    explicit StockDaemonController(HostContext* ctx = nullptr, QObject* parent = nullptr)
        : QObject(parent), host(ctx) {
        yahoo = new YahooFinance(this);
        connect(yahoo, &YahooFinance::quoteUpdated, this, [this](const Stock& stock) {
            storeQuote(stock);
        });
        connect(yahoo, &YahooFinance::chartReady, this,
                [this](const QString& symbol, const QString& interval,
                       const QVariantList& values) {
                    storeHistory(symbol, interval, values);
                });
        connect(yahoo, &YahooFinance::busyChanged, this, [this](bool busy) {
            if (!busy) fetchNextChart();
        });
        connect(yahoo, &YahooFinance::fetchFinished, this, [this](bool ok, const QString& err) {
            if (!host) return;
            if (ok) {
                host->ensure_channel("stocks.quotes")
                    ->set_content(std::any(quotes));
            }
            host->ensure_channel("stocks.status")
                ->set_content(std::string(ok ? "ok" : "error") +
                              (err.isEmpty() ? "" : " " + err.toStdString()));
        });
    }

    HostContext* host = nullptr;
    YahooFinance* yahoo = nullptr;
    QTimer* quoteTimer = nullptr;
    QTimer* historyTimer = nullptr;
    QStringList symbols;
    QVariantList quotes;
    QStringList chartQueue;
    QSqlDatabase db;
    bool hasDb = false;

    [[=Daemon{"stockdaemon", 0}]]
    void start() {
        if (!host || !yahoo) return;
        host->ensure_channel("stocks.quotes");
        host->ensure_channel("stocks.status");

        if (openDatabase()) {
            loadSymbols();
        } else {
            symbols = defaultSymbols();
            publishStatus("error", dbError);
        }

        yahoo->init();
        yahoo->refresh(symbols);

        quoteTimer = new QTimer(this);
        connect(quoteTimer, &QTimer::timeout, this, [this]() {
            if (yahoo) yahoo->refresh(symbols);
        });
        quoteTimer->start(QUOTE_POLL_MS);

        historyTimer = new QTimer(this);
        connect(historyTimer, &QTimer::timeout, this, [this]() {
            enqueueCharts();
        });
        historyTimer->start(HISTORY_POLL_MS);
        enqueueCharts();
    }

    [[=DaemonStop{"stockdaemon"}]]
    void stop() {
        if (quoteTimer) { quoteTimer->stop(); quoteTimer->deleteLater(); quoteTimer = nullptr; }
        if (historyTimer) { historyTimer->stop(); historyTimer->deleteLater(); historyTimer = nullptr; }
        if (yahoo) { yahoo->deleteLater(); yahoo = nullptr; }
        chartQueue.clear();
        if (hasDb) {
            const QString connectionName = db.connectionName();
            db.close();
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(connectionName);
            hasDb = false;
        }
    }

private:
    QString dbError;

    bool openDatabase() {
        const QString dir = QDir::homePath() + "/.config/omastocks";
        QDir().mkpath(dir);
        const QString path = dir + "/omastocks.db";
        if (QSqlDatabase::contains("omastocks"))
            db = QSqlDatabase::database("omastocks", false);
        else
            db = QSqlDatabase::addDatabase("QSQLITE", "omastocks");
        db.setDatabaseName(path);
        if (!db.open()) {
            dbError = db.lastError().text();
            return false;
        }
        QSqlQuery q(db);
        const char *schema[] = {
            "CREATE TABLE IF NOT EXISTS symbols ("
            "symbol TEXT PRIMARY KEY, added_at INTEGER NOT NULL)",
            "CREATE TABLE IF NOT EXISTS quotes ("
            "symbol TEXT NOT NULL, fetched_at INTEGER NOT NULL, name TEXT, "
            "price REAL, change REAL, percent REAL, currency TEXT, state TEXT, "
            "PRIMARY KEY (symbol, fetched_at))",
            "CREATE TABLE IF NOT EXISTS candles ("
            "symbol TEXT NOT NULL, interval TEXT NOT NULL, ts INTEGER NOT NULL, "
            "open REAL, high REAL, low REAL, close REAL, volume REAL, "
            "PRIMARY KEY (symbol, interval, ts))"
        };
        for (const char *sql : schema) {
            if (!q.exec(QString::fromLatin1(sql))) {
                dbError = q.lastError().text();
                return false;
            }
        }
        // Older databases created by dbdaemon only had symbols(symbol).
        bool hasAddedAt = false;
        {
            QSqlQuery info(db);
            if (info.exec(QStringLiteral("PRAGMA table_info(symbols)"))) {
                while (info.next())
                    if (info.value(1).toString() == QLatin1String("added_at"))
                        hasAddedAt = true;
            }
        }
        if (!hasAddedAt &&
            !q.exec(QStringLiteral(
                "ALTER TABLE symbols ADD COLUMN added_at INTEGER NOT NULL DEFAULT 0"))) {
            dbError = q.lastError().text();
            return false;
        }
        hasDb = true;
        return true;
    }

    void loadSymbols() {
        QSqlQuery q(db);
        if (!q.exec("SELECT symbol FROM symbols ORDER BY symbol")) {
            symbols = defaultSymbols();
            return;
        }
        while (q.next())
            symbols << q.value(0).toString();
        if (!symbols.isEmpty())
            return;
        symbols = defaultSymbols();
        db.transaction();
        QSqlQuery insert(db);
        insert.prepare("INSERT OR IGNORE INTO symbols (symbol, added_at) VALUES (?, ?)");
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        for (const QString& symbol : symbols) {
            insert.bindValue(0, symbol);
            insert.bindValue(1, now);
            insert.exec();
        }
        db.commit();
    }

    void storeQuote(const Stock& stock) {
        QVariantMap m;
        m["symbol"] = stock.symbol;
        m["name"] = stock.name;
        m["price"] = stock.price;
        m["change"] = stock.change;
        m["percent"] = stock.changePercent;
        m["currency"] = stock.currency;
        m["state"] = stock.marketState;
        bool replaced = false;
        for (int i = 0; i < quotes.size(); ++i) {
            if (quotes[i].toMap().value("symbol").toString() == stock.symbol) {
                quotes[i] = m;
                replaced = true;
                break;
            }
        }
        if (!replaced)
            quotes << m;

        if (!hasDb) return;
        QSqlQuery q(db);
        q.prepare("INSERT OR REPLACE INTO quotes "
                  "(symbol, fetched_at, name, price, change, percent, currency, state) "
                  "VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
        q.addBindValue(stock.symbol);
        q.addBindValue(stock.fetchedAt);
        q.addBindValue(stock.name);
        q.addBindValue(stock.price);
        q.addBindValue(stock.change);
        q.addBindValue(stock.changePercent);
        q.addBindValue(stock.currency);
        q.addBindValue(stock.marketState);
        q.exec();
    }

    void storeHistory(const QString& symbol, const QString& interval,
                      const QVariantList& values) {
        if (!hasDb || values.isEmpty()) return;
        if (!db.transaction()) return;
        QSqlQuery q(db);
        q.prepare("INSERT OR REPLACE INTO candles "
                  "(symbol, interval, ts, open, high, low, close, volume) "
                  "VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
        for (const QVariant& value : values) {
            const QVariantMap candle = value.toMap();
            q.bindValue(0, symbol);
            q.bindValue(1, interval);
            q.bindValue(2, candle.value("t").toLongLong());
            q.bindValue(3, candle.value("o").toDouble());
            q.bindValue(4, candle.value("h").toDouble());
            q.bindValue(5, candle.value("l").toDouble());
            q.bindValue(6, candle.value("c").toDouble());
            q.bindValue(7, candle.value("v").toDouble());
            q.exec();
        }
        db.commit();
    }

    void enqueueCharts() {
        for (const QString& symbol : symbols) {
            if (!chartQueue.contains(symbol))
                chartQueue << symbol;
        }
        fetchNextChart();
    }

    void fetchNextChart() {
        if (!yahoo || yahoo->isBusy() || chartQueue.isEmpty())
            return;
        const QString symbol = chartQueue.takeFirst();
        yahoo->fetchChart(symbol, QString::fromLatin1(HISTORY_RANGE));
    }

    void publishStatus(const QString& state, const QString& detail) {
        if (!host) return;
        host->ensure_channel("stocks.status")
            ->set_content(std::string(state.toStdString() +
                                      (detail.isEmpty() ? "" : " " + detail.toStdString())));
    }
};

class StockDaemonPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "stockdaemon.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host) register_daemons(controller_, host, host->shell()->daemonRegistry());
    }
    QList<QObject*> extensions() override { return {}; }
private:
    StockDaemonController controller_;
};
#include "stockdaemon.moc"
