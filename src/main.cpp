// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>

#include <string>
#include <vector>

#include "host/host_api.h"
#include "host/plugin_loader.h"
#include "host/plugin_manager.h"
#include "host/static_plugins.h"
#include "app_theme.h"
#include "main_window.h"

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    apply_qtcreator_theme();
    QCoreApplication::setApplicationName("QNesto");
    QCoreApplication::setApplicationVersion("0.1.0");

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption checkPluginsOption("check-plugins", "Check plugins.");
    QCommandLineOption pluginDirOption("plugin-dir", "Custom plugin dir.", "dir");
    QCommandLineOption pluginsDirOption("plugins-dir", "Custom plugin dir.", "dir");
    parser.addOption(checkPluginsOption);
    parser.addOption(pluginDirOption);
    parser.addOption(pluginsDirOption);
    parser.process(app);

    std::string project_root;
    auto& kernel = qnesto::HostKernel::instance();
    kernel.boot(project_root);

    std::vector<std::string> wanted = qnesto::default_plugin_dirs(project_root);
    for (const QString& dir : parser.values(pluginDirOption))
        if (!dir.isEmpty()) wanted.emplace_back(dir.toStdString());
    for (const QString& dir : parser.values(pluginsDirOption))
        if (!dir.isEmpty()) wanted.emplace_back(dir.toStdString());

    qnesto::PluginManager manager(kernel);
    kernel.attach_manager(&manager);
#if defined(QNESTO_STATIC_PLUGINS)
    qnesto::register_static_plugins(manager);
#else
    manager.scan_dirs(wanted);
#endif

    if (parser.isSet(checkPluginsOption)) {
        return manager.print_catalog() ? 0 : 1;
    }

    qnesto::MainApplicationWindow window;
    kernel.attach_window(&window);

    manager.start_plugins();
    manager.start_daemons();

    window.daemonRegistry().startAll();

    for (const auto& e : manager.extensions()) {
        if (!e.is_top()) continue;
        QWidget* widget = nullptr;
        try { widget = e.top->create(&kernel); }
        catch (...) { qCritical() << "problem: TopComponent" << e.id() << "create threw"; }
        if (widget) window.add_plugin_top_component(e.top, widget);
    }
    window.menuRegistry().construir(&window);

    window.show();

    if (!parser.positionalArguments().isEmpty() && parser.positionalArguments().first().endsWith(".png")) {
        const QString path = parser.positionalArguments().first();
        QTimer::singleShot(400, [&window, path]() { window.grab().save(path); QApplication::quit(); });
    }

    return app.exec();
}
