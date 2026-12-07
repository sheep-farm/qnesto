// SPDX-License-Identifier: LGPL-3.0-or-later
#include "host/plugin_loader.h"

#include <QJsonObject>
#include <QJsonDocument>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

// Executable directory resolution stays hand-rolled (the loader's only
// non-Qt job): the discovery directories are host policy, not plugin
// code. Linux/macOS/Windows call points identical.
#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#include <limits.h>
#endif

namespace {

/// Executable directory in absolute form (empty if it cannot be resolved).
std::string executable_dir() {
#if defined(_WIN32)
    char buf[MAX_PATH];
    const DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (!n)
        return "";
    buf[n] = '\0';
    std::string exe(buf);
    const size_t p = exe.rfind('\\');
    if (p == std::string::npos)
        return "";
    return p == 2 ? exe.substr(0, 3) : exe.substr(0, p); // C:\ root
#elif defined(__APPLE__)
    char buf[PATH_MAX];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) != 0)
        return "";
    std::string exe(buf);
    const size_t p = exe.rfind('/');
    return p == std::string::npos ? "" : (p == 0 ? "/" : exe.substr(0, p));
#else
    char buf[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0)
        return "";
    buf[n] = '\0';
    std::string exe(buf);
    const size_t p = exe.rfind('/');
    return p == 0 ? "/" : exe.substr(0, p);
#endif
}

void add_unique(std::vector<std::string>& out, const std::string& dir) {
    if (dir.empty())
        return;
    if (std::find(out.begin(), out.end(), dir) == out.end())
        out.push_back(dir);
}

void split_dirs(const char* value, std::vector<std::string>& out) {
    if (!value || !*value)
        return;
    const std::string s = value;
    size_t p = 0;
    while (p <= s.size()) {
        const size_t q = s.find(':', p);
        add_unique(out, s.substr(p, q == std::string::npos
                                        ? std::string::npos
                                        : q - p));
        if (q == std::string::npos)
            break;
        p = q + 1;
    }
}

} // namespace

namespace qnesto {

std::vector<std::string> default_plugin_dirs(const std::string& project_root) {
    std::vector<std::string> out;
    // 0) the project's own plugins come FIRST: a project may ship a
    //    specialized version of a general plugin (first-wins policy).
    if (!project_root.empty())
        add_unique(out, project_root + "/plugins");
    // 1) explicit path (tests, non-standard installs, development)
    // 2) project-local folder: `plugins/build.sh` output, no install step
    add_unique(out, "plugins");
    // 3) installation relative to the executable (any PREFIX)
    const std::string exe_dir = executable_dir();
    if (!exe_dir.empty()) {
        add_unique(out, exe_dir + "/../plugins");
        // Development layout: haylang-studio/build.sh writes the plugins here.
        add_unique(out, exe_dir + "/../haylang-studio");
        add_unique(out, exe_dir + "/plugins");
        add_unique(out, exe_dir + "/../share/qnesto/plugins");
        add_unique(out, exe_dir + "/../lib/qnesto/plugins");
    }
    // 4) user data (XDG)
    const char* xdg_home = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    const std::string data_home =
        xdg_home && *xdg_home
            ? std::string(xdg_home)
            : std::string(home && *home ? home : ".") + "/.local/share";
    add_unique(out, data_home + "/qnesto/plugins");
    // 5) system data (XDG)
    const char* xdg_dirs = std::getenv("XDG_DATA_DIRS");
    std::vector<std::string> system_dirs;
    split_dirs(xdg_dirs && *xdg_dirs ? xdg_dirs : "/usr/local/share:/usr/share",
               system_dirs);
    for (const auto& d : system_dirs)
        add_unique(out, d + "/qnesto/plugins");
    return out;
}

namespace plugin_loader {

bool open(const std::string& path, LoadedPlugin& out, std::string& error) {
    out = LoadedPlugin{};

    // Heap-allocated ON PURPOSE: the QPluginLoader must outlive this
    // call — v1 never unloads, so the loader object (and the instance
    // it holds) live with the process.
    auto* loader = new QPluginLoader(QString::fromStdString(path));
    if (loader->fileName().isEmpty()) {
        error = "not a loadable file";
        delete loader;
        return false;
    }

    if (!loader->load()) {
        error = loader->errorString().toStdString();
        delete loader;
        return false;
    }

    QObject* root = loader->instance();
    if (!root) {
        error = "plugin instance is null";
        delete loader;
        return false;
    }

    // The ABI check: the IID-declared root MUST cast to our
    // PluginInterface. An old/incompatible plugin fails here legibly —
    // never by memory corruption.
    auto* plugin = qobject_cast<sdk::PluginInterface*>(root);
    if (!plugin) {
        error = "root object does not implement sdk::PluginInterface (IID "
                "mismatch? expected " +
                std::string(sdk::PluginIID) + ")";
        // Not unloaded: a loaded-but-unusable library stays mapped (v1
        // rule: never pull the ground from under live QObject trees).
        delete loader;
        return false;
    }

    out.loader = loader;
    out.plugin = plugin;
    return true;
}

} // namespace plugin_loader
} // namespace qnesto
