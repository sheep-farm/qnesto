// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QObject>
#include <QString>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QPointer>
#include <QWidget>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_topcomponent.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::MenuAction;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::TopComponent;
namespace caps = qnesto::sdk::caps;
using qnesto::sdk::register_top_components;

namespace {
struct Controller {
    HostContext* host = nullptr;
    int counter_ = 0;
    QPointer<QWidget> helloWidget_;

    [[=TopComponent{"center", "Hello", caps::Closeable}]]
    QWidget* createHello() {
        auto* w = new QWidget;
        auto* l = new QLabel("Hello, QNesto!", w);
        l->setAlignment(Qt::AlignCenter);
        auto* v = new QVBoxLayout(w);
        v->addWidget(l);
        helloWidget_ = w;
        return w;
    }

    [[=MenuAction{"hello", "&Hello", "", 1000}]]
    void menuHello() {}

    [[=MenuAction{"view/hello", "Hello", "", 0}]]
    void viewHello() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs || !helloWidget_) return;
        int idx = tabs->indexOf(helloWidget_);
        if (idx >= 0) {
            host->shell()->closeTab(helloWidget_);
        } else {
            tabs->addTab(helloWidget_, "Hello");
            tabs->setCurrentWidget(helloWidget_);
        }
        syncChecked();
    }

    void syncCheckedLater() { QTimer::singleShot(0, [this]() { syncChecked(); }); }
    void syncChecked() {
        if (!host || !host->shell()) return;
        auto* action = host->shell()->menuRegistry().action("view/hello");
        if (!action) return;
        action->setCheckable(true);
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        bool present = tabs && tabs->indexOf(helloWidget_) >= 0;
        action->setChecked(present);
    }

    [[=MenuAction{"hello/say", "Say &hello", "", 0}]]
    void say() {
        QWidget* p = (host && host->shell()) ? host->shell()->window() : nullptr;
        QMessageBox::information(p, "Hello", "Hello from QNesto!");
    }

    [[=MenuAction{"hello/addtab", "Add &tab", "", 1}]]
    void addTab() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs) return;
        ++counter_;
        auto* w = new QWidget;
        auto* l = new QLabel(QString("Tab %1").arg(counter_), w);
        l->setAlignment(Qt::AlignCenter);
        auto* v = new QVBoxLayout(w);
        v->addWidget(l);
        tabs->addTab(w, QString("Hello %1").arg(counter_));
        tabs->setCurrentWidget(w);
    }
};
}

class HelloPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "hello.json")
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
#include "hello.moc"
