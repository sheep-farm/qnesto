// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QPlainTextEdit>
#include <QObject>
#include <QString>
#include <QTabWidget>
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

    [[=TopComponent{"bottom", "StockView", caps::Closeable}]]
    QWidget* createView() {
        auto* w = new QWidget;
        edit = new QPlainTextEdit(w);
        edit->setReadOnly(true);
        auto* v = new QVBoxLayout(w);
        v->addWidget(edit);
        if (host) {
            auto sub = std::make_shared<Sub>(edit);
            conn_ = std::make_unique<qnesto::sdk::Connection>(std::move(host->bus()->subscribe("stocks.quotes", sub)));
        }
        return w;
    }

    struct Sub : qnesto::sdk::Subscriber {
        QPlainTextEdit* edit;
        explicit Sub(QPlainTextEdit* e) : edit(e) {}
        void on_message(void*, int, const std::any& payload) override {
            if (!edit || !payload.has_value()) return;
            try {
                auto list = std::any_cast<QVariantList>(payload);
                edit->clear();
                for (const auto& e : list) {
                    auto m = e.toMap();
                    edit->appendPlainText(QString("%1  %2  %3 (%4%)")
                        .arg(m.value("symbol").toString())
                        .arg(m.value("price").toDouble(), 0, 'f', 2)
                        .arg(m.value("change").toDouble(), 0, 'f', 2)
                        .arg(m.value("percent").toDouble(), 0, 'f', 2));
                }
            } catch (const std::bad_any_cast&) {}
        }
    };
};
}

class StockViewPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "stockview.json")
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
#include "stockview.moc"
