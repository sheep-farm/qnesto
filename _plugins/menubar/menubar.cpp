// SPDX-License-Identifier: LGPL-3.0-or-later
// menubar for QNesto
#include <QMainWindow>
#include <QMessageBox>
#include <QObject>
#include <QString>

#include "menubar_controller.h"
#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;

class MenubarPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "menubar.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_ = create_menubar_controller(host);
    }
    void shutdown() override { destroy_menubar_controller(controller_); controller_ = nullptr; }
    QList<QObject*> extensions() override { return {}; }
private:
    MenubarControllerHandle* controller_ = nullptr;
};
#include "menubar.moc"
