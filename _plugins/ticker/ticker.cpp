// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QPlainTextEdit>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_daemon.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_topcomponent.h"

using qnesto::sdk::Daemon;
using qnesto::sdk::DaemonStop;
using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::TopComponent;
using qnesto::sdk::register_daemons;
using qnesto::sdk::register_top_components;
namespace caps = qnesto::sdk::caps;

namespace {
struct Controller {
    HostContext* host = nullptr;
    QPlainTextEdit* edit = nullptr;
    QTimer* timer_ = nullptr;

    [[=TopComponent{"bottom", "Ticker", caps::Closeable}]]
    QWidget* createPanel() {
        auto* w = new QWidget;
        edit = new QPlainTextEdit(w);
        edit->setReadOnly(true);
        auto* v = new QVBoxLayout(w);
        v->addWidget(edit);
        return w;
    }

    [[=Daemon{"ticker", 0}]]
    void start() {
        auto* timer = new QTimer(edit ? edit->parentWidget() : nullptr);
        QObject::connect(timer, &QTimer::timeout, edit, [this, timer]() {
            if (edit) edit->appendPlainText("tick");
        });
        timer->start(1000);
        timer_ = timer;
    }

    [[=DaemonStop{"ticker"}]]
    void stop() {
        if (timer_) timer_->stop();
        if (edit) edit->appendPlainText("stopped");
    }
};
}

class TickerPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "ticker.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host) {
            register_top_components(controller_, host);
            register_daemons(controller_, host, host->shell()->daemonRegistry());
        }
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "ticker.moc"
