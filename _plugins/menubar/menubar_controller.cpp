// SPDX-License-Identifier: LGPL-3.0-or-later
#include "menubar_controller.h"

#include <QMainWindow>
#include <QTabWidget>
#include <QMessageBox>
#include <QObject>
#include <QString>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::MenuAction;

struct Controller {
    HostContext* host = nullptr;
    [[=MenuAction{"file", "&File", "", 0}]]
    void menuFile() {}
    [[=MenuAction{"file/quit", "E&xit", "Ctrl+Q", 9000, true}]]
    void quit() { if (host) host->quit(0); }
    [[=MenuAction{"view", "&View", "", 2}]]
    void menuView() {}

    [[=MenuAction{"view/closetab", "Close &tab", "Ctrl+W", 0}]]
    void closeTab() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (tabs && tabs->currentIndex() >= 0)
            tabs->removeTab(tabs->currentIndex());
    }

    [[=MenuAction{"help", "&Help", "", 9999}]]
    void menuHelp() {}
    [[=MenuAction{"help/about", "&About", "", 0}]]
    void about() {
        QWidget* p = (host && host->shell()) ? host->shell()->window() : nullptr;
        QMessageBox::information(p, "About QNesto", "QNesto");
    }
};

struct MenubarControllerHandle { Controller controller; };

MenubarControllerHandle* create_menubar_controller(void* host_ptr) {
    auto* h = new MenubarControllerHandle;
    h->controller.host = static_cast<HostContext*>(host_ptr);
    if (h->controller.host && h->controller.host->shell())
        h->controller.host->shell()->menuRegistry().registrar(h->controller);
    return h;
}

void destroy_menubar_controller(MenubarControllerHandle* handle) {
    delete handle;
}
