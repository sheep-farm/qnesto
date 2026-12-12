// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/**
 * @file plugin_manager.h
 * @brief Plugin manager facade: scans directories, validates the
 *        extensions (the registry policy) and drives the lifecycle.
 *
 * The loader knows ONE library; the manager knows the world. Problems
 * accumulate as `problem: <file> <message>` (never take the app down) —
 * a rejected extension just disappears from the registry.
 *
 * Extensions are native Qt plugin contributions: QObject children of
 * the plugin root, each implementing exactly ONE species interface
 * (qobject_cast resolves it). The manager's validation runs the
 * interface virtuals — no C structs anywhere.
 */

#include "host/host_api.h"
#include "sdk/qnesto_plugin.h"

#include <QPluginLoader>

#include <map>
#include <string>
#include <vector>

namespace qnesto {

struct PluginProblem {
    std::string file, message;
};

/// One loaded library: the QPluginLoader (kept alive — v1 never
/// unloads) and its cast root object.
struct PluginLib {
    QPluginLoader* loader = nullptr;
    sdk::PluginInterface* plugin = nullptr;
    std::string file;
};

/// One accepted extension registration: the QObject and the ONE
/// species interface it implements (exactly one of the three is
/// non-null; which one IS the kind). `lib` is an INDEX in libs() (a
/// pointer would dangle across vector reallocation).
struct PluginExtension {
    int lib = -1;
    QObject* object = nullptr;
    sdk::TopComponentInterface* top = nullptr;
    sdk::DaemonInterface* daemon = nullptr;

    bool is_top() const { return top != nullptr; }
    bool is_daemon() const { return daemon != nullptr; }
    QString id() const {
        if (top)
            return top->id();
        if (daemon)
            return daemon->id();
        return {};
    }
    QString title() const {
        if (top)
            return top->title();
        if (daemon)
            return daemon->title();
        return {};
    }
};

/// A daemon driven through its lifecycle: start → stop (the QObject
/// IS the state — no create/destroy, the plugin object tree owns it).
struct DaemonRun {
    int ext_index = -1; ///< index in extensions()
    bool started = false;
};

class PluginManager {
public:
    /// The ONE HostContext every plugin receives at initialize().
    explicit PluginManager(sdk::HostContext& ctx) : ctx_(ctx) {}
    ~PluginManager(); ///< never unloads (v1: libraries live with the process)

    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    /// Registers a plugin instance linked into the executable (WebAssembly,
    /// where shared libraries do not exist). Runs the same validation as a
    /// loaded library.
    int add_static_plugin(sdk::PluginInterface* plugin, const std::string& name);

    /// Scans one explicit directory; warns on stderr if it is missing.
    int scan(const char* dir);
    /// Scans each directory, ignoring the missing ones silently.
    int scan_dirs(const std::vector<std::string>& dirs);

    /// PluginInterface::initialize(ctx) of every library. Plugins may
    /// ensure their own channels here.
    void start_plugins();
    /// DaemonInterface::start(ctx), HIGH → LOW priority. After
    /// start_plugins.
    void start_daemons();
    /// Ordered shutdown (idempotent): daemons stop (reverse), plugin
    /// shutdown (reverse).
    void shutdown();

    const std::vector<PluginLib>& libs() const { return libs_; }
    const std::vector<PluginExtension>& extensions() const {
        return extensions_;
    }
    const std::vector<DaemonRun>& daemons() const { return daemons_; }
    const std::vector<PluginProblem>& problems() const { return problems_; }

    /// Full catalog to stdout (--check-plugins). Returns true when there
    /// are no problems.
    bool print_catalog() const;

    static const char* kind_name(const PluginExtension& ext) {
        if (ext.is_top())
            return "topcomponent";
        if (ext.is_daemon())
            return "daemon";
        return "unknown";
    }

private:
    void add_problem(const std::string& file, const std::string& message);
    void validate_extension(const PluginLib& lib, size_t lib_index,
                            const PluginExtension& ext);
    void register_plot_extensions(sdk::PluginInterface* plugin);

    sdk::HostContext& ctx_;
    std::vector<PluginLib> libs_;
    std::vector<PluginExtension> extensions_;
    std::vector<DaemonRun> daemons_;
    std::vector<PluginProblem> problems_;
    /// Slot occupancy while validating (the place's contract, as data).
    std::map<std::string, int> slot_used_;
    bool shutdown_done_ = false;
};

} // namespace qnesto
