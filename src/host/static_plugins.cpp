#include "host/static_plugins.h"

#if defined(QNESTO_STATIC_PLUGINS)
#include "sdk/qnesto_plugin.h"

qnesto::sdk::PluginInterface* qnesto_static_plugin_menubar();
qnesto::sdk::PluginInterface* qnesto_static_plugin_editor();
qnesto::sdk::PluginInterface* qnesto_static_plugin_runner();
qnesto::sdk::PluginInterface* qnesto_static_plugin_econograph();

void qnesto::register_static_plugins(PluginManager& manager) {
    manager.add_static_plugin(qnesto_static_plugin_menubar(), "haylang_menubar");
    manager.add_static_plugin(qnesto_static_plugin_editor(), "editor");
    manager.add_static_plugin(qnesto_static_plugin_runner(), "runner");
    manager.add_static_plugin(qnesto_static_plugin_econograph(), "econograph");
}
#else
void qnesto::register_static_plugins(PluginManager&) {}
#endif
