// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QColor>
#include <QLabel>
#include <QObject>
#include <QQmlContext>
#include <QQuickWidget>
#include <QtQml>
#include <QString>
#include <QUrl>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "Stock.h"
#include "YahooFinance.h"

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_topcomponent.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::TopComponent;
using qnesto::sdk::register_top_components;
namespace caps = qnesto::sdk::caps;

namespace {

class StockFeed : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString symbol READ symbol NOTIFY dataChanged)
    Q_PROPERTY(double price READ price NOTIFY dataChanged)
    Q_PROPERTY(double change READ change NOTIFY dataChanged)
    Q_PROPERTY(double percent READ percent NOTIFY dataChanged)
    Q_PROPERTY(QVariantList chartPoints READ chartPoints NOTIFY dataChanged)
    Q_PROPERTY(QString chartRange READ chartRange WRITE setChartRange NOTIFY chartRangeChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
public:
    explicit StockFeed(HostContext* host, QObject* parent = nullptr)
        : QObject(parent), host_(host) {
        yahoo_ = new YahooFinance(this);
        connect(yahoo_, &YahooFinance::quoteUpdated, this, [this](const Stock& s) {
            symbol_ = s.symbol;
            price_ = s.price;
            change_ = s.change;
            percent_ = s.changePercent;
            emit dataChanged();
        });
        connect(yahoo_, &YahooFinance::chartReady, this, [this](const QString& sym, const QVariantList& vals) {
            if (sym == symbol_) {
                chartPoints_ = vals;
                emit dataChanged();
            }
            loading_ = false;
            emit loadingChanged();
        });
        connect(yahoo_, &YahooFinance::fetchFinished, this, [this](bool ok, const QString&) {
            if (!ok) { loading_ = false; emit loadingChanged(); }
        });
    }

    QString symbol() const { return symbol_; }
    double price() const { return price_; }
    double change() const { return change_; }
    double percent() const { return percent_; }
    QVariantList chartPoints() const { return chartPoints_; }
    QString chartRange() const { return chartRange_; }
    Q_INVOKABLE void setChartRange(const QString& r) {
        if (chartRange_ == r) return;
        chartRange_ = r;
        if (!symbol_.isEmpty()) yahoo_->fetchChart(symbol_, r);
        emit chartRangeChanged();
    }
    bool loading() const { return loading_; }

    Q_INVOKABLE void load(const QString& sym) {
        symbol_ = sym;
        loading_ = true;
        emit loadingChanged();
        yahoo_->init();
        yahoo_->refresh({sym});
        yahoo_->fetchChart(sym, chartRange_);
    }

    Q_INVOKABLE void refresh() { load(symbol_.isEmpty() ? "AAPL" : symbol_); }

signals:
    void dataChanged();
    void loadingChanged();
    void chartRangeChanged();

private:
    HostContext* host_;
    YahooFinance* yahoo_;
    QString symbol_;
    double price_ = 0;
    double change_ = 0;
    double percent_ = 0;
    QVariantList chartPoints_;
    QString chartRange_ = "5d";
    bool loading_ = false;
};

struct Controller {
    HostContext* host = nullptr;
    StockFeed* feed = nullptr;

    [[=TopComponent{"center", "StockChart", caps::Closeable}]]
    QWidget* createView() {
        feed = new StockFeed(host);
        auto* view = new QQuickWidget;
        view->setResizeMode(QQuickWidget::SizeRootObjectToView);
        view->setClearColor(QColor("#0d1117"));
        view->rootContext()->setContextProperty("feed", feed);
        view->setSource(QUrl("qrc:/stockchart/main.qml"));
        if (view->status() == QQuickWidget::Ready) {
            StockFeed* f = feed;
            f->load("AAPL");
            return view;
        }
        QString errors;
        for (const auto& e : view->errors()) errors += e.toString() + "\n";
        auto* box = new QWidget;
        auto* layout = new QVBoxLayout(box);
        layout->addWidget(new QLabel(QString("Falha ao carregar QML:\n%1").arg(errors)));
        view->deleteLater();
        return box;
    }
};
}

class StockChartPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "stockchart.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host) register_top_components(controller_, host);
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "stockchart.moc"
