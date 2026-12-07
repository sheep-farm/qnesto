// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/**
 * @file plugin_loader.h
 * @brief Plugin loader: QPluginLoader-based. No policy lives here —
 *         extension checking and lifecycle belong to the plugin_manager.
 *
 * Plugins are NATIVE Qt plugins (Q_PLUGIN_METADATA + interfaces). The
 * ABI is the IID string inside qnesto_plugin.h; the identity lives
 * in the JSON metadata file, readable WITHOUT loading the library.
 *
 * v1: never unload — the loader objects live with the process (the
 * plugin QObjects hold subscribers and widget trees; unloading would
 * pull the ground from under them).
 */

#include "sdk/qnesto_plugin.h"

#include <QPluginLoader>

#include <string>
#include <vector>

namespace qnesto {

/// Library extension per platform (the scanner filters by it).
#if defined(_WIN32)
#define HAY_PLUGIN_EXT ".dll"
#elif defined(__APPLE__)
#define HAY_PLUGIN_EXT ".dylib"
#else
#define HAY_PLUGIN_EXT ".so"
#endif

/**
 * @brief Default discovery directories, in precedence order:
 *   1. <project root>/plugins (chosen at startup — project overrides)
 *   2. $HAYLANGSTUDIO_PLUGIN_PATH (':'-separated)
 *   3. ./plugins (development — the repo's own folder)
 *   4. <exe dir>/../share/qnesto/plugins and ../lib/qnesto/plugins
 *   5. $XDG_DATA_HOME/qnesto/plugins (or ~/.local/share/...)
 *   6. each $XDG_DATA_DIRS + /qnesto/plugins
 * The list is deduplicated; missing directories are ignored by scan_dirs.
 */
std::vector<std::string> default_plugin_dirs(
    const std::string& project_root = {});

namespace plugin_loader {

/// One opened plugin: the loader keeps the instance alive for the
/// whole process (v1: never unload).
struct LoadedPlugin {
    QPluginLoader* loader = nullptr;
    sdk::PluginInterface* plugin = nullptr;
};

/// Loads one library: QPluginLoader, mandatory PluginInterface cast.
/// Returns false and fills `error` on rejection (the caller reports
/// the problem). The loader (and the instance) outlive the process.
bool open(const std::string& path, LoadedPlugin& out, std::string& error);

} // namespace plugin_loader
} // namespace qnesto
