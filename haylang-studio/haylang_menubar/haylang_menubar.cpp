// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QMainWindow>
#include <QFileDialog>
#include <QMessageBox>
#include <QTabWidget>
#include <QObject>
#include <QString>
#include <QTimer>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_shell.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::MenuAction;
using qnesto::sdk::PluginInterface;

namespace {
struct Controller {
    HostContext* host = nullptr;

    // Top-level menus
    QNESTO_MENU("FILE", "&File", "", 0)
    void menuFile() {}

    QNESTO_MENU("EDIT", "&Edit", "", 1)
    void menuEdit() {}

    QNESTO_MENU("VIEW", "&View", "", 2)
    void menuView() {}

    QNESTO_MENU("TOOLS", "&Tools", "", 3)
    void menuTools() {}

    QNESTO_MENU("HELP", "&Help", "", 5)
    void menuHelp() {}

    // File items
    QNESTO_MENU("FILE/CLOSE", "&Close Tab", "Ctrl+W", 4)
    void closeTab() {
        if (!host || !host->shell()) return;
        auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center());
        if (tabs && tabs->currentWidget())
            host->shell()->closeTab(tabs->currentWidget());
    }

    QNESTO_MENU("FILE/EXIT", "E&xit", "Ctrl+Q", 9000, true)
    void exitApp() { if (host) host->quit(0); }

    // View items (placeholders)
    QNESTO_MENU("VIEW/FULLSCREEN", "Full &Screen", "F11", 0)
    void fullscreen() {
        if (host && host->shell() && host->shell()->window()) {
            auto* w = host->shell()->window();
            w->setWindowState(w->windowState() ^ Qt::WindowFullScreen);
        }
    }

    QNESTO_MENU("VIEW/ZOOMIN", "Zoom &In", "Ctrl++", 1)
    void zoomIn() {
        if (host) host->ensure_channel("view.commands")
            ->set_content(std::string("cmd=zoom_in"));
    }

    QNESTO_MENU("VIEW/ZOOMOUT", "Zoom &Out", "Ctrl+-", 2)
    void zoomOut() {
        if (host) host->ensure_channel("view.commands")
            ->set_content(std::string("cmd=zoom_out"));
    }

    QNESTO_MENU("VIEW/ZOOMRESET", "&Reset Zoom", "Ctrl+0", 3)
    void zoomReset() {
        if (host) host->ensure_channel("view.commands")
            ->set_content(std::string("cmd=zoom_reset"));
    }

    QNESTO_MENU("VIEW/SIDEBAR", "Toggle &Sidebar", "", 4, true)
    void toggleSidebar() {
        if (host)
            host->ensure_channel(qnesto::shell::kVariables)
                ->set_content(std::string("cmd=toggle"));
    }

    QNESTO_MENU("VIEW/CONSOLE", "Toggle &Console", "", 5)
    void toggleConsole() {
        if (host)
            host->ensure_channel(qnesto::shell::kConsole)
                ->set_content(std::string("cmd=toggle"));
    }

    QNESTO_MENU("VIEW/SPLIT_BELOW", "Split &Below", "Ctrl+\\", 6, true)
    void splitBelow() {
        if (host && host->shell()) host->shell()->splitCenterDown();
    }

    QNESTO_MENU("VIEW/SPLIT_RIGHT", "Split &Right", "Ctrl+Shift+\\", 7)
    void splitRight() {
        if (host && host->shell()) host->shell()->splitCenterRight();
    }

    QNESTO_MENU("VIEW/NEW_WINDOW", "New &Window", "Ctrl+Alt+Shift+N", 8, true)
    void newWindow() {
        if (host && host->shell()) host->shell()->openNewWindow();
    }

    QNESTO_MENU("VIEW/THEME", "&Theme", "", 9, true)
    void themeMenu() {}

    QNESTO_MENU("VIEW/THEME/WHITE", "White", "", 0)
    void themeWhite() { setThemeChoice(false); }

    QNESTO_MENU("VIEW/THEME/DARK", "Dark", "", 1)
    void themeDark() { setThemeChoice(true); }

    void setThemeChoice(bool dark) {
        if (!host || !host->shell()) return;
        host->shell()->setTheme(dark);
        updateThemeMenu();
    }

    void updateThemeMenu() {
        if (!host || !host->shell()) return;
        QObject* theme = host->shell()->themeObject();
        const bool dark = theme && theme->property("dark").toBool();
        auto& registry = host->shell()->menuRegistry();
        registry.setActionCheckable("VIEW/THEME/WHITE", true);
        registry.setActionCheckable("VIEW/THEME/DARK", true);
        registry.setActionChecked("VIEW/THEME/WHITE", !dark);
        registry.setActionChecked("VIEW/THEME/DARK", dark);
    }


    // Tools items (placeholders)
    QNESTO_MENU("TOOLS/OPTIONS", "&Options...", "", 0)
    void options() { /* placeholder */ }

    QNESTO_MENU("TOOLS/PLUGINS", "&Plugins...", "", 1)
    void plugins() { /* placeholder */ }

    // Help items (placeholders)
    QNESTO_MENU("HELP/DOCS", "&Documentation", "F1", 0)
    void docs() { /* placeholder */ }

    QNESTO_MENU("HELP/ABOUT", "&About", "", 1, true)
    void about() { /* placeholder */ }
#if !QNESTO_HAS_REFLECTION
    void registerStatic(HostContext* host) {
        auto& registry = host->shell()->menuRegistry();
        auto& daemons = host->shell()->daemonRegistry();
        (void)daemons;
#include "haylang_menubar.catalog.inc"
    }
#endif
};
}

class HaylangMenubarPlugin : public QObject, public PluginInterface {
    Q_OBJECT
#if !defined(QNESTO_STATIC_PLUGINS)
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "haylang_menubar.json")
#endif
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host && host->shell()) {
#if QNESTO_HAS_REFLECTION
            host->shell()->menuRegistry().registrar(controller_);
#else
            controller_.registerStatic(host);
#endif
            if (QObject* theme = host->shell()->themeObject()) {
                QObject::connect(theme, SIGNAL(darkChanged()), this,
                                 SLOT(updateThemeMenu()));
            }
            QTimer::singleShot(100, this, SLOT(updateThemeMenu()));
        }
    }
public slots:
    void updateThemeMenu() { controller_.updateThemeMenu(); }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#if defined(QNESTO_STATIC_PLUGINS)
qnesto::sdk::PluginInterface* qnesto_static_plugin_menubar() {
    return new HaylangMenubarPlugin;
}
#endif

#include "haylang_menubar.moc"
