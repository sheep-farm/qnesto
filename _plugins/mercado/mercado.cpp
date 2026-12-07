// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QColor>
#include <QLabel>
#include <QObject>
#include <QQmlContext>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QPointer>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QQuickWidget>

#include <algorithm>
#include <cmath>
#include <random>
#include <string>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_topcomponent.h"
#include "sdk/qnesto_menu.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::MenuAction;
using qnesto::sdk::TopComponent;
using qnesto::sdk::register_top_components;
namespace caps = qnesto::sdk::caps;

namespace {

class QuoteFeed : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
public:
    explicit QuoteFeed(HostContext* host, QObject* parent = nullptr)
        : QObject(parent), host_(host), rng_(std::random_device{}()) {
        tickers_ = {"PETR4", "VALE3", "ITUB4", "BBDC4",
                    "ABEV3", "WEGE3", "MGLU3", "B3SA3"};
        prices_ = {37.21, 61.44, 34.10, 28.55, 12.88, 106.30, 2.41, 11.75};
    }

    bool paused() const { return paused_; }

    void setPaused(bool value) {
        if (paused_ == value)
            return;
        paused_ = value;
        emit pausedChanged();
    }

    Q_INVOKABLE void tick() {
        std::uniform_int_distribution<int> pick(0, tickers_.size() - 1);
        const int i = pick(rng_);
        const double open = prices_[i];
        std::normal_distribution<double> drift(0.0, 0.0035);
        const double close = std::max(0.50, open * (1.0 + drift(rng_)));
        std::normal_distribution<double> wick(0.0, 0.0022);
        const double high = std::max(open, close) +
                            std::fabs(wick(rng_)) * open;
        const double low = std::max(0.30, std::min(open, close) -
                                              std::fabs(wick(rng_)) * open);
        prices_[i] = close;

        const double percent = (close - open) / open * 100.0;
        const QString price = QString::number(close, 'f', 2);
        const QString change = (close >= open ? QStringLiteral("+") : QString()) +
                               QString::number(percent, 'f', 2) + "%";

        emit quote(tickers_[i], open, high, low, close);

        if (host_) {
            const std::string payload =
                "ticker=" + tickers_[i].toStdString() +
                " price=" + price.toStdString() +
                " change=" + change.toStdString() +
                " o=" + QString::number(open, 'f', 2).toStdString() +
                " h=" + QString::number(high, 'f', 2).toStdString() +
                " l=" + QString::number(low, 'f', 2).toStdString() +
                " c=" + price.toStdString();
            host_->ensure_channel("stocks.quote")->set_content(payload);
        }
    }

    Q_INVOKABLE QVariantList initial_series(const QString& ticker) {
        QVariantList out;
        const int i = tickers_.indexOf(ticker);
        if (i < 0)
            return out;
        std::normal_distribution<double> drift(0.0, 0.003);
        std::normal_distribution<double> wick(0.0, 0.0018);
        double price = prices_[i];
        QVector<double> opens, highs, lows, closes;
        for (int n = 0; n < 80; ++n) {
            const double open = price;
            const double close = std::max(0.50, open * (1.0 + drift(rng_)));
            const double high = std::max(open, close) +
                                std::fabs(wick(rng_)) * open;
            const double low = std::max(0.30, std::min(open, close) -
                                                  std::fabs(wick(rng_)) * open);
            opens << open; highs << high; lows << low; closes << close;
            price = close;
        }
        const double scale = prices_[i] / price;
        for (int n = 0; n < 80; ++n) {
            QVariantMap candle;
            candle["o"] = opens[n] * scale;
            candle["h"] = highs[n] * scale;
            candle["l"] = lows[n] * scale;
            candle["c"] = closes[n] * scale;
            out << candle;
        }
        return out;
    }

signals:
    void quote(QString ticker, double open, double high, double low, double close);
    void pausedChanged();

private:
    HostContext* host_;
    bool paused_ = false;
    std::mt19937 rng_;
    QVector<QString> tickers_;
    QVector<double> prices_;
};

struct Controller {
    HostContext* host = nullptr;
    QPointer<QWidget> viewWidget_;
    [[=TopComponent{"center", "Mercado", caps::Closeable}]]
    QWidget* createView() {
        auto* feed = new QuoteFeed(host);
        auto* view = new QQuickWidget;
        feed->setParent(view);
        view->setResizeMode(QQuickWidget::SizeRootObjectToView);
        view->setClearColor(QColor("#0d1117"));
        view->rootContext()->setContextProperty("feed", feed);
        if (host && host->shell()) view->rootContext()->setContextProperty("theme", host->shell()->themeObject());
        view->setSource(QUrl("qrc:/mercado/main.qml"));
        viewWidget_ = view;
        if (view->status() == QQuickWidget::Ready)
            return view;
        QString errors;
        for (const auto& error : view->errors())
            errors += error.toString() + "\n";
        auto* box = new QWidget;
        auto* layout = new QVBoxLayout(box);
        layout->addWidget(new QLabel(QString("Falha ao carregar o QML:\n%1").arg(errors)));
        view->deleteLater();
        return box;
    }

    [[=MenuAction{"view/mercado", "Mercado", "", 0}]]
    void viewMercado() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs || !viewWidget_) return;
        int idx = tabs->indexOf(viewWidget_);
        if (idx >= 0) {
            host->shell()->closeTab(viewWidget_);
        } else {
            tabs->addTab(viewWidget_, "Mercado");
            tabs->setCurrentWidget(viewWidget_);
        }
        syncChecked();
    }

    void syncCheckedLater() { QTimer::singleShot(0, [this]() { syncChecked(); }); }
    void syncChecked() {
        if (!host || !host->shell()) return;
        auto* action = host->shell()->menuRegistry().action("view/mercado");
        if (!action) return;
        action->setCheckable(true);
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        bool present = tabs && tabs->indexOf(viewWidget_) >= 0;
        action->setChecked(present);
    }
};
}

class MercadoPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "mercado.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host && host->shell()) {
            host->shell()->menuRegistry().registrar(controller_);
            register_top_components(controller_, host);
            auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
            if (tabs) {
                QObject::connect(tabs, &QTabWidget::tabCloseRequested, [this](int) { controller_.syncCheckedLater(); });
                QObject::connect(tabs, &QTabWidget::currentChanged, [this](int) { controller_.syncCheckedLater(); });
            }
            QTimer::singleShot(0, [this]() { controller_.syncChecked(); });
        }
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "mercado.moc"
