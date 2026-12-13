// SPDX-License-Identifier: LGPL-3.0-or-later
#include "host/plugin_manager.h"

#include "host/plugin_loader.h"

#include <QDebug>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonValue>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace fs = std::filesystem;

namespace qnesto {

namespace {

bool has_lib_extension(const std::string& file) {
    const std::string ext = HAY_PLUGIN_EXT;
    const size_t n = ext.size();
    return file.size() > n &&
           file.compare(file.size() - n, n, ext) == 0;
}

/// Exception isolation for plugin callbacks: a throw never takes the
/// app down — it becomes a problem and the call is skipped.
template <typename Fn>
void guarded(const std::string& file, const char* what, Fn&& fn) {
    try {
        fn();
    } catch (const std::exception& e) {
        qCritical() << "problem:" << file.c_str() << what << "threw:" << e.what();
    } catch (...) {
        qCritical() << "problem:" << file.c_str() << what << "threw (unknown)";
    }
}

} // namespace

PluginManager::~PluginManager() {
    // v1: the libraries are NEVER unloaded. An unload here would rip
    // plugin code out from under live QObject trees (the channel's
    // subscriber list holds plugin objects; the destructors would run
    // on unmapped code). Libraries live with the process; the loader
    // objects die with the vector — no QPluginLoader::unload call.
}

void PluginManager::add_problem(const std::string& file,
                                const std::string& message) {
    problems_.push_back({file, message});
    qCritical().noquote() << "problem:" << file.c_str() << message.c_str();
}

int PluginManager::scan(const char* dir) {
    if (!dir || !*dir)
        return 0;
    std::error_code ec;
    if (!fs::is_directory(fs::path(dir), ec)) {
        add_problem(dir, "missing directory");
        return 0;
    }
    return scan_dirs({std::string(dir)});
}

int PluginManager::scan_dirs(const std::vector<std::string>& wanted) {
    int accepted = 0;
    std::set<std::string> seen;
    for (const std::string& dir : wanted) {
        if (dir.empty())
            continue;
        std::error_code ec;
        // Canonical form: ./plugins and $HAYLANGSTUDIO_PLUGIN_PATH may name
        // the SAME directory — the plugin must load once.
        const fs::path canonical = fs::weakly_canonical(fs::path(dir), ec);
        if (ec)
            continue;
        if (!seen.insert(canonical.string()).second)
            continue;
        fs::directory_iterator it(canonical, ec), end;
        if (ec)
            continue; // default discovery: a missing folder is normal
        for (; it != end; it.increment(ec)) {
            if (ec)
                break;
            if (!it->is_regular_file(ec))
                continue;
            const std::string name = it->path().filename().string();
            if (!has_lib_extension(name))
                continue;
            const std::string path = it->path().string();
            if (!seen.insert(path).second)
                continue;

            plugin_loader::LoadedPlugin loaded;
            std::string error;
            if (!plugin_loader::open(path, loaded, error)) {
                add_problem(path, error);
                continue;
            }

            libs_.push_back({loaded.loader, loaded.plugin, path});
            const PluginLib& lib = libs_.back();
            const size_t lib_index = libs_.size() - 1;
            register_plot_extensions(lib.plugin);

            // Identity lives in the JSON metadata file — read off the
            // loader, no plugin code runs for it.
            const QJsonObject meta = lib.loader->metaData()
                                         .value("MetaData")
                                         .toObject();
            const QString id = meta.value("name").toString(
                lib.plugin ? QFileInfo(QString::fromStdString(path))
                                 .baseName()
                           : QStringLiteral("?"));
            qDebug().noquote() << QString("plugins: %1 v%2 (%3 extensions)")
                                      .arg(id,
                                           meta.value("version")
                                               .toString("1.0"))
                                      .arg(lib.plugin->extensions().size());

            // Registry policy: validate each extension; a bad one is
            // skipped and the rest of the library keeps working.
            const auto children = lib.plugin->extensions();
            for (QObject* child : children) {
                PluginExtension ext;
                ext.lib = (int)lib_index;
                ext.object = child;
                ext.top = qobject_cast<sdk::TopComponentInterface*>(child);
                ext.daemon = qobject_cast<sdk::DaemonInterface*>(child);
                validate_extension(lib, lib_index, ext);
                ++accepted;
            }
        }
    }
    return accepted;
}

int PluginManager::add_static_plugin(sdk::PluginInterface* plugin,
                                     const std::string& name) {
    if (!plugin)
        return 0;
    libs_.push_back({nullptr, plugin, name});
    const PluginLib& lib = libs_.back();
    const size_t lib_index = libs_.size() - 1;
    register_plot_extensions(lib.plugin);
    int accepted = 0;
    for (QObject* child : plugin->extensions()) {
        PluginExtension ext;
        ext.lib = (int)lib_index;
        ext.object = child;
        ext.top = qobject_cast<sdk::TopComponentInterface*>(child);
        ext.daemon = qobject_cast<sdk::DaemonInterface*>(child);
        validate_extension(lib, lib_index, ext);
        ++accepted;
    }
    return accepted;
}

void PluginManager::register_plot_extensions(sdk::PluginInterface* plugin) {
    if (!plugin || !ctx_.shell()) return;
    auto* extensions = dynamic_cast<sdk::PlotExtensionInterface*>(plugin);
    if (!extensions) return;
    sdk::PlotExtensionRegistry& registry = ctx_.shell()->plotExtensions();
    for (sdk::GeomExtension* geometry : extensions->geoms())
        registry.addGeom(geometry);
    for (sdk::StatExtension* stat : extensions->stats())
        registry.addStat(stat);
    for (sdk::TransformExtension* transform : extensions->transforms())
        registry.addTransform(transform);
    for (sdk::PaletteExtension* palette : extensions->palettes())
        registry.addPalette(palette);
    for (sdk::ScaleExtension* scale : extensions->scales())
        registry.addScale(scale);
    for (sdk::ThemeExtension* theme : extensions->themes())
        registry.addTheme(theme);
    for (sdk::AnnotationExtension* annotation : extensions->annotations())
        registry.addAnnotation(annotation);
}

void PluginManager::validate_extension(const PluginLib& lib, size_t lib_index,
                                       const PluginExtension& ext) {
    const std::string file = lib.file;
    const QString id = ext.id();
    if (id.isEmpty()) {
        add_problem(file, "extension without id (ignored)");
        return;
    }
    for (const auto& e : extensions_) {
        if (e.id() == id) {
            add_problem(file, QString("duplicate extension id ignored: %1")
                                  .arg(id)
                                  .toStdString());
            return;
        }
    }

    // Exactly one species: the qobject_casts decided it.
    const int kinds = (ext.top ? 1 : 0) + (ext.daemon ? 1 : 0);
    if (kinds == 0) {
        add_problem(file, QString("extension '%1' implements no species "
                                  "interface (ignored)")
                              .arg(id)
                              .toStdString());
        return;
    }
    if (kinds > 1) {
        add_problem(file, QString("extension '%1' implements more than one "
                                  "species (ignored)")
                              .arg(id)
                              .toStdString());
        return;
    }


    extensions_.push_back(ext);
}

void PluginManager::start_plugins() {
    for (auto& lib : libs_) {
        if (!lib.plugin)
            continue;
        guarded(lib.file, "Plugin.initialize",
                [&] { lib.plugin->initialize(&ctx_); });
    }
}

void PluginManager::start_daemons() {
    // Priority first: HIGH daemons come up before LOW ones; equal
    // priorities keep registration order (stable sort).
    for (size_t i = 0; i < extensions_.size(); ++i)
        if (extensions_[i].is_daemon())
            daemons_.push_back({(int)i, false});
    std::stable_sort(daemons_.begin(), daemons_.end(),
                     [this](const DaemonRun& a, const DaemonRun& b) {
                         return extensions_[(size_t)a.ext_index]
                                    .daemon->priority() >
                                extensions_[(size_t)b.ext_index]
                                    .daemon->priority();
                     });

    for (auto& d : daemons_) {
        const PluginExtension& ext = extensions_[(size_t)d.ext_index];
        const std::string file = libs_[(size_t)ext.lib].file;
        guarded(file, "Daemon.start", [&] { ext.daemon->start(&ctx_); });
        d.started = true;
    }
}

void PluginManager::shutdown() {
    if (shutdown_done_)
        return;
    shutdown_done_ = true;

    // Reverse start order: LOW daemons go down before HIGH ones.
    for (auto it = daemons_.rbegin(); it != daemons_.rend(); ++it) {
        const PluginExtension& ext = extensions_[(size_t)it->ext_index];
        const std::string file = libs_[(size_t)ext.lib].file;
        if (it->started)
            guarded(file, "Daemon.stop", [&] { ext.daemon->stop(); });
    }

    for (auto it = libs_.rbegin(); it != libs_.rend(); ++it) {
        if (!it->plugin)
            continue;
        guarded(it->file, "Plugin.shutdown",
                [&] { it->plugin->shutdown(); });
    }
}

bool PluginManager::print_catalog() const {
    for (size_t i = 0; i < libs_.size(); ++i) {
        const auto& lib = libs_[i];
        const QJsonObject meta =
            lib.loader ? lib.loader->metaData().value("MetaData").toObject()
                       : QJsonObject();
        qInfo().noquote()
            << QString("plugins: %1 v%2 (%3 extensions) [%4]")
                   .arg(meta.value("name").toString(QStringLiteral("?")),
                        meta.value("version").toString(QStringLiteral("1.0")))
                   .arg(std::count_if(extensions_.begin(), extensions_.end(),
                                      [i](const PluginExtension& e) {
                                          return e.lib == (int)i;
                                      }))
                   .arg(lib.file.c_str());

        for (const auto& e : extensions_) {
            if (e.lib != (int)i)
                continue;
            qInfo().noquote() << QString("  %1 %2 %3")
                                     .arg(kind_name(e), -13)
                                     .arg(e.id(), -24)
                                     .arg(e.title());
        }
    }
    for (const auto& p : problems_)
        qWarning().noquote() << "problem:" << p.file.c_str()
                             << p.message.c_str();
    return problems_.empty();
}

} // namespace qnesto
