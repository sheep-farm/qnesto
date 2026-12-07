// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QSqlDatabase>
#include <QSqlQuery>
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

class StockDaemonController : public QObject {
    Q_OBJECT
public:
    explicit StockDaemonController(HostContext* ctx = nullptr, QObject* parent = nullptr)
        : QObject(parent), host(ctx) {
        yahoo = new YahooFinance(this);
        // Accumulate quotes and transmit the list when a fetch completes.
        connect(yahoo, &YahooFinance::quoteUpdated, this, [this](const Stock& stock) {
            QVariantMap m;
            m["symbol"] = stock.symbol;
            m["name"] = stock.name;
            m["price"] = stock.price;
            m["change"] = stock.change;
            m["percent"] = stock.changePercent;
            m["currency"] = stock.currency;
            m["state"] = stock.marketState;
            // Replace existing entry for this symbol.
            for (int i = 0; i < quotes.size(); ++i) {
                if (quotes[i].toMap().value("symbol").toString() == stock.symbol) {
                    quotes[i] = m;
                    return;
                }
            }
            quotes << m;
        });
        connect(yahoo, &YahooFinance::fetchFinished, this, [this](bool ok, const QString& err) {
            if (!host) return;
            if (ok) {
                // Transmit the full list.
                host->ensure_channel("stocks.quotes")
                    ->set_content(std::any(quotes));
            }
            host->ensure_channel("stocks.status")
                ->set_content(std::string(ok ? "ok" : "error") + (err.isEmpty() ? "" : " " + err.toStdString()));
        });
        // Receive the database instance from the dbdaemon via the bus.
        if (host) {
            host->ensure_channel("omastocks.db");
            host->bus()->subscribe("omastocks.db", std::make_shared<DbSub>(this));
        }
    }

    HostContext* host = nullptr;
    YahooFinance* yahoo = nullptr;
    QTimer* timer = nullptr;
    QStringList symbols = {"BTC-USD", "AAPL", "MSFT", "NVDA", "GOOGL", "AMZN", "PETR4", "VALE3", "ITUB4"};
    QVariantList quotes;
    QSqlDatabase db;
    bool hasDb = false;

    struct DbSub : qnesto::sdk::Subscriber {
        StockDaemonController* self;
        explicit DbSub(StockDaemonController* s) : self(s) {}
        void on_message(void*, int, const std::any& payload) override {
            if (!self || !payload.has_value()) return;
            // Try to get the QSqlDatabase instance.
            try {
                auto database = std::any_cast<QSqlDatabase>(payload);
                self->db = database;
                self->hasDb = database.isOpen();
                // Read symbols from DB.
                if (self->hasDb) {
                    QSqlQuery q(self->db);
                    if (q.exec("SELECT symbol FROM symbols")) {
                        QStringList fromDb;
                        while (q.next()) fromDb << q.value(0).toString();
                        if (!fromDb.isEmpty()) self->symbols = fromDb;
                    }
                }
            } catch (const std::bad_any_cast&) {
                // Could be a "closed" message.
                try {
                    auto msg = std::any_cast<std::string>(payload);
                    if (msg == "closed") {
                        self->hasDb = false;
                        self->db = QSqlDatabase();
                    }
                } catch (...) {}
            }
        }
    };

    [[=Daemon{"stockdaemon", 0}]]
    void start() {
        if (!host || !yahoo) return;
        host->ensure_channel("stocks.quotes");
        host->ensure_channel("stocks.status");
        host->ensure_channel("stocks.quote");
        yahoo->init();
        yahoo->refresh(symbols);
        timer = new QTimer(this);
        connect(timer, &QTimer::timeout, [this]() {
            if (yahoo) yahoo->refresh(symbols);
        });
        timer->start(60000);
    }

    [[=DaemonStop{"stockdaemon"}]]
    void stop() {
        if (timer) { timer->stop(); timer->deleteLater(); timer = nullptr; }
        if (yahoo) { yahoo->deleteLater(); yahoo = nullptr; }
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
