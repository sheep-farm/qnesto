# Editor

Text editor for QNesto. File tabs are `EditorWidget`s that publish
`app.open` on the bus; the FILE and EDIT menus act on the focused document
only.

## Files

| File | Role |
| --- | --- |
| `editor.cpp` | `EditorWidget` (tab), controller and menus |
| `../common/hay_debug_session.h/.cpp` | Shared DAP debugger panel/session used by this editor and Econograph node script tabs |
| `../common/hay_dap_client.h/.cpp` | Debug Adapter Protocol client for `hay dap <script>` |
| `../common/code_editor.h` | Shared `CodeEditor` + Hayashi highlighter (gutter, breakpoints, debug line, hex swatches) also used by Econograph script tabs |
| `../common/editor_appearance.h` | Per-module active JSON theme `editor` appearance bridge |
| `editor.pro` | Plugin build (Qt Widgets) |

## Menus

FILE has New/Open/Save/Save As/Close. EDIT has Undo/Redo/Cut/Copy/Paste/
Select All. Commands arrive from the menu bar as `editor.commands` payloads
with a `cmd` field; `EditorWidget` handles them only while it is the current
tab.

Save writes the buffer and clears the dirty marker in the tab title.
Untitled documents open the Save As dialog.

## Debugging Hayashi scripts

Open a `.hay` file in this editor and press `F5` to run it normally or set
breakpoints and press `Ctrl+F5` to debug. The editor saves the document and
launches `hay dap <file>` for debugging; the Hayashi debug adapter is a child
process speaking DAP over stdin/stdout. Open `.hay`
and `.mhay` files from **File → Open...** (the file dialog lists Hayashi
scripts first), or switch back to node graphs for Econograph projects.

The editor uses the same shared `CodeEditor`/Hayashi highlighter and
`HayDebugSession` as the Econograph node script tabs. Colors and font come from the active global JSON
theme's `editor` section (`background`, `text`, `gutterBackground`,
`gutterText`, `currentLine`, `keyword`, `directive`, `string`, `number`,
`comment`, `fontFamily`, `fontSize`) and update live when **View → Theme**
changes. Breakpoint dots, the stopped-line arrow and debug-line highlight sit
on top of that theme.

Running or debugging also opens a bottom **Console** tab named
`Hayashi (Console)`. It shows the command or script path at start, every
stdout/stderr chunk (including script `print` output, process output and DAP
runtime errors) and the exit/session end/stop/error status, styled from the
theme's `console` section. If the user closes the Console tab, automatic
output no longer reopens it; `View → Toggle Console` reattaches the same tab
with its text preserved.

The `hay` executable is looked up in this order:

1. `$HAY` (if it points to an existing file)
2. `PATH`
3. `~/.local/bin/hay`

### Shortcuts

| Action | Shortcut |
| --- | --- |
| Run normally | `F5` |
| Start / Continue debugging | `Ctrl+F5` |
| Toggle breakpoint (cursor line) | `F9` |
| Step over | `F10` |
| Step into | `Ctrl+F11` (F11 is Full Screen) |
| Step out | `Shift+F11` |
| Stop run or debug session | `Shift+F5` |

The same unified **Run**/**Debug** actions apply to Econograph script-node
tabs; there the Run action runs the whole graph and the Debug action is the
graph debug session (with line breakpoints pausing inside the script).

A breakpoint is also toggled by clicking the gutter. Breakpoints are
line-based, survive closing and reopening a document, and are re-sent
whenever they change; while the program is paused they are sent again before
the next continue/step.

### Debug panel

The first debug start adds a **Debug** tab to the right side. The panel is
deliberately minimal for now:

- The stopped line gets a green arrow in the gutter and a yellow
  full-width highlight.
- **Controls**: the current status (`Paused (breakpoint)`, `Running…`,
  `Finished`) plus icon buttons for Continue, Stop, Step Over, Step In and
  Step Out; each tooltip carries the matching shortcut. Icons come from the
  desktop theme (`media-playback-*`, `debug-step-*`), falling back to
  Breeze when the active theme lacks the debug artwork, then to Qt glyphs.
  While the script is running only Stop stays enabled; while it is paused
  Start (Continue), the steps and the breakpoint toggle are available.
- **Variables**: Locals and Globals of the innermost frame. Children are
  requested lazily when a node is expanded, so large DataFrames are not
  serialized up front.
- **Evaluate**: one expression in the innermost frame; the result shows the
  value and its type.
- **DataFrame view**: right-click a variable whose type is `DataFrame` (or
  double-click it) and choose *View DataFrame...* for a read-only table, or
  *View Graph...* for a chart of its numeric columns (dates on the X axis
  when the first column looks like dates). Auto mode draws cross-sectional
  data as points and fitted/predicted series as lines; a date axis uses
  lines. The Style selector switches Auto/Lines/Points. The tab is a
  snapshot taken while paused; each column is capped at 100 values by the
  debug adapter.

The call stack list is not shown; script output and errors are shown in the
bottom **Hayashi (Console)** tab instead.

An untitled document is saved (Save As) before debugging, because the
adapter needs a file path.

### Adapter behaviour worth knowing

- `initialize`, `launch`, `setBreakpoints`, `stackTrace`, `scopes`,
  `variables` and `evaluate` answer with a DAP response.
- `continue`, `next`, `stepIn`, `stepOut`, `pause` and `disconnect` are
  fire-and-forget in the Hayashi adapter: there is no response. The UI waits
  for the `stopped` or `terminated` event instead.
- Lines are 1-based; frame ids are 0-based.
- Breakpoints remain active after `continue`, so a loop can stop repeatedly.

## WebAssembly

`QProcess` does not exist on Qt for WebAssembly. `../common/hay_dap_client.cpp`
compiles a stub there: the debug menu and panel still exist, but Start
reports that debugging is unavailable in the web build.
