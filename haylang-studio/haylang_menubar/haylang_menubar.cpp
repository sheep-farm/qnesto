#include <QMainWindow>
#include <QFileDialog>
#include <QMessageBox>
#include <QTabWidget>
#include <QObject>
#include <QString>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::MenuAction;
using qnesto::sdk::PluginInterface;

namespace {
struct Controller {
    HostContext* host = nullptr;

    // Top-level menus
    [[=MenuAction{"FILE", "&File", "", 0}]]
    void menuFile() {}

    [[=MenuAction{"EDIT", "&Edit", "", 1}]]
    void menuEdit() {}

    [[=MenuAction{"VIEW", "&View", "", 2}]]
    void menuView() {}

    [[=MenuAction{"TOOLS", "&Tools", "", 3}]]
    void menuTools() {}

    [[=MenuAction{"HELP", "&Help", "", 5}]]
    void menuHelp() {}

    // File items
    [[=MenuAction{"FILE/EXIT", "E&xit", "Ctrl+Q", 9000, true}]]
    void exitApp() { if (host) host->quit(0); }

    // View items (placeholders)
    [[=MenuAction{"VIEW/FULLSCREEN", "Full &Screen", "F11", 0}]]
    void fullscreen() {
        if (host && host->shell() && host->shell()->window()) {
            auto* w = host->shell()->window();
            w->setWindowState(w->windowState() ^ Qt::WindowFullScreen);
        }
    }

    [[=MenuAction{"VIEW/ZOOMIN", "Zoom &In", "Ctrl++", 1}]]
    void zoomIn() {
        if (host) host->ensure_channel("view.commands")
            ->set_content(std::string("cmd=zoom_in"));
    }

    [[=MenuAction{"VIEW/ZOOMOUT", "Zoom &Out", "Ctrl+-", 2}]]
    void zoomOut() {
        if (host) host->ensure_channel("view.commands")
            ->set_content(std::string("cmd=zoom_out"));
    }

    [[=MenuAction{"VIEW/ZOOMRESET", "&Reset Zoom", "Ctrl+0", 3}]]
    void zoomReset() {
        if (host) host->ensure_channel("view.commands")
            ->set_content(std::string("cmd=zoom_reset"));
    }

    [[=MenuAction{"VIEW/SIDEBAR", "Toggle &Sidebar", "", 4, true}]]
    void toggleSidebar() { /* placeholder */ }

    [[=MenuAction{"VIEW/CONSOLE", "Toggle &Console", "", 5}]]
    void toggleConsole() { /* placeholder */ }

    // Tools items (placeholders)
    [[=MenuAction{"TOOLS/OPTIONS", "&Options...", "", 0}]]
    void options() { /* placeholder */ }

    [[=MenuAction{"TOOLS/PLUGINS", "&Plugins...", "", 1}]]
    void plugins() { /* placeholder */ }

    // Help items (placeholders)
    [[=MenuAction{"HELP/DOCS", "&Documentation", "F1", 0}]]
    void docs() { /* placeholder */ }

    [[=MenuAction{"HELP/ABOUT", "&About", "", 1, true}]]
    void about() { /* placeholder */ }
};
}

class HaylangMenubarPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "haylang_menubar.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host && host->shell()) {
            host->shell()->menuRegistry().registrar(controller_);
        }
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "haylang_menubar.moc"
