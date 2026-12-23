// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QJsonObject>
#include <QMainWindow>
#include <QString>
#include <QWidget>

#include "qnesto_plot.h"

#include <any>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace qnesto::sdk {

class TopComponentInterface;
class MenuRegistry;
class DaemonRegistry;

class Subscriber {
public:
    virtual ~Subscriber() = default;
    virtual void on_message(void* sender, int event, const std::any& payload) = 0;
};

class Connection {
public:
    Connection() = default;
    explicit Connection(std::function<void()> d) : d_(std::move(d)) {}
    ~Connection() { if (d_) d_(); }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    Connection(Connection&& o) noexcept : d_(std::move(o.d_)) { o.d_ = nullptr; }
    Connection& operator=(Connection&& o) noexcept {
        if (this != &o) { if (d_) d_(); d_ = std::move(o.d_); o.d_ = nullptr; }
        return *this;
    }
private:
    std::function<void()> d_;
};

class Channel {
public:
    virtual ~Channel() = default;
    virtual const std::string& id() const = 0;
    virtual Channel& set_content(std::any content) = 0;
    virtual std::any content() const = 0;
    virtual bool is_open() const = 0;
};

class AppBus {
public:
    virtual ~AppBus() = default;
    virtual Connection subscribe(const std::string& id, std::shared_ptr<Subscriber> sub) = 0;
    virtual std::shared_ptr<Channel> channel(const std::string& id) const = 0;
    virtual bool has_channel(const std::string& id) const = 0;
};

using WorkspaceFactory = std::function<QWidget*(const QJsonObject&)>;
using WorkspaceCapture = std::function<QJsonObject()>;

struct ThemeInfo {
    QString id;
    QString name;
    bool dark = true;
};

// Unified execution/debug state machine. Plugins register a target for the
// center tabs they own; the shell dispatches Run/Debug/Stop/Step/Breakpoint
// to the target of the active tab and exposes one state snapshot to the
// unified menus.
enum class RunDebugPhase { Idle, Running, Paused };

struct RunDebugState {
    bool available = false;
    RunDebugPhase phase = RunDebugPhase::Idle;
    bool debug = false;        // the active session is a debug session
    bool canRun = false;       // Run is always allowed while available
    bool canDebug = false;     // Start, or Continue while paused
    bool canStop = false;
    bool canStepOver = false;  // node step on canvas, line step in a script
    bool canStepInto = false;
    bool canStepOut = false;
    bool canBreakpoint = false;
};

class RunDebugTarget {
public:
    virtual ~RunDebugTarget() = default;
    // True when this target owns execution for the given center tab.
    virtual bool owns(QWidget* activeTab) const = 0;
    virtual RunDebugState state(QWidget* activeTab) const = 0;
    virtual void run(QWidget* activeTab) = 0;
    virtual void debug(QWidget* activeTab) = 0;
    virtual void stop(QWidget* activeTab) = 0;
    virtual void stepOver(QWidget* activeTab) = 0;
    virtual void stepInto(QWidget* activeTab) {}
    virtual void stepOut(QWidget* activeTab) {}
    virtual void toggleBreakpoint(QWidget* activeTab) = 0;
};

class RunDebugCoordinator {
public:
    virtual ~RunDebugCoordinator() = default;
    virtual void registerTarget(RunDebugTarget* target) = 0;
    virtual void unregisterTarget(RunDebugTarget* target) = 0;
    virtual RunDebugState state() const = 0;
    virtual bool run() = 0;
    virtual bool debug() = 0;
    virtual bool stop() = 0;
    virtual bool stepOver() = 0;
    virtual bool stepInto() = 0;
    virtual bool stepOut() = 0;
    virtual bool toggleBreakpoint() = 0;
    virtual void notifyStateChanged() = 0;
    virtual void addStateListener(std::function<void()> listener) = 0;
};

class ShellInterface {
public:
    virtual ~ShellInterface() = default;
    virtual QMainWindow* window() = 0;
    virtual QWidget* center() = 0;
    virtual void addBottomWidget(QWidget* w, const QString& title, int caps = 0) = 0;
    virtual void addTopComponent(const QString& area, QWidget* widget, const QString& title, int caps = 0, const QString& viewId = {}, const QString& iconId = {}) = 0;
    virtual void closeTab(QWidget* widget) = 0;
    virtual QObject* themeObject() = 0;
    // Legacy slot kept for vtable compatibility; use applyTheme(id).
    virtual void setTheme(bool dark) { Q_UNUSED(dark); }
    virtual MenuRegistry& menuRegistry() = 0;
    virtual DaemonRegistry& daemonRegistry() = 0;
    // Appended after the original surface API so existing plugin builds keep
    // their vtable slots. Tiling step: move the active tab of the focused
    // center pane into a new pane below or to the right of that same pane.
    virtual void splitCenterDown() = 0;
    virtual void splitCenterRight() = 0;
    // Appended for plot backend plugins (native, ggplot2-style, ...).
    virtual PlotBackendRegistry& plotBackends() = 0;
    // Appended for plugin-provided geoms/stats/scales.
    virtual PlotExtensionRegistry& plotExtensions() = 0;
    // Appended for workspace persistence. A widget becomes restorable when
    // its owner registers a factory for its state `type` and attaches a state
    // descriptor with setWorkspaceState (or a capture callback for live
    // values). The state object must carry a string `type` matching a
    // registered factory; widgets without state are not persisted.
    virtual void registerWorkspaceFactory(const QString&, WorkspaceFactory) {}
    virtual void setWorkspaceState(QWidget*, const QJsonObject&) {}
    virtual void setWorkspaceStateCapture(QWidget*, WorkspaceCapture) {}
    // Appended for multi-window shells: open a new empty workspace window.
    virtual void openNewWindow() {}
    // Window-scoped bottom Console helpers. `anchor` is a widget (normally a
    // project canvas) whose workspace window owns the Console tab.
    virtual void addBottomWidgetFor(QWidget* anchor, QWidget* w,
                                    const QString& title, int caps = 0) {
        Q_UNUSED(anchor);
        addBottomWidget(w, title, caps);
    }
    virtual void showConsoleFor(QWidget* anchor) { Q_UNUSED(anchor); }
    // Per-widget close guard. The shell calls it before closing the widget's
    // tab, its workspace window, or exiting the application. Returning false
    // cancels that close. Widgets without a guard close normally.
    virtual void setCloseGuard(QWidget* widget, std::function<bool()> guard) {
        Q_UNUSED(widget);
        Q_UNUSED(guard);
    }
    // JSON-defined global themes. The active theme supplies the shell palette,
    // stylesheet and the default appearance sections used by plugins.
    virtual QJsonObject themeAppearance() const { return QJsonObject{}; }
    virtual QString currentThemeId() const { return QString(); }
    virtual std::vector<ThemeInfo> themeList() const { return {}; }
    virtual bool applyTheme(const QString& id) { Q_UNUSED(id); return false; }
    virtual QString themesDirectory() const { return QString(); }
    virtual void editTheme() {}
    // Register a callback invoked when the user explicitly shows the Console
    // (View > Toggle Console or `cmd=show` / opening `cmd=toggle`). Plugins
    // whose Console tab the user closed can reattach it here; automatic log
    // output uses showConsoleFor() and never invokes this hook.
    virtual void addConsoleRevealHandler(std::function<void()> handler) {
        Q_UNUSED(handler);
    }
    // Right-hand Sidebar panel (used by the editor Debug view). Appended for
    // ABI compatibility; the sidebar starts hidden until the user toggles it.
    virtual void addRightWidget(QWidget* w, const QString& title, int caps = 0) {
        Q_UNUSED(w); Q_UNUSED(title); Q_UNUSED(caps);
    }
    // Unified Run/Debug coordinator. Plugins register their tab target here;
    // the unified menus and shortcuts are driven only by this state machine.
    virtual RunDebugCoordinator* execution() { return nullptr; }
};

class HostContext {
public:
    virtual ~HostContext() = default;
    virtual AppBus* bus() = 0;
    virtual ShellInterface* shell() { return nullptr; }
    virtual Channel* ensure_channel(const char* id) = 0;
    virtual std::string project_root() const { return {}; }
    virtual void dispatch(std::function<void()> fn) = 0;
    virtual void quit(int code) = 0;
};

// Species
class ExtensionInterface {
public:
    virtual ~ExtensionInterface() = default;
    virtual QString id() const = 0;
    virtual QString title() const = 0;
    virtual int ordinal() const { return 0; }
    virtual int caps() const { return 0; }
};

class TopComponentInterface : public ExtensionInterface {
public:
    virtual QString area() const = 0;
    virtual QWidget* create(HostContext*) = 0;
};

class DaemonInterface : public ExtensionInterface {
public:
    virtual void start(HostContext*) = 0;
    virtual void stop() = 0;
    virtual int priority() const { return 0; }
};

class PluginInterface {
public:
    virtual ~PluginInterface() = default;
    virtual void initialize(HostContext*) = 0;
    virtual void shutdown() {}
    virtual QList<QObject*> extensions() = 0;
};

} // namespace qnesto::sdk
