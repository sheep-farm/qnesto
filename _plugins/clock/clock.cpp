// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QLabel>
#include <QObject>
#include <QString>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_topcomponent.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::TopComponent;
using qnesto::sdk::register_top_components;
namespace caps = qnesto::sdk::caps;

namespace {
struct Controller {
    HostContext* host = nullptr;
    [[=TopComponent{"right", "Clock", caps::Closeable}]]
    QWidget* createClock() {
        auto* w = new QWidget;
        auto* l = new QLabel(QTime::currentTime().toString("hh:mm:ss"), w);
        l->setAlignment(Qt::AlignCenter);
        auto* v = new QVBoxLayout(w);
        v->addWidget(l);
        auto* timer = new QTimer(w);
        QObject::connect(timer, &QTimer::timeout, l, [l]() {
            l->setText(QTime::currentTime().toString("hh:mm:ss"));
        });
        timer->start(1000);
        return w;
    }
};
}

class ClockPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "clock.json")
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
#include "clock.moc"
