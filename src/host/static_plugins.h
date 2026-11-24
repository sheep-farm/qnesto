#pragma once

#include "host/plugin_manager.h"

namespace qnesto {

/// Registers the plugins linked into the executable. Empty on native builds.
void register_static_plugins(PluginManager& manager);

} // namespace qnesto
