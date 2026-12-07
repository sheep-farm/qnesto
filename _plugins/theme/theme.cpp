// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QApplication>
#include <QPalette>
#include <QStyleFactory>
#include <QMainWindow>
#include <QMessageBox>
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
    bool dark_ = true;

    [[=MenuAction{"view", "&View", "", 2}]]
    void menuView() {}

    [[=MenuAction{"view/theme", "Toggle &theme", "", 0}]]
    void toggle() {
        dark_ = !dark_;
        apply(dark_);
        if (host && host->shell()) host->shell()->setTheme(dark_);
    }

    void apply(bool dark) {
        QApplication::setStyle(QStyleFactory::create("Fusion"));
        QPalette p;
        if (dark) {
            const QColor window(0x2b,0x2b,0x2b);
            const QColor base(0x1e,0x1e,0x1e);
            const QColor text(0xd4,0xd4,0xd4);
            p.setColor(QPalette::Window, window);
            p.setColor(QPalette::Base, base);
            p.setColor(QPalette::Text, text);
            p.setColor(QPalette::WindowText, text);
            p.setColor(QPalette::Button, window);
            p.setColor(QPalette::ButtonText, text);
            p.setColor(QPalette::Highlight, QColor(0x2a,0x82,0xda));
            p.setColor(QPalette::HighlightedText, Qt::white);
        } else {
            p = QPalette(); // default light
        }
        QApplication::setPalette(p);
        if (host && host->shell() && host->shell()->window())
            host->shell()->window()->setStyleSheet(dark_ ? "" : "QTabWidget::pane { background: #f0f0f0; }");
    }
};
}

class ThemePlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "theme.json")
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
#include "theme.moc"
