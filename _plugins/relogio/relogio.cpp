// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QColor>
#include <QLabel>
#include <QObject>
#include <QQuickWidget>
#include <QQmlContext>
#include <QString>
#include <QUrl>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QPointer>
#include <QWidget>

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
struct Controller {
    HostContext* host = nullptr;
    QPointer<QWidget> viewWidget_;
    [[=TopComponent{"center", "Relógio", caps::Closeable}]]
    QWidget* createClock() {
        auto* view = new QQuickWidget;
        view->setResizeMode(QQuickWidget::SizeRootObjectToView);
        view->setClearColor(QColor("#1e1e1e"));
        if (host && host->shell()) view->rootContext()->setContextProperty("theme", host->shell()->themeObject());
        view->setSource(QUrl("qrc:/relogio/main.qml"));
        viewWidget_ = view;
        if (view->status() == QQuickWidget::Ready)
            return view;
        QString errors;
        for (const auto& error : view->errors())
            errors += error.toString() + "\n";
        auto* box = new QWidget;
        auto* layout = new QVBoxLayout(box);
        layout->addWidget(new QLabel(QString("Falha ao carregar o QML do relógio:\n%1").arg(errors)));
        view->deleteLater();
        return box;
    }

    [[=MenuAction{"view/relogio", "Relógio", "", 0}]]
    void viewRelogio() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (!tabs || !viewWidget_) return;
        int idx = tabs->indexOf(viewWidget_);
        if (idx >= 0) {
            host->shell()->closeTab(viewWidget_);
        } else {
            tabs->addTab(viewWidget_, "Relógio");
            tabs->setCurrentWidget(viewWidget_);
        }
        syncChecked();
    }

    void syncCheckedLater() { QTimer::singleShot(0, [this]() { syncChecked(); }); }
    void syncChecked() {
        if (!host || !host->shell()) return;
        auto* action = host->shell()->menuRegistry().action("view/relogio");
        if (!action) return;
        action->setCheckable(true);
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        bool present = tabs && tabs->indexOf(viewWidget_) >= 0;
        action->setChecked(present);
    }
};
}

class RelogioPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "relogio.json")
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
#include "relogio.moc"
