// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QObject>
#include <QString>
#include <QTimer>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_daemon.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::Daemon;
using qnesto::sdk::DaemonStop;
using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::register_daemons;

namespace {
struct Controller {
    HostContext* host = nullptr;
    int count = 0;
    QTimer* timer_ = nullptr;

    [[=Daemon{"pinger", 0}]]
    void start() {
        if (!host) return;
        host->ensure_channel("daemon.ping");
        timer_ = new QTimer(nullptr);
        QObject::connect(timer_, &QTimer::timeout, [this]() {
            if (!host) return;
            ++count;
            host->ensure_channel("daemon.ping")
                ->set_content(std::string("ping=") + std::to_string(count));
        });
        timer_->start(1000);
    }

    [[=DaemonStop{"pinger"}]]
    void stop() {
        if (timer_) timer_->stop();
    }
};
}

class PingerPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "pinger.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host) register_daemons(controller_, host, host->shell()->daemonRegistry());
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "pinger.moc"
