// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QDir>
#include <QObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QString>

#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_daemon.h"
#include "sdk/qnesto_plugin.h"

using qnesto::sdk::Daemon;
using qnesto::sdk::DaemonStop;
using qnesto::sdk::HostContext;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::register_daemons;

namespace {
struct Controller {
    HostContext* host = nullptr;
    QSqlDatabase db_;
    bool opened_ = false;

    [[=Daemon{"dbdaemon", 0}]]
    void start() {
        if (!host) return;
        QString dir = QDir::homePath() + "/.config/omastocks";
        QDir().mkpath(dir);
        QString path = dir + "/omastocks.db";
        db_ = QSqlDatabase::addDatabase("QSQLITE", "omastocks");
        db_.setDatabaseName(path);
        if (!db_.open()) {
            host->ensure_channel("omastocks.db")
                ->set_content(std::string("error=") + db_.lastError().text().toStdString());
            return;
        }
        opened_ = true;
        QSqlQuery q(db_);
        q.exec("CREATE TABLE IF NOT EXISTS symbols (symbol TEXT PRIMARY KEY)");
        // Provide the database INSTANCE via the transmitter (channel).
        host->ensure_channel("omastocks.db")
            ->set_content(db_);
    }

    [[=DaemonStop{"dbdaemon"}]]
    void stop() {
        if (opened_) {
            db_.close();
            QSqlDatabase::removeDatabase("omastocks");
            opened_ = false;
        }
        // Notify subscribers that the instance is gone.
        if (host)
            host->ensure_channel("omastocks.db")
                ->set_content(std::string("closed"));
    }
};
}

class DbDaemonPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "dev.qnesto.QNesto.Plugin/1.0" FILE "dbdaemon.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host) register_daemons(controller_, host, host->shell()->daemonRegistry());
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "dbdaemon.moc"
