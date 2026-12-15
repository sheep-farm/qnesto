// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QDir>
#include <QMainWindow>
#include <QMessageBox>
#include <QObject>
#include <QPointer>
#include <QTabWidget>
#include <QTimer>
#include <QWidget>
#include <memory>

#include "hayashi_widget.h"
#include "quote_service.h"
#include "quote_watch_widget.h"

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_daemon.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_topcomponent.h"

using qnesto::sdk::Daemon;
using qnesto::sdk::DaemonStop;
using qnesto::sdk::HostContext;
using qnesto::sdk::MenuAction;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::register_daemons;
namespace caps = qnesto::sdk::caps;

namespace {

struct Controller {
    HostContext* host = nullptr;
    std::unique_ptr<QuoteService> service;
    QPointer<QWidget> page;
    QPointer<QWidget> hayashiPage;

    QString databasePath() const
    {
        const QString override = qEnvironmentVariable("QUOTEWATCH_DB");
        if (!override.isEmpty()) return override;
        return QDir::homePath() + QStringLiteral("/.config/quotewatch/quotewatch.db");
    }

    QuoteService* ensureService(bool reportError)
    {
        if (service) return service.get();
        auto candidate = std::make_unique<QuoteService>();
        QString error;
        if (!candidate->start(databasePath(), &error)) {
            if (reportError && host && host->shell() && host->shell()->window()) {
                QMessageBox::warning(
                    host->shell()->window(), QStringLiteral("Quote Watch"),
                    QStringLiteral("Cannot open the Quote Watch database:\n%1")
                        .arg(error));
            }
            return nullptr;
        }
        service = std::move(candidate);
        return service.get();
    }

    // Quote Watch can run as the only loaded plugin; provide the top-level
    // Tools menu entry so the action is reachable without haylang-menubar.
    QNESTO_MENU("TOOLS", "&Tools", "", 3)
    void menuTools() {}

    QNESTO_MENU("TOOLS/QUOTEWATCH", "Quote &Watch", "Ctrl+Shift+Q", 2)
    void openQuoteWatch()
    {
        if (!host || !host->shell()) return;
        if (page) {
            if (auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center())) {
                const int index = tabs->indexOf(page);
                if (index >= 0) tabs->setCurrentIndex(index);
            }
            page->show();
            page->raise();
            return;
        }
        QuoteService* quoteService = ensureService(true);
        if (!quoteService) return;
        auto* widget = new QuoteWatchWidget(quoteService);
        page = widget;
        QObject::connect(widget, &QuoteWatchWidget::hayashiRequested, widget,
                         [this]() { openHayashi(); });
        host->shell()->addTopComponent(QStringLiteral("center"), widget,
                                       QStringLiteral("Quote Watch"),
                                       caps::Closeable);
    }

    QNESTO_MENU("TOOLS/QUOTEWATCH_HAYASHI", "Quote Watch &Hayashi", "Ctrl+Shift+H", 3)
    void openHayashi()
    {
        if (!host || !host->shell()) return;
        if (hayashiPage) {
            if (auto* tabs = qobject_cast<QTabWidget*>(host->shell()->center())) {
                const int index = tabs->indexOf(hayashiPage);
                if (index >= 0) tabs->setCurrentIndex(index);
            }
            hayashiPage->show();
            hayashiPage->raise();
            return;
        }
        QuoteService* quoteService = ensureService(true);
        if (!quoteService) return;
        auto* widget = new HayashiWidget(quoteService);
        hayashiPage = widget;
        host->shell()->addTopComponent(QStringLiteral("center"), widget,
                                       QStringLiteral("Hayashi"),
                                       caps::Closeable);
    }

    [[=Daemon{"quotewatch", 0}]]
    void start()
    {
        ensureService(false);
    }

    [[=DaemonStop{"quotewatch"}]]
    void stop()
    {
        if (service) {
            service->stop();
            service.reset();
        }
    }

    void forgetPage(QWidget* closing)
    {
        if (closing && page == closing) page = nullptr;
    }

    void forgetHayashi(QWidget* closing)
    {
        if (closing && hayashiPage == closing) hayashiPage = nullptr;
    }
};

} // namespace

class QuoteWatchPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "quotewatch.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (!host || !host->shell()) return;
        host->shell()->menuRegistry().registrar(controller_);
        register_daemons(controller_, host, host->shell()->daemonRegistry());
        QObject::connect(host->shell()->window(), SIGNAL(tabClosed(QWidget*)),
                         this, SLOT(onTabClosed(QWidget*)));
        // Open the application as soon as the shell's event loop starts; the
        // Tools menu remains available to reopen it after closing the tab.
        QTimer::singleShot(0, this, [this]() { controller_.openQuoteWatch(); });
    }
    QList<QObject*> extensions() override { return {}; }

public slots:
    void onTabClosed(QWidget* widget) {
        if (widget && widget->property("quoteWatchPage").toBool()) {
            controller_.forgetPage(widget);
            widget->deleteLater();
        } else if (widget && widget->property("hayashiPage").toBool()) {
            controller_.forgetHayashi(widget);
            widget->deleteLater();
        }
    }

private:
    Controller controller_;
};
#include "quotewatch.moc"
