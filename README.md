# QNesto

A **plugin-based application framework** in C++26. The shell owns the
window (menu, status, center/right/bottom surfaces); everything else is a
plugin that reaches the shell through a **contract** (`ShellInterface`),
never through a raw `MainWindow*`. Communication between plugins goes
through **loomchannel** (the single bus).

## Dependencies

- **Qt 6.12+** (Widgets, Quick, QuickWidgets, Qml) — `qt6-base`, `qt6-declarative`
- **GCC 16+** with `-freflection` (C++26 reflection support)
- **loomchannel** (git submodule in `external/loomchannel`)
- **CMake 3.16+** or **qmake6**

On Arch/Omarchy:
```bash
sudo pacman -S qt6-base qt6-declarative gcc cmake
```

## Building

Clone with the submodule:

```bash
git clone --recursive https://github.com/sheep-farm/qnesto.git
cd qnesto
```

If the repository is already cloned:

```bash
git submodule update --init --recursive
```

Then build:

```bash
mkdir -p build && cd build && qmake6 ../qnesto.pro && make -j$(nproc)
cd ../haylang-studio && ./build.sh
```

Requires Qt 6.12+, GCC 16+ with `-freflection`.

## Running

```bash
./build/qnesto [--plugins-dir DIR] [--check-plugins] [screenshot.png]
```

Plugins are discovered in `plugins/` next to the executable, via
`--plugins-dir`/`--plugin-dir` (repeatable; an explicit directory replaces
the default discovery list), or in XDG data dirs.

## Model graphs

The `econograph` plugin turns Hayashi workflows into a node graph with typed
ports, persistent sessions, incremental runs, declarative `@DATAFRAME`,
`@TEXT` and `@GRAPH` views, and context-sensitive `@EXPORT` file outputs:

```hay
@OUT[fit, 1, DataFrame] = fit

@DATAFRAME(fit, title = "Fitted data")
@DATAFRAME(fit, view = "chart", title = "Fitted chart")

@GRAPH(fit) {
  aes(x = educ, y = lwage, color = factor(female))
  geom_point(alpha = 0.3)
  geom_smooth(method = ols, se = false)
  facet_wrap(by = female, ncol = 2)
  theme_minimal()
}
```

The full guide — node model, directives, execution, `@GRAPH` grammar, live
panels, plot backends, examples and troubleshooting — is in
[`haylang-studio/econograph/README.md`](haylang-studio/econograph/README.md).

The planned boundary between the Hayashi econometric core and the
presentation/orchestration layers is recorded in
[`HAYASHI_SCOPE.md`](HAYASHI_SCOPE.md).

## Pure Hayashi scripts and debugger

The `editor` plugin handles standalone `.hay` / `.mhay` files: it shares the
same `CodeEditor`/Hayashi highlighter as Econograph script tabs, so the active
JSON theme's `editor` section controls colors and font live. It also provides
inline hex color swatches, save/dirty tracking and workspace restore.

Run, Debug and their state machine are unified at the shell level for every
valid execution context: a Node Graph canvas or script-node editor tab is a
graph context, and a pure `.hay` document is a script context. The menus,
shortcuts and enabled states all reflect that one state:

- **Run** (`F5`) always runs normally: a `.hay` script with `hay`, or the
  whole graph from the canvas **or from a script-node editor tab**.
- **Debug** (`Ctrl+F5`) starts debugging, or continues when paused. In a
  graph context it is one graph debug session covering node breakpoints and
  script-node line breakpoints; when a script node with line breakpoints is
  reached, its editor opens and the session pauses there. In a `.hay` context
  it launches `hay dap <file>`.
- **Stop** (`Shift+F5`) stops whichever run/debug session is active. Running
  while a debug session is paused stops the debug session and starts a normal
  run. **Step Over** is `F10` (node or script line), **Step Into** `Ctrl+F11`,
  **Step Out** `Shift+F11`, and **Toggle Breakpoint** `F9` (node on the canvas
  or line in the script editor). Run/Debug menus are hidden on tabs that are
  neither a graph nor a code document.

The right-hand **Sidebar** (shown with `View → Toggle Sidebar`) holds the
shared **Debug** panel: Continue/Stop/Step Over/Step Into/Step Out controls,
lazy Locals and Globals variables, expression evaluation, and DataFrame/Graph
snapshot views for DataFrame variables. See
[`haylang-studio/editor/README.md`](haylang-studio/editor/README.md).

Running or debugging a `.hay` script streams output to the bottom
**Hayashi (Console)** tab: command invocation, stdout/stderr, process exit or
debug session status, styled from the active JSON theme's `console` section.
Closing it explicitly keeps automatic output from reopening it until
`View → Toggle Console` is used again.

## Center split

`View → Split Below` (`Ctrl+\`) moves the active tab of the focused center
pane into a new pane below it (a horizontal split). `View → Split Right`
(`Ctrl+Shift+\`) moves it to the right (a vertical split). Both need at
least two tabs in the focused pane.

Splits are local and nest: in a 2×2 grid, splitting the bottom-right pane
only affects that quadrant, and the new split can use either orientation
regardless of its parent. Drag tabs between center panes with the mouse.
When a pane loses its last tab it collapses, the surrounding split
disappears, and its sibling is promoted; when every tab is on one side the
whole split is gone. The original center pane settles as a hidden signal hub
if it empties.

The focused pane's tabs are brighter and carry a thin accent border, while
the other groups recede.

When the center is split, every tab carries custom flat controls on its
right: maximize/restore and close. The selected tab's controls are bright,
the others muted. Double-click a tab, the empty part of its tab bar, or the
maximize/restore control to toggle. The maximize control is disabled when
the pane already fills the center; the custom close replaces the native tab
close.

`Ctrl+W` (`File → Close Tab`) closes the current tab of the focused center
pane, whatever the tab's plugin. Closing or opening tabs keeps the pane
maximized (closing its last tab collapses it); creating another split
restores the tree first.

Right-clicking a tab opens a popup menu listing the other tabs in that tab
area; choosing one switches to it (and focuses that center pane). This works
for center panes as well as the bottom Console and right Sidebar tab bars.
Context actions appear
when they can apply: **Split Below** (`Ctrl+\`) and **Split Right**
(`Ctrl+Shift+\`) for center tabs when the pane has another tab to keep,
**Move Tab to New Window** for center tabs, and **Close Tab**, **Close Tabs to
the Right** (when the clicked tab is not last) and **Close Other Tabs** (when
another tab exists) for both center and bottom tabs.

## Multiple windows

`View → New Window` (`Ctrl+Alt+Shift+N`) opens another independent top-level QNEsto
window. Every window has:

- its own complete menu bar, built from the same `MenuRegistry` tree; menu
  actions are routed to the window whose menu is open (its active center pane
  and current tab are the shell target while the menu is open or an action
  fires);
- its own center split tree, bottom Console and right Sidebar (the layout
  channels act on the active window);
- its own tab bars, tab context menu and drag-and-drop targets.

Center tabs can be moved between windows by dragging them onto another
window's tab bar or center area. Dragging a tab out of every tab bar (for
example to another monitor) opens a new window at the cursor with that tab.
The right-click menu's **Move Tab to New Window** does the same without
dragging. A window with no center tabs closes automatically after its last
non-project tab is closed or moved elsewhere; if the primary shell window
becomes empty while another window is visible, it is kept hidden as the
controller and focus moves to that window. Empty windows are omitted from
saved workspace snapshots and stale empty entries are skipped on restore.
Closing a window with `Qt::WA_DeleteOnClose` removes it from the workspace;
closing the primary window saves the workspace and closes the remaining
windows.

Closing a project tab (or **File → Close Project**) closes all tabs related
to that project across every workspace window (script editors,
`@GRAPH`/`@DATAFRAME`/`@TEXT` views and its Console tab), while the window that owned the project
canvas stays open empty so another project can be selected from the File
menu. Other open projects are untouched.
Plugins keep using `ShellInterface::window()` and `center()`, which resolve
to the active/contextual window.

Workspace state stores all windows in `workspace/state` as
`{"windows": [ ... ], "activeWindow": N}`; each entry contains its window
geometry, center split tree, tabs, active pane and Console/Sidebar state.
Single-window snapshots from older versions are still read and upgraded on
the next save.

The bottom Console height and right Debug Sidebar width are remembered
across runs and reapplied when a plugin brings the panels back.
`ShellInterface::center()` returns the focused center pane, so plugins
continue to use the same calls; plugin-level menu state connected to the
original center tab widget is forwarded automatically.

The menu bar is dynamic: it stays visible for Node Graph projects and for
pure `.hay` editor tabs, and shows only menus that apply to the focused tab
(`Graph` is hidden on a `.hay` document; `Run` and `Debug` follow the unified
execution context and are hidden on tabs that are neither graph nor code).

`View → Toggle Console` controls the bottom console; it starts hidden and
stays hidden until toggled, even when plugins add pages to it. When the user
explicitly closes the Console (closing its tab or toggling it off), automatic
log output never reopens it: it only returns on an explicit `Toggle Console`
action. Workspace windows with a Node Graph project or a pure `.hay` editor
tab may show the Console; editor-only windows keep both the menu bar and
Console available for their `.hay` commands and debug output, and the Console
hides automatically when the last document tab leaves a window. Empty windows
kept open after closing a project retain the menu bar so another project can
be picked from File.
Each project owns its own Console tab in its window. The menu action publishes
`cmd=toggle` intents on `app.console` (also accepting `cmd=show|hide`), and the
shell broadcasts the resulting visibility state on the same channel.
`View → Toggle Sidebar` controls the right side panel through `app.variables`
(`cmd=toggle|show|hide` and `cmd=select view=<name>`); the editor Debug panel
adds itself there on demand.

## Themes

QNEsto application themes are user-authored JSON files. The bundled
`themes/default.json` is the fallback theme; user themes are discovered in:

```text
~/.config/QNEsto/themes/*.json      (primary, writable)
<install>/share/qnesto/themes/*.json
$XDG_DATA_HOME/qnesto/themes/*.json
```

`View → Theme` is a dynamic checkable list of every valid JSON theme plus
**Theme Editor...** and **Open Themes Folder...**. The selected theme id (the
JSON filename without `.json`) is applied immediately to every window and
persisted in `QSettings("QNEsto", "QNesto")` under `appearance/themeId`.

**Theme Editor...** edits the active theme in a dialog: display name, theme
id/file name, dark flag, palette roles, QSS stylesheet and all appearance
sections (Canvas, Node, Text Output, Code Editor, Console). **Save** writes
`~/.config/QNEsto/themes/<id>.json` (overriding a bundled theme of the same
id); **Save as New Theme...** asks for a new id. The saved theme is applied
live immediately and appears in the Theme submenu.

A theme JSON object supports:

- `name` — display name in the menu;
- `dark` — boolean surface mode (inferred from the palette when omitted);
- `palette` — Fusion palette roles: `window`, `windowText`, `base`,
  `alternateBase`, `toolTipBase`, `toolTipText`, `text`, `button`,
  `buttonText`, `brightText`, `link`, `highlight`, `highlightedText`,
  `placeholderText`, `disabledText`, `disabledWindowText`,
  `disabledButtonText`;
- `stylesheet` — optional Qt style sheet (may reference `palette(...)` roles);
- `appearance` — optional default appearance sections consumed by plugins:
  `canvas`, `node`, `text`, `editor`, `console` (the complete key list is in
  `themes/default.json` and `themes/README.md`).

The shell switches Fusion palette and stylesheet, and
`ShellInterface::themeAppearance()`, `themeList()`, `currentThemeId()`,
`applyTheme(id)` and `themesDirectory()` expose the theme system to plugins.
`themeObject()` broadcasts `themeChanged` (and `darkChanged` when the surface
mode changes) so open panels, Econograph script editors, `@TEXT` views,
Consoles and canvases update live. The only project-local appearance override
is **Node** color: per-node `style.node` and project default node colors
(top-level `style.node`). Canvas, Text Output, Code Editor and Console
appearance come exclusively from the active global JSON theme. See
`themes/README.md` for the complete schema and an example.

## Workspace persistence

QNEsto persists the current workspace across restarts in
`QSettings("QNEsto", "QNesto")` under `workspace/state`:

- one entry per top-level window in `"windows"`: window geometry, the center
  split tree (nested horizontal/vertical splits and their sizes), every
  pane's open tabs in order, the current tab of each pane, and the active
  pane;
- the bottom Console tabs (order, current tab), whether the panel is
  visible (`consoleVisible`), and whether it was explicitly closed
  (`consoleExplicitlyClosed`, which keeps automatic log output from reopening
  it);
- the right Sidebar tabs (order, current tab) and whether it is visible
  (`sidebarVisible`);
- `activeWindow` indexes the window that had focus;
- panel sizes remain in the existing `layout/*` settings keys.

Plugins take part through three appended `ShellInterface` methods:

```cpp
// Register how to rebuild a widget from its saved JSON state. The state
// always carries a string "type" matching this factory key.
shell->registerWorkspaceFactory("myplugin.panel", [](const QJsonObject& state) {
    return new MyPanel(state);   // return nullptr to skip (missing file, ...)
});

// Attach a small state descriptor to a widget; widgets without one are not
// persisted. The descriptor must contain {"type": "myplugin.panel"}.
shell->setWorkspaceState(widget, QJsonObject{
    {"type", "myplugin.panel"}, {"path", path}});

// Optional: capture live state when the workspace is saved (text buffers,
// log contents, project graphs, ...). Takes precedence over the static state.
shell->setWorkspaceStateCapture(widget, [widget]() {
    return QJsonObject{{"type", "myplugin.panel"}, {"text", widget->text()}};
});
```

Restoration runs before the window is shown. Factories may depend on widgets
restored earlier (for example an Econograph script tab needs its project
canvas), so the shell retries unresolved tabs for up to four passes and skips
anything still missing. A pane whose tabs cannot be restored collapses away;
if no center tab survives, the normal startup layout is kept. Restored
widgets are re-tagged with their descriptor, so the next session saves them
again.

Built-in participants:

| Plugin | Types persisted |
| --- | --- |
| Editor | `editor.file` — file-backed tabs reload from disk; untitled tabs keep their text |
| Econograph | `econograph.project` (saved path, or inline JSON for untitled projects), `econograph.script`, `econograph.graph`, `econograph.dataframe`, `econograph.log` |
| Quote Watch | `quotewatch.main`, `quotewatch.hayashi` |
| Runner | `runner.log` (including log text) |

Transient tabs without a registered factory (for example the editor Debug
panel) are simply not saved; Console visibility is still restored. If
Quote Watch was the only startup source of center tabs it opens its default
page when no restored center tabs exist, and does not reopen a tab the user
had closed when other restored tabs are present.

Invalid or empty saved JSON is ignored. Missing files, nodes or outputs cause
the corresponding tab to be skipped rather than blocking the rest of the
workspace.

## Writing a plugin

A plugin is a native Qt plugin (`.so`) with three files: `.pro`, `.cpp`,
`.json`. Register it in `plugins/plugins.pro`.

```cpp
#include "sdk/qnesto_contract.h"
#include "sdk/qnesto_plugin.h"
#include "sdk/qnesto_menu.h"
#include "sdk/qnesto_topcomponent.h"

using qnesto::sdk::HostContext;
using qnesto::sdk::MenuAction;
using qnesto::sdk::PluginInterface;
using qnesto::sdk::TopComponent;
using qnesto::sdk::register_top_components;
namespace caps = qnesto::sdk::caps;

namespace {
struct Controller {
    HostContext* host = nullptr;

    [[=TopComponent{"center", "My Panel", caps::Closeable}]]
    QWidget* create() { return new QLabel("hello"); }

    [[=MenuAction{"tools", "&Tools", "", 5}]]
    void menuTools() {}

    [[=MenuAction{"tools/run", "Run", "F5", 0}]]
    void run() { /* ... */ }

    // MenuAction fields: menu, label, shortcut, ordinal, separatorBefore,
    // separatorAfter, enabled (default true). Items without a real action
    // should pass enabled=false to appear greyed out.
};
}

class MyPlugin : public QObject, public PluginInterface {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QNESTO_PLUGIN_IID FILE "myplugin.json")
    Q_INTERFACES(qnesto::sdk::PluginInterface)
public:
    void initialize(HostContext* host) override {
        controller_.host = host;
        if (host && host->shell()) {
            host->shell()->menuRegistry().registrar(controller_);
            register_top_components(controller_, host);
        }
    }
    QList<QObject*> extensions() override { return {}; }
private:
    Controller controller_;
};
#include "myplugin.moc"
```

## The contract

- `HostContext::shell()` returns `ShellInterface`: `window()` (the real
  `QMainWindow`), `center()`, `addBottomWidget`, `addRightWidget`,
  `menuRegistry()`, `daemonRegistry()`.
- `HostContext::bus()` / `ensure_channel()` give the loomchannel bus.
- Channels carry **facts and owned state** (`documents.*`, `app.*`); the
  UI (status, dialogs, panels) goes through the shell, never through a
  channel.


## Ownership model

- **Plugins own their widgets.** The shell *accommodates* (tabs, panels) but
  never deletes a widget it did not create. Closing a tab calls
  `ShellInterface::closeTab(widget)`, which removes it from the surface and
  emits `tabClosed(QWidget*)` so the owner can delete or keep it.
- **Pointers to widgets in controllers should be `QPointer<QWidget>`**, so
  they become null automatically if the widget is destroyed.
- **Subscriptions are RAII.** A discarded `Connection` disconnects
  immediately — store it (e.g. in a `unique_ptr<Connection>` or a vector)
  for the lifetime of the subscription.
- **Daemons own their resources.** `DaemonStop` must release timers,
  threads and connections; the host calls `stopAll()` in reverse priority
  order on shutdown.
## Versioning

`sdk/qnesto_version.h` defines `QNESTO_VERSION_*` and `QNESTO_PLUGIN_IID`.
Bump the IID suffix on any breaking change to the plugin vtables.

## Roadmap

The graphics/ggplot2-style milestone criteria live in [ROADMAP.md](ROADMAP.md).

## License

QNesto and the plugins in this repository are distributed under the GNU Lesser
General Public License, version 3 or later (`LGPL-3.0-or-later`). See
[`LICENSE`](LICENSE), [`COPYING.LESSER`](COPYING.LESSER) and
[`COPYING`](COPYING).

Third-party notices are in [`NOTICE`](NOTICE): `external/loomchannel` is a
MIT-licensed git submodule, Qt is linked under its LGPL terms, and no
third-party datasets are bundled.
