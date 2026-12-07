// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QPlainTextEdit>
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
    [[=TopComponent{"bottom", "Log", caps::Closeable}]]
    QWidget* createLog() {
        auto* w = new QWidget;
        auto* edit = new QPlainTextEdit(w);
        edit->setReadOnly(true);
        auto* v = new QVBoxLayout(w);
        v->addWidget(edit);
        auto* timer = new QTimer(w);
        QObject::connect(timer, &QTimer::timeout, edit, [edit]() {
            edit->appendPlainText(QString("tick %1").arg(QTime::currentTime().toString()));
        });
        timer->start(2000);
        return w;
    }
};
}

class LoggerPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "logger.json")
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
#include "logger.moc"
