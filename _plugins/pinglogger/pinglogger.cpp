// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QPlainTextEdit>
#include <QObject>
#include <QString>
#include <QVBoxLayout>
#include <memory>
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
    QPlainTextEdit* edit = nullptr;
    std::unique_ptr<qnesto::sdk::Connection> conn_;

    struct Sub : qnesto::sdk::Subscriber {
        QPlainTextEdit* edit;
        explicit Sub(QPlainTextEdit* e) : edit(e) {}
        void on_message(void*, int, const std::any& payload) override {
            if (!edit || !payload.has_value()) return;
            try {
                edit->appendPlainText(QString::fromStdString(std::any_cast<std::string>(payload)));
            } catch (...) {}
        }
    };

    [[=TopComponent{"bottom", "PingLog", caps::Closeable}]]
    QWidget* createPanel() {
        auto* w = new QWidget;
        edit = new QPlainTextEdit(w);
        edit->setReadOnly(true);
        auto* v = new QVBoxLayout(w);
        v->addWidget(edit);
        if (host) {
            auto sub = std::make_shared<Sub>(edit);
            if (host->ensure_channel("daemon.ping"))
                conn_ = std::make_unique<qnesto::sdk::Connection>(std::move(host->bus()->subscribe("daemon.ping", sub)));
        }
        return w;
    }
};
}

class PingLoggerPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "pinglogger.json")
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
#include "pinglogger.moc"
