# Econograph

Econograph is the model-graph plugin for QNesto. It turns a Hayashi workflow
into a canvas of nodes, ports and wires, keeps the data in a persistent
session, and gives declarative table/chart views and live graph views.

This document is both a tutorial and a reference. Start with *Quick start*;
then use the grammar section when you are writing an `@GRAPH` block.

A printable manual is available in `manual/econograph-manual.tex` (built PDF:
`manual/econograph-manual.pdf`; run `make` in `manual/` to rebuild it).

---

## The mental model

```text
QNesto shell
  └── GraphCanvas (a project tab)
        ├── Graph
        │     ├── Node  ── script + ports + outputs
        │     └── Edge  ── value/reference between ports
        ├── Hayashi session (hay-server / hay / wasm)
        ├── ModelRuntime (clock, versions, coalesced runs)
        └── Views
              ├── @DATAFRAME table / chart
              ├── @TEXT summary panel
              └── @GRAPH panel
```

| Concept | Meaning |
| --- | --- |
| **Project** | One `GraphCanvas` tab, its graph and its session |
| **Graph** | Nodes, edges, feedback flags and iteration settings |
| **Node** | A computation with input/output ports and a script |
| **Port** | A typed value slot; outputs can feed several inputs |
| **Session** | The Hayashi runtime holding DataFrames, models and refs |
| **Dirty node** | A node that must run in the next incremental run |
| **View** | A table or graph attached to an output, not a new port |
| **Plot backend** | The renderer plugin; `ggnative` is the only implementation |

The graph is **dataflow**, not an imperative script. A node never calls
another node directly. Values travel along edges; the engine evaluates nodes
in topological order.

---

## Quick start

Build the shell and the plugins:

```bash
cd qnesto
mkdir -p build && cd build
qmake6 ../qnesto.pro
make -j"$(nproc)"
cd ../haylang-studio
./build.sh
cd ..
```

Run:

```bash
./build/qnesto --plugins-dir haylang-studio
```

To open a project at startup, pass its path positionally to the QNEsto
command:

```bash
./build/qnesto --plugins-dir haylang-studio path/to/project.json
```

This is handled entirely by the Econograph plugin: the QNEsto shell does not
interpret project arguments. The plugin recognizes positional `.json`/`.sim`
paths (skipping `--plugin-dir`/`--plugins-dir` values and the host's `.png`
screenshot argument), resolves relative paths from the working directory,
opens a new project tab or focuses the tab if that project is already open
(for example from the restored workspace), and reports a failed load in the
status bar. `File → Open Project...` continues to work as before, and
`File → Recent Projects` lists projects opened or saved recently (up to 12,
existing files only), with a separator and **Clear Recents** after the list;
when the list is empty the submenu shows a disabled placeholder instead.
Closing a project tab or **File → Close Project**
closes all script/`@GRAPH`/`@DATAFRAME`/`@TEXT` tabs and the project's
Console tab belonging to that project across every window while keeping its
workspace window open for the next project.

A modified project shows ` *` after its tab name. Closing its project tab,
closing its workspace window, or exiting the application with unsaved project
changes asks **“Do you want to save the changes to …?”** with **Save**,
**Discard** and **Cancel**. **Save** on an untitled project opens the Save As
dialog; cancelling that dialog or choosing **Cancel** keeps the project open.
**File → Auto Save** is a checkable global option persisted in QSettings
(`QNEsto/Econograph`, key `autoSave`). When enabled, projects with a file path
are saved automatically shortly after each edit (and flushed before closing);
untitled projects still ask for a path on close.

With `examples/graph_macro.json` open, then:

1. The project opens on its node canvas.
2. Press **F5** to run the graph. As each node with a declared `@GRAPH`
   output executes, its graph tab opens in the background (debug runs open
   them step by step as nodes execute) without stealing focus from the canvas.
3. If a graph or DataFrame view was closed, run the node again (F5): the
   declared `@GRAPH`/`@DATAFRAME` tabs reopen without duplicating existing
   ones.
4. Choose **Graph → Refresh** and pick `Off`, `Every 1 second`, `Every 2
   seconds`, etc. The active policy carries a check mark and applies to the
   open graph panels; `Off` is the default and still applies results from
   explicit runs.

In the browser, the same graph runs on the Hayashi wasm module; there is no
`hay-server`, so rich objects are limited to the wasm data plane.

---

## Projects and sessions

A project is a JSON file containing nodes, edges and scripts. The script is the
source of truth: when the project is loaded, econograph reparses `@IN`,
`@OUT`, `@GRAPH` and the other directives.

On desktop the canvas uses a **persistent `hay-server` process**. That is where
DataFrames, models and other rich objects live. If `hay-server` is unavailable,
the canvas falls back to one-shot `hay` processes; scalar scripts still run,
but rich objects cannot be kept between nodes.

Session variables are namespaced per node:

```text
__n<id>_in_<port>
__n<id>_inlist_<port>
__n<id>_out_<port>
```

so one node cannot overwrite another node's values.

A node passes a rich object to a downstream node by **reference**, not by
serializing the DataFrame. Feedback edges are different: they carry a JSON
snapshot because they represent the previous iteration.

Only **observed** outputs are materialized as full envelopes for the host/UI:
outputs declared by `@GRAPH`, `@DATAFRAME` or `@TEXT`, outputs referenced by an
open live panel, and small scalar outputs. Other rich outputs keep just a
lightweight descriptor (`kind`, `summary`) plus their session reference and
are fetched on demand when a panel opens or an output request asks for them. This
keeps large intermediate DataFrames out of the daemon publication channel
without changing the reference-based calculation path. Feedback graphs still
materialize every output because convergence needs snapshots; legacy daemon
clients that never send the `watch` request keep the all-outputs behavior.

> A live view is attached to its canvas. Closing the source project invalidates
> its views instead of keeping a model running in the background. Moving the
> session and scheduler to a project daemon is the next architectural step.

---

## Nodes and ports

A script node has a Hayashi script. Its `@IN` lines create inputs and its
`@OUT` lines create outputs. Dedicated nodes are pass-through nodes; they are
useful for wiring and layout.

```hay
@IN[data, 1, DataFrame]
@OUT[fit, 1, DataFrame]
@OUT[model, 2, Model]

let m = ols(lwage ~ educ + tenure, data)
let fit = keep(data, lwage, educ)

@OUT[fit, 1] = fit
@OUT[model, 2] = m
```

A port declaration can include a label, a one-based cardinal, a default and a
type:

```hay
@IN[data, 1, DataFrame]       // type only
@IN[x, 1, 0, Number]          // numeric default + type
@OUT[model, 1, Model]
@INLIST[models, 1, Model]     // always a list
```

Supported types are `Any`, `Number`, `Bool`, `Text`, `List`, `Matrix`,
`DataFrame`, `Series`, `Model` and `Json`. `Any` is compatible with everything.
`List<T>` accepts a single value and wraps it into a one-element list;
`@INLIST` is the explicit form. Nested lists are rejected.

Ports of the same type share a color; incompatible ports are dimmed while
wiring and refuse the connection. Incompatible existing wires are red and
block the run.

### Fan-in

Numeric fan-in on one input becomes a numeric list. Fan-in of rich objects
needs reference lists and is refused for now.

### Feedback

Closing a cycle automatically marks the closing edge as a feedback edge (a
unit delay). Feedback graphs iterate until the largest output change is below
the tolerance or the iteration limit is reached. Models cannot cross feedback
edges because they cannot be reconstructed from a JSON snapshot.

### Node and canvas appearance

Node colors are the only project-local appearance override.

Right-click a node and choose **Node Colors...** to open its appearance
dialog: node background, border, title and type-label colors, selected
background/border, port outline and labels, execution borders
(running/finished/error), and breakpoint colors. Colors may include alpha;
**Reset to Project Defaults** clears the node's overrides so it follows the
project defaults (or the global theme / built-in palette when none are set).

Right-click the canvas and choose **Default Node Colors...** to edit the
project's default node palette used by every node without its own override.
**Reset to Theme Defaults** clears those project defaults.

The precedence is:

```text
per-node style.node → project default style.node → global theme appearance.node → built-in palette
```

Everything else — canvas background and grid lines, `@TEXT` output colors and
font, Code Editor colors/highlights/font, and Console colors/font — comes
exclusively from the active global JSON theme (**View → Theme**). Those four
sections are no longer stored as project-local overrides; only project node
defaults (top-level `style.node`) and per-node overrides (`style.node` on the
node) persist in a project JSON. They survive save/restore, trigger the normal
modified marker/Auto Save, and do not overwrite the plot style overrides under
`style.ports`.

---

## Script directives

| Directive | Meaning |
| --- | --- |
| `@IN[label,cardinal[,default][,type]]` | Input port; inside the script it expands to the current input value |
| `@INLIST[label,cardinal[,type]]` | Input port always exposed as a list |
| `@OUT[label,cardinal[,type]] = expr` | Output port; assigns `expr` to a session variable |
| `@INIT[port,value]` | Seed an output before the first iteration |
| `@TRACE` / `@TRACE(selector, ...)` | Trace ports or expressions |
| `@LOG(label, expr)` | Log `label = value` |
| `@SHOW(expr)` | Print `expr` at the directive position |
| `@STOP(cond, "message")` | Stop the run when `cond` is true |
| `@PAUSE(cond)` | Pause after this node in a debug run |
| `@ASSERT(cond, "message")` | Stop with an assertion failure |
| `@SEED(n)` | Seed this node's random generator |
| `@GRAPH(output[, options]) { ... }` | Declare a graph for an output |
| `@EXPORT(target, "path/name.ext")` | Export an output to a file after a successful run |
| `@MACRO[name](params) { ... }` | Define a textual user macro in the script |
| `@LOAD_MACRO("file"[, ...])` | Load `@MACRO` definitions from file(s) |
| `@[name](args)` | Expand a user-defined macro |

### `@IN` is immutable

Everything passed through `@IN` is read-only. The binding is a name for the
producer's value in the same session, shared through Hayashi's copy-on-write
values.

```hay
@IN[data, 1]

let local = @IN[data, 1]
generate local z = x + y      // the copy is charged to this node
```

Reading is free. A write through the binding never reaches the producer. To
change a DataFrame, make the copy explicit so its cost is visible.

### User macros

The complete guide (syntax, loading libraries, examples, limits and error
reference) is in [MACROS.md](MACROS.md). A ready-to-use Quote Watch macro
library lives at `examples/macros/quotewatch.mhay`.

`@MACRO` defines a named textual macro written in Hayashi; `@[name](...)`
expands it. Definitions are removed from the program before it runs, and
invocations are expanded before `@IN`/`@OUT`/`@GRAPH` parsing and before the
Hayashi runtime sees the script. Macros are deliberately textual: they do not
introduce closures or a new runtime type.

```hay
@MACRO[square](x) {
  (($x) * ($x))
}
@MACRO[sumsq](a, b = 0) {
  @[square]($a) + @[square]($b)
}
let total = @[sumsq](3, 4)
```

Rules:

- Parameters are `name` or `name=default`; call arguments can be positional or
  `name=value`. Missing required arguments, unknown names and duplicate names
  are reported as errors.
- `$name` or `${name}` in the body is replaced by the argument text verbatim,
  including quotes. `$$` emits a literal `$`; unknown placeholders stay as
  written. Because substitution is textual, quote arguments where the expanded
  Hayashi needs quotes: with `title = "Fitted"` at the call, write
  `labs(title = $title)` in the body (not `labs(title = "$title")`).
- All `@MACRO` definitions reachable from the script and its `@LOAD_MACRO`
  files are collected before expansion, so a macro can call a macro defined
  later. Recursion cycles, expansion deeper than 32 levels and expansions over
  1 MB become script assertion errors instead of hanging.
- Calls are recognized only in code: `@[name]` inside strings and comments is
  left alone. A call without arguments can be written `@[name]()` or `@[name]`.
- A macro body can generate any Hayashi statements and directives, including
  `@OUT`, `@IN` and `@GRAPH` blocks; the expanded script is what the node
  declares and executes.
- Macro libraries must use the `.mhay` extension (distinct from executable
  `.hay` scripts; other extensions are rejected).
  `@LOAD_MACRO("file.mhay"[, "other.mhay"])` reads a file containing only
  comments, `@MACRO` definitions and nested
  `@LOAD_MACRO` lines. Paths may be
  absolute, `~/...`, or relative to the project file's directory (falling back
  to the working directory for scripts not loaded from a project). Missing
  files, stray content and duplicate macro names are errors.

The engine stays schema-agnostic: a user who wants a Quote Watch load macro
keeps that policy in their own macro file and lets the macro emit ordinary
`load ... query=...` Hayashi.

```hay
// macros/prices.mhay
@MACRO[candles](db, ticker, start=2024-01-01) {
  load $db as prices, query="SELECT date(c.ts, 'unixepoch') AS date, c.close AS close
    FROM candles c JOIN tickers t ON t.id = c.ticker_id
    WHERE t.symbol = '$ticker' AND c.interval = '1d'
      AND date(c.ts, 'unixepoch') >= '$start' ORDER BY c.ts"
}

// node script
@LOAD_MACRO("macros/prices.mhay")
@[candles]("/home/me/.config/quotewatch/quotewatch.db", AAPL)
@OUT[prices, 1, DataFrame] = prices
```

---

## Running and debugging

| Action | Shortcut | Behavior |
| --- | --- | --- |
| Run | `F5` | Clears outputs and executes the whole graph normally |
| Run Changed | `F6` | Executes only dirty nodes and descendants |
| Debug / Continue | `Ctrl+F5` | Starts debugging, or continues when paused |
| Step Over | `F10` | Executes one node when paused on the canvas; steps a line in a paused script |
| Step Into | `Ctrl+F11` | Steps into a paused script line |
| Step Out | `Shift+F11` | Steps out of a paused script frame |
| Stop | `Shift+F5` | Stops the active run or debug session |
| Toggle Breakpoint | `F9` | Node breakpoint on the canvas; line breakpoint in a script editor |
| Reset Graph | `Ctrl+Shift+F5` | Clears values, errors and highlights; keeps structure |

A node breakpoint pauses **before** the node runs. `@PAUSE` pauses **after**
the node and only in a debug run. A paused node debug session is resumed with
`Ctrl+F5` (Debug/Continue); `F5` always stops any active session and runs the
graph normally.

### Unified Run/Debug and script-node DAP

Run and Debug are driven by one shell-level state machine and the unified
**Run** and **Debug** menus. A script-node editor tab belongs to its graph
context: **Run** (`F5`) executes the whole graph, exactly as if the canvas
were focused, and **Debug** (`Ctrl+F5`) is the same graph debug session
including node and line breakpoints. The old separate "Node Script" debug
mode no longer exists.

A script line breakpoint (click the gutter or press `F9` in the script
editor) pauses a **Debug** run through `hay dap`. The plugin binds
`@IN` / `@INLIST` values from the graph, writes a temporary Hayashi program
with a source-line map, opens/focuses the script editor and displays the
shared **Debug** sidebar panel (Locals/Globals, lazy expansion, Evaluate,
DataFrame/Graph snapshots). When the session ends, `@OUT` values are applied
to the node and the graph continues. Line breakpoints force the local runner
for that debug run, while normal runs and debug runs without script line
breakpoints keep using the background daemon when a project is saved.

### Incremental runs

A node is dirty when:

- its script, ports or wiring change;
- an upstream node or wire changes;
- a feedback setting changes;
- the project is reset.

Clean nodes keep their outputs. A failed node stays dirty and is retried on
the next incremental run. Feedback graphs are conservative: an incremental run
executes the whole graph and says so in the log.

Incremental execution cannot see dependencies on session globals, random draws
or external files. Use `@IN` for data dependencies.

### Console and traces

Every open project owns its own tab in the bottom **Console**, titled
`<project> (Console)`, in the same workspace window as its project canvas.
Every line printed by that project's scripts reaches its Console tab under
the node title: `print`, `summarize`, `display`, warnings and errors. Logs
from different projects never mix. Internal `ECONO_*` lines are filtered.
The first log line of a run opens the Console in the project's own window
automatically until the user explicitly closes it. Closing the Console tab (or
toggling the Console off) keeps future log output from reopening it; it only
returns on an explicit `View → Toggle Console`, with its log preserved. A
Console is available in windows that contain a project tab or a pure `.hay`
editor tab (with the Graph menu hidden on `.hay` documents); closing a project
closes its Console tab while a `.hay` tab keeps its own debug Console.
Restoring a workspace restores each project's Console text.

`@TRACE` has two forms:

- port selectors (`all`, `in`, `out`, a label or a cardinal) produce a concise
  port summary;
- any other expression is printed where the directive sits.

---

## Declarative DataFrames: `@DATAFRAME`

Like `@GRAPH`, `@DATAFRAME` attaches a live studio view to a DataFrame output
without becoming Hayashi code. It is parsed by Econograph and stripped from
the script before execution. When the owning node produces a DataFrame, the
view opens in the background as a center tab; re-running the node reuses the
existing tab instead of opening duplicates.

```hay
@OUT[df, 1, DataFrame] = df

@DATAFRAME(df)
```

The selector is the output label or its one-based port index, just like
`@GRAPH`. Multiple views can be attached to the same output (for example a
table and a chart) and each opens its own tab:

```hay
@DATAFRAME(df, title = "Returns")
@DATAFRAME(df, view = "chart", title = "Returns chart", limit = 500)
```

Options can also be written in an optional block:

```hay
@DATAFRAME(df) {
  title = "Returns table"
  view = "table"
  limit = 1000
}
```

| Option | Values | Meaning |
| --- | --- | --- |
| `title` (`label`) | string or `$const` | Custom view/tab title; defaults to the node/output label |
| `view` (`mode`) | `"table"` (default) / `"chart"` | Read-only table or numeric-series chart |
| `limit` (`rows`) | positive integer (default `5000`) | Maximum rows projected into the table/chart |

`@DATAFRAME` shares the `$const` substitution rules of `@GRAPH`; definitions
may appear before or after the directive. Concepts that later options need
(such as column projection, sorting or formatting) belong in this spec and
directive block, so new view capabilities can be added without another
directive.

The table keeps content-width columns capped at 320 px, never stretches the
last column, and reports when a row limit truncates the projection. Chart
views draw the numeric series with the default Auto style. Both keep the live
header with the title only; status, style and export controls are not exposed
in the panel (exports are declared with `@EXPORT` or run through the daemon).
Refresh follows the global **Graph → Refresh** submenu like `@GRAPH` panels.

## Declarative text: `@TEXT`

`@TEXT` exposes a `Text` output as a read-only, selectable monospace panel.
It is intended for estimator summaries and other textual results such as
`str(model)`. Like `@GRAPH` and `@DATAFRAME`, it is studio metadata parsed by
Econograph and stripped from the Hayashi program.

```hay
let m = ols(lwage ~ educ, df)
@OUT[summary, 1, Text] = str(m)
@TEXT(summary, title = "OLS summary")
```

The selector is the output label or its one-based port index; the output must
be declared `Text` (or left untyped/`Any` until runtime). Multiple text views
may be attached to the same output:

```hay
@TEXT(summary, title = "OLS summary")
@TEXT(summary) {
  title = "Wrapped summary"
  wrap = true
}
```

| Option | Values | Meaning |
| --- | --- | --- |
| `title` (`label`) | string or `$const` | Custom view/tab title; defaults to the node/output label |
| `wrap` | `true` / `false` (default `false`) | Word-wrap long lines; off keeps fixed-width summary tables aligned |

Text views open in the background when the owning node produces a `Text`
output, reuse their existing tab on later runs, and restore through the
workspace state (`econograph.text`). They update with each published
`ModelRuntime` version (for example after **Graph → Refresh** reruns), follow
the active White/Dark theme, and let the user select/copy the summary with the
normal text-editing shortcuts.

## Declarative file exports: `@EXPORT`

`@EXPORT(target, "path/name.ext")` exports an output when its node finishes a
successful run. It is studio metadata like `@GRAPH`, `@DATAFRAME` and `@TEXT`:
Econograph parses it, strips it before Hayashi executes, and lets the extension
and output type decide the writer. Multiple `@EXPORT` lines can target the
same output (for example CSV plus PNG).

```hay
@OUT[fit, 1, DataFrame] = fit
@OUT[summary, 2, Text] = str(model)
@GRAPH(fit, export_size = [1600, 900]) { ... }

@EXPORT(fit, "exports/fit.csv")
@EXPORT(fit, "exports/fit.json")
@EXPORT(summary, "exports/summary.txt")
@EXPORT(fit, "exports/fit.png")       // uses the @GRAPH block above
```

| Extension | Target | Result |
| --- | --- | --- |
| `.csv`, `.tsv` | `DataFrame` | Table with header row |
| `.json` | Any output | Pretty-printed canonical port envelope |
| `.txt`, `.md` | Any output | Full `Text` content, otherwise the port summary/text |
| `.png`, `.svg`, `.pdf` | `DataFrame` with `@GRAPH` on that port | Rendered graph (uses `@GRAPH export_size`, else 960×640) |

Relative paths resolve against the project file directory (or the working
directory for an untitled project); `~` and `~/...` expand to the home
directory and missing parent directories are created.
Exports run in the interactive canvas and in both `qnesto-daemon run` and
`serve`; selective materialization keeps export targets materialized. Export
errors are reported in the Console log and node tooltip without failing the
node's computation. `.csv`/`.tsv` require a DataFrame and graph-image exports
require an `@GRAPH` on the target; incompatible combinations are reported as
`@EXPORT` metadata errors.

### Live panels

DataFrame, `@TEXT` and `@GRAPH` views are live. `@GRAPH` headers keep only the
title: there is no status line, backend selector, refresh control, **Style**
button or **Export** button. DataFrame headers also keep only the title, with
no status/style/export/refresh controls. Styling is programmatic in `@GRAPH`
blocks and global JSON themes; file exports are declared with `@EXPORT` or run
through `qnesto-daemon`. All live views follow the same global refresh policy.

The project option **Graph → Run on Open** is a checkable action saved in
the project JSON as `"runOnOpen": true`. When such a project is opened
(File → Open Project, workspace restoration or the positional CLI argument),
its nodes run once automatically after the window is shown; the usual
`@GRAPH` tabs open in the background. The flag is unchecked by default and is
written by **Save Project** with the rest of the project.

For all live panels (`@GRAPH`, `@DATAFRAME`, `@TEXT`) the refresh policy is
global and lives in **Graph → Refresh**, as a submenu with check marks:

| Item | Behaviour |
| --- | --- |
| `Off` (default) | No periodic rerun; explicit runs still publish and update open views |
| `Every 1 / 2 / 5 / 10 / 30 / 60 seconds` | Each live panel requests a run of its project at that cadence |

The policy is stored in `QSettings` under `live/refreshPolicyMs` and survives
restarts. Selecting an interval applies it immediately to all open live views;
panels do not display an Off/Live status line in their headers.

Each run publishes a monotonic version through `ModelRuntime`. A view reads its
output only when the version changes:

- explicit runs publish immediately and update the visible graph;
- periodic refresh requests a run at the chosen cadence;
- requests made while a run is active are coalesced into one follow-up run;
- a failed run keeps the last good version visible and marks the status with
  the error;
- `@STOP` publishes the outputs it reached.

Backend images are cached per spec/data/size and invalidated by a new
publication or a resize.

Graph and DataFrame panels no longer expose Export or Style controls. Files
are produced programmatically:

- `@EXPORT(fit, "exports/fit.csv")` / `.tsv` / `.json` writes DataFrame outputs
  after a successful run;
- `@EXPORT(fit, "exports/chart.png")` / `.svg` / `.pdf` renders the attached
  `@GRAPH` at its `export_size` (or 960×640 when unset);
- `qnesto-daemon run <project> --render graph.pdf --backend libggnative.so`
  exports a saved graph panel headlessly;
- `qnesto-daemon run <project> --out DIR` writes every DataFrame as CSV plus
  `results.json`.

PDF and SVG are truly vector when the active backend implements
`VectorPlotBackendInterface` (`ggnative` does); other backends fall back to a
raster image in the PDF. SVG is desktop-only (the wasm build has no QtSvg).

---

## Declarative graphs: `@GRAPH`

A graph is declared in the script and attached to a named output. `@GRAPH` is
**studio metadata**, not Hayashi code: econograph parses the block, attaches a
`GraphSpec` to the output and strips the block before executing the script.

```hay
let fit = keep(df, educ, lwage, yhat)
@OUT[fit, 1, DataFrame] = fit

@GRAPH(fit) {
  aes(x = educ, y = lwage, color = factor(region))
  geom_point(alpha = 0.3, size = 2)
  geom_smooth(method = ols, se = false, color = "#e45756")
  labs(title = "Wage and education",
       x = "Years of education",
       y = "Log wage")
  theme_minimal(base_size = 11)
}
```

The argument points at the output label (`fit`) or its one-based index
(`@GRAPH(1)`). Optional selector arguments are `backend = "id"`,
`interactive = true` and `export_size = [width, height]` (pixels). When
`export_size` is present, direct panel exports and daemon renders use those
dimensions; without it, direct export keeps the visible panel size and daemon
render keeps its default 960×640 size (explicit `--width`/`--height` or the
equivalent `render` request fields still override the graph value). The output
must be a `DataFrame`. `aes(x)` alone is enough for `geom_histogram`,
`geom_density` and `geom_ecdf`; `geom_rect` needs only
`xmin`/`xmax`/`ymin`/`ymax`; every other layer needs both `x` and `y`.
Multiple outputs can have their own graphs:

```hay
@GRAPH(fit) { ... }
@GRAPH(resid) { ... }
```

A block is a sequence of calls, one per line. Calls may span lines while their
parentheses are open. Leading/trailing `+` composition markers and trailing
commas are tolerated.

### Aesthetics

Global `aes(...)` applies to all layers:

```hay
aes(x = educ,
    y = lwage,
    color = factor(region),
    fill = region,
    group = region,
    label = name,
    size = experience,
    alpha = experience,
    shape = region,
    linetype = region,
    linewidth = weight,
    angle = theta,
    radius = length,
    ymin = lower,
    ymax = upper,
    xend = x2,
    yend = y2,
    weight = w)
```

- Bare names map to DataFrame columns.
- `factor(column)` marks a categorical mapping; the renderer keeps the values
  as categories.
- `color` and `fill` are used for grouping and color. For points, `fill` falls
  back to `color`.
- `label` feeds `geom_text` and `geom_label`.
- `size` feeds point/jitter markers (area-proportional) and draws a size
  legend; it is a global mapping, not a per-layer override. Use
  `scale_size_continuous(range = [min, max])` for explicit marker diameters and
  `limits` to clamp the mapped range.
- `alpha` maps marker opacity for point/jitter layers and draws a three-step
  transparency legend; it is also a global mapping. Use
  `scale_alpha_continuous(range = [min, max])` for explicit opacity bounds and
  `limits` to clamp the mapped values.
- `shape` maps a discrete column to marker shapes for point/jitter layers and
  draws a shape legend; `scale_shape_discrete(labels = [...])` renames the
  entries.
- `linetype` maps a discrete column to pen styles for line-like layers
  (lines, ECDF, density, smooth, segments, curves, error bars) and draws a line
  legend; `scale_linetype_discrete(limits, labels)` orders and renames it.
- `linewidth` maps a numeric column to stroke widths for those layers and draws
  a three-step thickness legend; `scale_linewidth_continuous(range = [min, max],
  limits)` controls the mapping. Grouped lines use the first value in each
  group.
- `angle` / `radius` feed `geom_spoke` (radians and data units).
- `ymin` / `ymax` feed `geom_errorbar` and `geom_ribbon`.
- `xend` / `yend` feed `geom_segment`.
- `weight` feeds weighted histogram counts.

Per-layer fixed aesthetics override the global mapping:

```hay
geom_point(alpha = 0.4, size = 2, color = "#4e79a7")
```

A layer can map its own `color`, `fill`, `group` and `label` on top of the
global `x`/`y` (the global `size` mapping still applies):

```hay
@GRAPH(fit) {
  aes(x = year, y = value)
  geom_point(aes(color = region), size = 2)
  geom_line(aes(group = region))
}
```

Each layer gets its own grouping, geometry and legend labels. Per-layer
`aes()` may override `x`, `y`, `ymin`, `ymax`, `xmin`, `xmax`, `xend`,
`yend`, `size`, `alpha`, `shape`, `linetype`, `linewidth` and `weight`, on top
of the global mapping. Use `inherit.aes = false` to ignore the global `aes()`
for a layer entirely. The axes still use the union of every layer's mapped
values. `angle` and `radius` remain global-only. Statistical layers (bins,
density, summaries) still derive their groupings from the global mapping.

### Layers

| Function | What it draws | Required data |
| --- | --- | --- |
| `geom_point` | Points (`shape`, `aes(size)`) | `x`, `y` |
| `geom_jitter` | Jittered points (`width`, `height`, `shape`) | `x`, `y` |
| `geom_line` | Polyline sorted by x | `x`, `y` |
| `geom_path` | Polyline in data order | `x`, `y` |
| `geom_step` | Step polyline (`direction = hv/vh/mid`) | `x`, `y` |
| `geom_bar` / `geom_col` | Bars from zero/baseline; `stat = "count"` counts rows | `x`, optional `y` |
| `geom_area` | Filled area to zero/baseline; stack/fill by group | `x`, `y` |
| `geom_ribbon` | Band between bounds | `x`, `ymin`, `ymax` |
| `geom_boxplot` | Box/whiskers/outliers by x group (`notch`, `varwidth`, `coef`) | `x`, `y` |
| `geom_violin` | Kernel-density violin by x group (`adjust`) | `x`, `y` |
| `geom_errorbar` | Vertical error bars | `x`, `ymin`, `ymax` |
| `geom_errorbarh` | Horizontal error bars | `xmin`, `xmax`, `y` |
| `geom_crossbar` | Box from `ymin` to `ymax` with a middle line | `x`, `y`, `ymin`, `ymax` |
| `geom_dotplot` | Stacked dots per bin (`bins`, `binwidth`, `size`, `stackdir`) | `x` |
| `geom_contour` | Contour lines from a z surface (`bins`, `levels`, `breaks`) | `x`, `y`, `z` |
| `stat_summary_2d` | Mean/summary of z per rectangular bin (`bins`, `fun`) | `x`, `y`, `z` |
| `stat_summary_hex` | Mean/summary of z per hexagonal bin (`bins`, `fun`) | `x`, `y`, `z` |
| `stat_unique` | Drops duplicate x/y rows before drawing | `x`, `y` |
| `stat_function` / `geom_function` | Evaluates a named function over the x range (`fun`, `a`, `b`, `c`, `n`) | `x` |
| `geom_quantile` | Quantile-regression lines (`quantiles`) | `x`, `y` |
| `geom_linerange` | Vertical line from `ymin` to `ymax` | `x`, `ymin`, `ymax` |
| `geom_pointrange` | Line range plus a point at `y` | `x`, `y`, `ymin`, `ymax` |
| `geom_rug` | Marginal ticks for x/y (`sides`, `length`) | `x`, `y` |
| `geom_smooth` | OLS fit, optional CI band | `x`, `y` |
| `geom_summary` | Point plus error bar per x group (`fun`, `error`) | `x`, `y` |
| `geom_hline` | Horizontal reference line | `yintercept` |
| `geom_vline` | Vertical reference line | `xintercept` |
| `geom_abline` | Line with a slope and intercept | `x`, `y` (for the range) |
| `geom_text` | Text labels (`stat`, `position`, automatic labels) | `x`, `y`, `label` optional |
| `geom_label` | Text labels in a rounded box | `x`, `y`, `label` optional |
| `geom_text_repel` | Deterministic repelled labels with optional segments (`force`, `max.iter`, `box.padding`) | `x`, `y`, `label` |
| `geom_histogram` | Binned or weighted counts (`bins`, `binwidth`, `boundary`, `center`) | `x`, optional `weight` |
| `geom_freqpoly` | Frequency polygon of the same bins | `x`, optional `weight` |
| `geom_density` | Kernel density estimate (`adjust`, stack/fill) | `x` (y optional) |
| `geom_ecdf` | Empirical cumulative distribution | `x` (y optional) |
| `geom_density_2d` | 2D kernel-density contours (`bins`, `levels`, `adjust`) | `x`, `y` |
| `geom_density_2d_filled` | Filled 2D density bands (`bins`, `levels`) | `x`, `y` |
| `geom_spoke` | Segment from `(x, y)` using `angle` and `radius` | `x`, `y`, `angle`, `radius` |
| `geom_tile` | Heatmap cell | `x`, `y`, `fill` |
| `geom_rect` | Rectangle from `xmin`/`xmax`/`ymin`/`ymax` | ranges only |
| `geom_bin2d` | 2D bin counts with a count legend (`bins`, `binwidth`) | `x`, `y` |
| `geom_hex` | Hexagonal bin counts with a count legend (`bins`) | `x`, `y` |
| `geom_segment` | Line from (x,y) to (xend,yend), optional arrowhead | `x`, `y`, `xend`, `yend` |
| `geom_curve` | Curved connector with `curvature`, optional arrowhead | `x`, `y`, `xend`, `yend` |

Statistical layers are also available as first-class `stat_*` calls. Each maps
to its natural geom (`stat_count` → bar, `stat_bin` → histogram,
`stat_summary` → summary, `stat_smooth` → smooth, `stat_density` → density,
`stat_ecdf` → ecdf, `stat_boxplot` → boxplot, `stat_ydensity` → violin,
`stat_summary_bin` → binned summary, `stat_ellipse` → ellipse,
`stat_quantile` → quantile, `stat_contour` → contour,
`stat_summary_2d`/`stat_summary_hex` → binned z summaries,
`stat_function` → function curve (sin/cos/tan/exp/log/log10/sqrt/square/cube/abs/inverse/identity),
`stat_bin2d` → bin2d, `stat_binhex` → hex) and accepts the same parameters.
`geom =` selects an equivalent rendering, including `"point"` for
`stat_summary` and `"text"`/`"label"` for `stat_count`. Statistical aesthetics written as `after_stat(count)`, `after_stat(density)`
or `after_stat(prop)` resolve to the values computed by the layer; `stage(...)`,
`stat(...)` and `..count..` are accepted aliases. The computed terms now drive
histogram heights (`count`, `density`, `prop`), bar heights (`count`, `prop`,
`density`), ECDF heights (`count`) and the existing count labels.

Extension stats can expose per-row columns through
`StatExtension::columns()/column()`. `after_stat(name)` then consumes those
values, for example
`stat_trend(geom = "line", aes(y = after_stat(trend)))`; a DataFrame column
with the same name works as a fallback.

Common layer parameters: `color`, `fill`, `alpha`, `size`, `linewidth`,
`linetype`, `width`, `se`, `method`, `label`, `notch`, `varwidth`, `fun`,
`error`, `fun.min`, `fun.max`, `position`, `stat`, `shape`, `span`, `coef`,
`adjust`, `direction`, `nudge_x`, `nudge_y`, `angle`, `hjust`, `vjust`,
`max_points`, `bins`, `binwidth`, `boundary`, `center`, `closed`.

`geom_point` accepts `shape = "circle"`, `"square"`, `"triangle"`,
`"diamond"`, `"plus"`, `"cross"`, `"star"` or their `open_*` variants
(also R `pch` codes 0–5, 15–18 and 3/4/8). The default is a filled circle.

`geom_jitter` offsets each point deterministically by up to `width`/`height`
(default 40% of the axis resolution) and accepts the same `shape`, `size`,
`color` and `alpha` parameters as `geom_point`.

Grouped bars, boxes and points accept `position = "dodge2"` or
`"jitterdodge"`. `dodge2` reserves centred slots per x value and shrinks each
slot by `padding` (0–0.9, default 0.1); `jitterdodge` combines that dodge
offset with deterministic jitter (`width`, `height`, `dodge_width`). The
`position_*` call forms are accepted too:
`position_dodge(width = 0.9)`, `position_dodge2(padding = 0.1)`,
`position_jitter(width = 0.1, height = 0.2)`,
`position_jitterdodge(jitter.width = ..., dodge.width = ...)`,
`position_stack(vjust = 0.5)` and `position_fill(vjust = 0.5)`. The `vjust`
shifts `geom_text`/`geom_label` inside each stacked segment (0 = bottom,
1 = top).

`geom_point` / `geom_jitter` accept `max_points = N` to cap large scatters:
when the data has more rows, every k-th point is drawn (axes, ranges and
legends still use the full data). This keeps dense plots responsive without
changing the underlying result.

`geom_boxplot` uses `coef` (default 1.5) for the whisker fence
(`Q1 − coef·IQR` to `Q3 + coef·IQR`) and also accepts `outlier.size` /
`outlier.color`. `geom_violin` accepts `adjust` to scale its bandwidth.
`geom_step` accepts `direction = "hv"` (default), `"vh"` or `"mid"`.

`geom_smooth` supports `method = "ols"` (the default) and `"loess"`. `se = true`
draws the confidence band; `span` (default 0.75) controls the loess
neighbourhood, and loess curves follow transformed (log/date) axes.

`geom_rect` fills a rectangle from `xmin/xmax/ymin/ymax` and can be used alone
for shaded annotation bands (no `x`/`y` required).

`geom_segment` and `geom_curve` connect `(x, y)` to `(xend, yend)`;
`arrow = true` adds a filled arrowhead (`arrow.size`), and `curvature` bends the
curve between −1 and 1. A `label` (mapped or fixed) is placed at `label_pos`
(0–1, alias `label.pos`) along the connector and rotates with it;
`label_x` places an `geom_abline` label at a specific x value.

`geom_abline(slope = ..., intercept = ...)` draws a straight reference line
(for example `slope = 1, intercept = 0` for y = x); it follows log axes by
sampling across the x range.

`geom_linerange` and `geom_pointrange` draw `ymin`–`ymax` spans; the latter
adds a point at `y` (size, color, linewidth and linetype follow the usual
parameters) and both honour `coord_flip()`.

`geom_rug` draws small ticks along the panel edges (`sides = "bl"` by default;
use `"tr"` for the top/right, or any combination). `length` is the fraction of
the panel occupied by each tick.

`geom_area` and `geom_ribbon` fill their polygon with `fill`/`alpha`; setting
`color` also draws the outline with `linewidth` and `linetype`.

`geom_ecdf` sorts x per colour/group and draws the cumulative share as a step
function from 0 to 1; `linewidth`, `linetype`, `color` and grouping apply.

`geom_density_2d` evaluates a Gaussian kernel density on a rectangular grid
(`bins`, default 60) and draws marching-squares contours (`levels`, default 5)
for each colour/group; `adjust` scales the bandwidth.
`geom_density_2d_filled` uses the same density grid and fills the bands with a
viridis ramp instead of drawing lines. `geom_spoke` draws a segment from each
point at `angle` (radians) and `radius` (data units), with optional
`arrow`/`arrow.size`.

`geom_density` accepts `adjust` and, when a color/group is mapped,
`position = "stack"` or `"fill"`; the default overlays the curves.

`geom_bin2d` bins a dense x/y scatter into a rectangular grid and colours each
cell by its count, with a count legend. `bins` sets the grid resolution per
axis (default 30) and `binwidth = [x, y]` sets explicit cell sizes.
`geom_hex` uses the same count legend and colour ramp but lays the bins out on a
flat-top hexagonal grid sized by `bins`.

`geom_histogram` and `geom_freqpoly` share the same binning. `bins` sets the
target number of bins, `binwidth` the width, and `boundary` / `center` anchor
the edges or the centers at an exact x value. `closed = "left"` (default) or
`"right"` selects which edge owns values that fall exactly on a boundary.
`geom_freqpoly` draws the counts as a line through the bin centers and supports
`position = "stack"`.

`geom_bar(stat = "count")` (or a bar with no `y`) counts the rows per x group,
so `aes(x = sex) + geom_bar()` works on raw data. Stack/fill/dodge apply to the
counts, and `geom_text(stat = "count")` labels them at the bar tops.

`geom_text` / `geom_label` label the `y` value when no `label` is mapped.
`stat = "percent"` labels each y as a share of its x total (with `%`), and
`stat = "count"` labels the number of rows per x/group. Labels follow
`position = "stack"` / `"fill"` (at each segment's midpoint) and
`position = "dodge"` (shifted by group).

Label placement accepts `nudge_x` / `nudge_y` (pixel offsets from the anchor),
`angle` (degrees), and `hjust` / `vjust` (`left|center|right` and
`top|middle|bottom`). `geom_label` also accepts `fill` for the box background,
`label.padding`, `label.radius` and `linewidth` for the border.

`geom_summary` aggregates the y values of each x group and draws a point with
an error bar:

```hay
geom_summary(fun = mean, error = se)
geom_summary(fun = mean, fun.min = q1, fun.max = q3)
```

- `fun` (or `method`): `mean` (default), `median`, `q1`, `q3`, `sum`, `min`,
  `max`, `sd`, `se`;
- `error`: `se` (default), `sd`, `range` (min–max) or `none`;
- `fun.min` / `fun.max` override `error` with explicit bounds, which can be
  any of the functions above (for example mean with the interquartile range);
- `size` / `linewidth` control the point and bar; `width` the cap width;
- `position = "dodge"` separates color groups side by side.

### Scales

```hay
scale_x_continuous(title = "Education",
                   limits = [0, 20],
                   breaks = [0, 5, 10, 15, 20],
                   labels = ["0", "5", "10", "15", "20"])

scale_y_continuous(limits = [0, 50])

scale_x_log10()
scale_y_log10()
```

- Linear scales are the default.
- `log10`, `log2`, `ln`, `sqrt`, `exp` and `reciprocal` are supported for x
  and/or y; rows outside the transform domain (non-positive for logs/sqrt,
  zero for reciprocal) are skipped. `scale_x_log2()`, `scale_y_ln()`,
  `scale_x_reciprocal()` and `scale_x_exp()` are shorthands, and
  `scale_x_continuous(trans = "...")` accepts the same names.
- Date axes use ISO-like date strings in the DataFrame; `scale_x_date` /
  `scale_y_date` are optional because ISO-looking string columns are detected
  automatically. Numeric decimal years such as `1996.85` are accepted when a
  date scale is requested (or with `date = true` on a binned scale). Ticks
  adapt to days, months or years, and sub-day spans label hours/minutes.
- `scale_x_date()` / `scale_y_date()` accept `date_breaks = "2 months"` or
  `"1 year"` and `date_labels = "%b %Y"` (strftime-style patterns are
  translated to Qt formats).
- `scale_x_datetime()` / `scale_y_datetime()` show a timezone-aware timestamp;
  pass `timezone = "America/Sao_Paulo"` (any IANA name) or a numeric
  `dateOffset` in hours. `scale_x_time()` / `scale_y_time()` format numeric
  seconds-of-day as `HH:MM` (or `MM:SS` for short spans).
- `limits` are expressed in the original units, even for log scales.
- `oob = "keep" | "censor" | "squish"` controls rows outside `limits`:
  `keep` leaves them for clipping, `censor` drops them and `squish` clamps them
  to the limits. `expand = 0.05`, `expand = c(mult, add)` or
  `expand = false` controls the axis expansion.
- `scale_color_identity()` / `scale_fill_identity()` use the mapped values
  directly as colours (for example a column of `"#e15759"`); no colour legend
  is drawn. `na.rm` is accepted; missing or non-finite values are dropped.
- Custom `breaks` and `labels` are supported.
- Continuous color:

```hay
scale_color_gradient(low = "#132b43", high = "#56b1f7")
scale_color_gradient(low = "#440154", mid = "#21918c", high = "#fde725")
scale_color_viridis()
```

Categorical palettes:

```hay
scale_color_brewer(palette = "Dark2")
scale_color_manual(values = ["#1f78b4", "#e31a1c"])
scale_fill_manual(values = ["#4e79a7", "#f28e2b"])
```

Discrete x and y:

```hay
scale_x_discrete(limits = ["Low", "Medium", "High"],
                 labels = ["Low", "Middle", "High"])
scale_y_discrete(limits = ["A", "B"])
```

`limits` orders and filters categories (and turns numeric axes into
categories); `labels` renames the ticks.

Discrete color/fill:

```hay
scale_color_discrete(limits = ["Control", "Treated"],
                     labels = ["Control", "Treatment"])
scale_color_manual(values = ["#1f78b4", "#e31a1c"],
                   limits = ["B", "A"],
                   labels = ["Bee", "Ay"],
                   title = "Cohort")
scale_fill_discrete(labels = ["Low", "High"])
scale_x_reverse()
scale_y_reverse()
scale_color_gradient2(low = "#2166ac", mid = "#f7f7f7",
                      high = "#b2182b", midpoint = 0)
scale_color_gradientn(colors = ["#1b1f6b", "#2a9d8f", "#e9c46a"],
                      values = [0, 0.5, 1])
scale_size_continuous(range = [2, 12])
scale_size_area(max_size = 10)
scale_shape_manual(values = [16, 17])
scale_linetype_manual(values = ["solid", "dashed"])
scale_shape_discrete(labels = ["Control", "Treated"])
scale_linetype_discrete(labels = ["Control", "Treated"])
scale_linewidth_continuous(range = [1, 4])
scale_alpha_continuous(range = [0.15, 0.9])
scale_size_manual(values = [3, 6, 10])
scale_alpha_manual(values = [0.35, 0.65, 1])
scale_linewidth_binned(bins = 3, range = [1, 4])
scale_size_binned(bins = 4, range = [2, 12])
```

### Facets

```hay
facet_wrap(by = region, ncol = 3)
facet_wrap(region)                 // positional form
facet_wrap(~ region, ncol = 3)     // formula form
facet_wrap(~ region + year, ncol = 2) // multiple variables
facet_wrap(by = region, scales = "free_y")
facet_grid(rows = region, cols = year)
facet_grid(region + year ~ .)      // multiple row variables
facet_grid(region ~ year)          // formula form
facet_grid(. ~ year)               // columns only
facet_wrap(~ region, labeller = "label_both")
facet_wrap(~ region, switch = "x")  // strips below
facet_wrap(~ region, strip.position = "bottom")
facet_grid(region ~ year, drop = false)
facet_grid(region ~ year, as.table = false)
facet_null()                       // remove faceting
```

- `facet_wrap` lays panels out left-to-right, top-to-bottom.
- `facet_grid` lays panels in a row/column matrix.
- Panels share x/y ranges by default; `scales = "free_x"`, `"free_y"` or
  `"free"` gives each panel its own range (and its own ticks/labels).
- `switch = "x"` moves strips below the panels and `switch = "y"` to the
  left; `strip.position = "top"/"bottom"/"left"/"right"` places the strip on
  that side (right strips are drawn vertically beside each panel); `drop = false` keeps empty row/column combinations. In `facet_grid`,
  `space = "free"` / `"free_x"` / `"free_y"` sizes panels in proportion to the
  x/y ranges of their row or column; `as.table = false` orders grid rows
  bottom-up.
- Colour/fill legends are shared once for the whole facet layout instead of
  being repeated inside every panel. Other legend aesthetics are suppressed in
  facet plots for now.
- Facet strips show the facet value (`label_value`, the default) or the
  variable and value (`label_both`). `label_parsed` renders a plotmath subset
  (Greek letters, superscripts, subscripts and common operators) and
  `label_wrap` breaks long labels at spaces, with `labeller.width` setting the
  maximum line length (default 14). `labels = [...]` overrides the facet value
  text before the labeller runs. Multiple `+`-joined variables are combined
  into one strip, joined with ` / `.
- `facet_wrap`/`facet_grid` require the named columns to exist.

### Threshold-colored lines

`geom_line`, `geom_path` and `geom_step` can color the portions of the line
below and above a horizontal threshold (crossing segments are split at the
interpolated crossing point):

```hay
geom_line(linewidth = 1.6,
          threshold = 6,
          color.below = "#0072B2", color.above = "#e15759")
```

`color.above` is a shortcut for `color =` (the regular line color): it applies
to the whole line when no threshold is used, and to the above-threshold side
when splitting. `color.below` sets the under-threshold color. Aliases:
`color_below`/`below_color` for below and `color_above`/`above_color` for the
base `color`. `threshold` is in data units (before any scale transform) and
also accepts `yintercept` as an alias. A side without an explicit color keeps
the layer's normal color/mapping.

For a plot-wide rule, set the theme keys once; every line layer inherits the
threshold and side colors unless it overrides them locally:

```hay
theme(line.threshold = 6,
      line.below = element_line(color = "#0072B2"),
      line.above = element_line(color = "#e15759"))
```

`line.below` and `line.above` accept either a plain color string or
`element_line(color = ...)`. This applies to line, path and step layers in the
renderer (including vector exports).

`@GRAPH` metadata can reference `const` values declared in the same script
(numeric, boolean, string, and simple constant arithmetic; definitions may
appear before or after the `@GRAPH` block). External values use an explicit
`$name` prefix so they never collide with DataFrame column names or grammar
identifiers (`aes(x = ts)` remains a column named `ts`, while `threshold = $ts`
reads the script constant). They are resolved into literals when the graph
block is parsed:

```hay
const ts = 8.3
const below = "#e15759"

@GRAPH(fit) {
  geom_line(threshold = $ts, color.below = $below, color.above = "#59a14f")
}
```

### Labels, themes, coordinates

```hay
labs(title = "Wage equation",
     subtitle = "Wooldridge wage1",
     x = "Years of education",
     y = "Log wage",
     caption = "Source: wage1")

theme_minimal(base_size = 11)
theme_classic()
theme_dark()
theme_gray()
theme_light()
theme_void()
theme_minimal(axis.text.size = 10,
              axis.text.angle = -45,
              plot.title.size = 18,
              legend.title.size = 12,
              panel.grid = "none",
              panel.border = true,
              axis.line = false,
              legend.order = ["shape", "color", "size", "alpha"],
              legend.spacing = 14)

labs(color = "Region")                 // legend title
theme_minimal(legend.position = "none") // hide the legend
```

The legend sits on the right by default; `legend.position = "top"`,
`"bottom"` and `"left"` move it around the plot (top/bottom wrap entries,
left/right stack them) and `"none"` hides it.
`legend.direction = "horizontal"` flows discrete keys in rows, and
`legend.justification = c(x, y)` chooses which corner of an inside legend
sits on the anchor. `legend.position = c(x, y)` places it inside the panel at
normalised
coordinates (`c(0.8, 0.2)` = 80% across, 20% up). `labs(color=...)` /
`labs(fill=...)` set its title. `labs(caption=...)` is drawn at the bottom
right, below the axis title and any bottom legend; `labs(tag = "A")` draws a
bold panel tag at the top left and shifts the title to its right.

`scale_color_gradient2` / `scale_fill_gradient2` build diverging gradients
around `midpoint` (default 0), useful for residuals and signed effects.
`scale_color_gradientn` / `scale_fill_gradientn` interpolate any number of
colour stops; `values` sets their normalised positions (default evenly
spaced).

`scale_color_binned` / `scale_fill_binned` (aliases `scale_*_steps`) quantise a
continuous colour mapping into `bins` steps between `low` and `high`; the
legend colorbar shows the steps. They also drive the count colours of
`geom_bin2d`/`geom_hex`, so binned count maps are possible.

`scale_x_binned` / `scale_y_binned` replace continuous ticks with interval
labels for `bins` (default 10) equal-width bins; `breaks` and `labels` override
the edges and interval text. Data positions are unchanged, and date columns
keep date formatting (with or without `scale_x_date`); pass `date = true` when
the x/y values are numeric decimal years.

On continuous and date scales, `breaks = [...]` chooses the tick positions and
`labels = [...]` overrides their text in order; the same arrays work on
discrete scales for categories. `scale_y_continuous(sec_axis = m,
sec_offset = b, sec_title = "...")` adds a linear secondary y axis on the
right, and `scale_x_continuous(...)` adds one on the top, each showing
`b + m * value`. With `coord_flip()` the secondary axes follow their primary
axes (y goes to the top, x to the right). `scale_x_reverse()` / `scale_y_reverse()` flip
an axis visually without
reordering the data; they accept the usual `limits`, `breaks` and `labels`.

`scale_color_manual` and `scale_color_brewer` accept `values`/`palette` plus
`limits`, `labels` and `title` (or `name`). `scale_shape_manual` and
`scale_linetype_manual` take `values` in the same order as the categories;
`scale_size_manual(values = [...])`, `scale_alpha_manual(...)` and
`scale_linewidth_manual(...)` use discrete values in data order; the
`*_binned` variants quantise a continuous aesthetic into `bins` steps.
Manual numeric scales draw a discrete legend with their `labels` (or the
data keys) when `labels` is supplied.
`scale_size_area(max_size = ...)` maps area to marker size. A scale `title` also becomes the
axis title when `labs(x=...)` / `labs(y=...)` are absent.

Legend entries can be reordered, renamed or extended with
`scale_color_discrete(limits = [...], labels = [...])` (or `scale_fill_...`).
`limits` sets the order and any category missing from the data still appears
as an entry; `labels` overrides the displayed text. The same ordering applies
to per-layer `aes(color/group)` legends.

`theme_minimal` uses dotted grid lines; `theme_classic` removes the grid;
`theme_dark` uses a dark surface; `theme_gray` draws a grey panel with a white
grid (ggplot's default look); `theme_light` uses a white panel, a light grid
and a thin border; `theme_void` removes the grid, axes, ticks and axis titles.
Explicit `theme_gray`/`theme_light` keep a light surface even in a dark UI.
`base_size` controls the base font.
`axis.text.size`, `axis.text.angle`, `plot.title.size` and
`legend.title.size` tune the tick labels, their x rotation, the title and the
legend title (the angle is applied to x tick labels; negative values lean
right). `panel.grid` (`true/false` or `"none"`), `axis.line` and
`panel.border` toggle the grid, the axis lines and a panel border.
`legend.order` reorders the legend blocks (`color`, `size`, `alpha`, `shape`,
`count`; unspecified blocks follow in the default order) and `legend.spacing`
sets the pixel gap between them. Continuous colour and count legends stretch
across the full available width when placed at the top/bottom, and across the
remaining height when placed at the left/right (sharing the space if both
gradients are present).

`theme(...)` applies named element settings on top of any `theme_*` base:
`panel.background`, `plot.background`, `strip.background`, `strip.text`,
`panel.grid.major`, `panel.border`, `axis.line`, `legend.background`,
`legend.key.size`, `axis.text` (size/color/angle/face), `axis.title`,
`plot.title`, `plot.subtitle`, `plot.caption`, `legend.title`,
`axis.ticks` (length/colour/linewidth), `axis.ticks.length`,
`panel.spacing`, `panel.grid.minor`, `panel.grid.major.x/y` (independent
vertical/horizontal major grids), `legend.margin` and `plot.margin` (one
number or `c(top, right, bottom, left)`). Values use `element_rect(fill, color, linewidth)`,
`element_line(color, linewidth)`, `element_text(color, size)` or
`element_blank()`; booleans and colour strings are accepted too. A text
`size = rel(factor)` is resolved against `base_size` after parsing, so
`element_text(size = rel(1.25))` scales with the base font; `linewidth =
rel(factor)` scales stroke widths. Unknown element names are rejected with
the line number instead of being ignored silently. `unit(value,
"pt"|"mm"|"cm"|"in"|"px")` converts physical lengths to points for margins
and tick lengths, `complete = true` is accepted (elements always merge over
the active base theme), and `theme_set(theme_dark(base_size = 13))` applies a
preset. Per-side strips accept `strip.text.x/y/left/right/top/bottom` and
`strip.background.*`. Facet panels
draw a strip background with the facet key, and `legend.key.size` scales the
colour/alpha keys.

`guides(x = guide_axis(angle = 45, n.dodge = 2, check.overlap = true),
y = "none")` rotates the x tick labels, staggers them across rows, drops
overlapping labels and hides the y axis ticks/labels. `guide_coloursteps()` /
`guide_colorsteps()` draw a stepped colourbar for binned colour/fill scales;
`guide_bins()` adds a labelled value range to every bin.

A scale may carry its own guide: `scale_color_discrete(guide = "none")`
hides that legend and `scale_x_continuous(guide = "none")` hides the axis
ticks/labels. An explicit `guides(...)` entry wins over the scale guide.

`guides(...)` controls the legend for each mapped aesthetic:
`guides(color = "none", size = "none")` hides it, while
`guides(color = guide_legend(title = "Series", ncol = 2,
reverse = true, key_glyph = "rect",
override.aes = list(size = 9)))` or `guide_colorbar(title = "...")`
renames and configures it. `ncol`/`nrow` lay entries out in a grid,
`reverse` flips the entry order, `key_glyph` draws `point`, `rect`, `line`, `diamond` or `triangle`
keys, and `override.aes` overrides key size/colour. A layer with
`show.legend = false` no longer prevents other layers from contributing a
legend; when every layer opts out, the legend is hidden. `guides(count = "none")`
also hides the binned-count legend.

Character x columns become ordered categories and render as a discrete axis.
`position = "dodge"` places bars, boxplots and violins side by side by
color/group; `position = "stack"`/`"fill"` stack or normalize bars and areas. `coord_fixed(ratio = 1)` keeps a fixed data aspect ratio (`ratio` is y units per
x unit) and centres the panel; `coord_equal()` is an alias for `ratio = 1`.
`coord_trans(x = "log10", y = "sqrt")` transforms positions *after* stats:
models, densities and binning see the raw data, while points, curves and axis
ticks are mapped through the transform and the tick labels stay in raw units.
Scale shorthands such as `scale_x_log10()` still transform before stats.
`coord_flip()` swaps the axes for every geometry. `coord_cartesian(xlim = [...],
ylim = [...])` zooms without dropping rows, so geoms outside the window are
clipped rather than removed. `coord_polar(theta = "x", start = 0,
direction = 1)` maps x (or y) to the angle and the other axis to the radius;
bars become wedges, so `theta = "y"` with a single categorical x and stacked
shares draws a pie. `coord_radial(theta, start, end, direction,
inner.radius)` is the radial variant: it adds concentric/radial grid lines,
supports a partial sweep through `end` (degrees) and a donut hole through
`inner.radius` (0–0.95). Lines, paths, steps and smooth curves are sampled
along the arc instead of drawn as straight chords. `annotate("text" | "label" | "point" | "rect" | "segment" | "curve", ...)`
draws fixed-coordinate annotations without adding data rows; it accepts the
usual `x`/`y`/`xend`/`yend` or `xmin`/`xmax`/`ymin`/`ymax`, plus `label`,
`size`, `color`, `fill`, `alpha`, `angle`, `hjust`/`vjust`, `arrow` and
`curvature`. On date axes, annotation coordinates (`x`, `xend`, `xmin`,
`xmax`, and the `y` equivalents) also accept ISO date strings.
`xlim(lo, hi)` and `ylim(lo, hi)` (or `xlim([lo, hi])`)
set the axis limits directly; they are shorthands for the corresponding
`scale_*_continuous(limits = ...)` and drop rows outside the window. Bar and
column charts keep their baseline at zero, resting on the x axis. `start` is in degrees and `direction = -1` reverses the
rotation; axes and grid lines are hidden in polar coordinates. On categorical axes, pass category names (for
example `xlim = ["Low", "High"]`). Per-layer `x`/`y` mappings are still rejected.

### Unsupported input

Errors are explicit rather than silent:

- missing output label or port index;
- output that is not a `DataFrame`;
- missing `x`, or `y` on a geom that needs it;
- unsupported geom, scale or function;
- missing `ymin`/`ymax` for `errorbar`/`ribbon`;
- per-layer `angle`/`radius` mappings;
- `facet_grid` without rows/cols;
- renderer limits: per-layer `angle`/`radius` mappings.

If a graph panel is open when the spec is wrong, it shows the error text.

### Graph examples

Scatter with an OLS smooth:

```hay
@GRAPH(fit) {
  aes(x = educ, y = lwage)
  geom_point(alpha = 0.3, size = 2)
  geom_smooth(method = ols, se = false)
  labs(title = "Wage and education")
  theme_minimal()
}
```

Fit with a confidence ribbon:

```hay
@GRAPH(fit) {
  aes(x = year, y = yhat, ymin = lower, ymax = upper)
  geom_ribbon(alpha = 0.25, fill = "#e45756")
  geom_line(color = "#e45756")
  labs(title = "Fitted path", x = "Year", y = "Value")
  theme_minimal()
}
```

Bars with error bars and a reference line (numeric x):

```hay
@GRAPH(fit) {
  aes(x = year, y = mean, ymin = lower, ymax = upper)
  geom_col(alpha = 0.8)
  geom_errorbar(width = 4)
  geom_hline(yintercept = 0)
  labs(title = "Group means", x = "Year")
  theme_classic()
}
```

Faceted and log-scaled:

```hay
@GRAPH(fit) {
  aes(x = year, y = value, color = factor(region))
  geom_line()
  scale_y_log10()
  facet_wrap(by = region, ncol = 2)
  theme_minimal()
}
```

Numeric color gradient:

```hay
@GRAPH(fit) {
  aes(x = educ, y = lwage, color = experience)
  geom_point(alpha = 0.8)
  scale_color_gradient(low = "#132b43", high = "#56b1f7")
  theme_minimal()
}
```

Date axis:

```hay
@GRAPH(fit) {
  aes(x = date, y = value)
  geom_line(linewidth = 1.8)
  scale_x_date(title = "Date")
  labs(title = "Monthly series")
  theme_minimal()
}
```

Categorical distribution:

```hay
@GRAPH(fit) {
  aes(x = happy, y = prestige)
  geom_violin(alpha = 0.3, fill = "#4e79a7")
  geom_boxplot(width = 0.12, fill = "white", alpha = 0.85)
  labs(title = "Prestige by happiness",
       x = "Happiness", y = "Prestige")
  theme_minimal()
}
```

Grouped bars:

```hay
@GRAPH(fit) {
  aes(x = quarter, y = revenue, color = segment)
  geom_col(position = "dodge")
  theme_minimal()
}
```

Histogram and density need only `x`:

```hay
@GRAPH(fit) {
  aes(x = wage)
  geom_histogram(bins = 30, fill = "#4e79a7")
  labs(title = "Wage distribution", x = "Wage", y = "Count")
  theme_minimal()
}
```

Grouped histograms stack by default; `position = "dodge"` or `"fill"` also
work. Densities stay overlaid (`identity`), as in ggplot2.

Stacked bars are the default when a color is mapped; `position = "fill"`
normalizes each x to a unit total:

```hay
@GRAPH(fit) {
  aes(x = workstat, y = one, color = happy)
  geom_col()                 // stack
  # geom_col(position = "fill")
  theme_minimal()
}
```

Horizontal layout:

```hay
@GRAPH(fit) {
  aes(x = happy, y = prestige)
  geom_boxplot(fill = "#4e79a7", alpha = 0.7)
  coord_flip()
  labs(title = "Prestige by happiness",
       x = "Prestige", y = "Happiness")
  theme_minimal()
}
```

---

## Plot backend

`ggnative` is the renderer. It is a Qt plugin loaded at startup, and it is the
only rendering path: there is no built-in fallback. A graph declares only its
mapping; no backend attribute is needed:

```hay
@GRAPH(fit) {
  aes(x = educ, y = lwage)
  geom_point()
  geom_smooth(method = ols)
}
```

`ggnative` is the default and only renderer, so the graph panel no longer
shows a backend selector. `backend = "ggnative"` remains accepted in existing
scripts.

The backend receives `GraphSpec::toJson()` and `portValueEnvelope()` and
returns a raster image. If the plugin is missing or returns a null image, the
panel shows the backend error; it never falls back to another renderer.

A backend can opt into the **data-file transport** with
`prefersDataFile() == true`. The shell then writes the DataFrame once per
frame version as a compact columnar snapshot (`QNSTDF1`: column names, types
and float64/string values) and calls `renderFile(spec, path, ...)`. This keeps
large frames out of the per-paint JSON envelope and is the path a future
out-of-process backend or project daemon will use. `readDataFile()` in
`src/sdk/qnesto_plot.h` turns the snapshot back into a column envelope;
backends can also stream it directly. `ggnative` opts in.

### `ggnative`

`haylang-studio/ggnative` is the renderer. It supports:

- points, lines/path/step, OLS smooths with confidence bands;
- bars/cols with identity, stack (default with color), fill and dodge;
- areas with identity, stack (default with color) and fill;
- densities with identity, stack and fill;
- histograms with `bins`/`binwidth`, optional `weight`, and identity/stack/fill/dodge positions;
- kernel densities with `adjust`;
- heatmaps (`geom_tile`) with categorical x/y or numeric grids;
- segments from `xend`/`yend`;
- per-layer `x`/`y`/range mappings and per-layer `size`/`alpha`/`shape`/
  `linetype`/`linewidth`/`weight` mappings, with `inherit.aes = false`;
- areas, ribbons, error bars, reference lines, text and boxed labels;
- `facet_wrap` and `facet_grid`, with shared or free panel ranges;
- base-10 log and square-root axes, date axes, discrete x/y scales and custom
  limits/breaks/labels;
- continuous color gradients, including across facets with a shared range;
- dark/light surfaces;
- cached images in the panel;
- true vector PDF/SVG export through `VectorPlotBackendInterface`;
- `geom_summary` points with standard-error, SD or range bars;
- `geom_freqpoly` and `boundary`/`center` anchoring for histogram bins;
- `geom_abline` reference lines with a slope and intercept;
- point shapes (circle, square, triangle, diamond, plus, cross, star);
- area-proportional `aes(size)` mappings with a size legend and
  `scale_size_continuous(range = [...])`;
- `aes(alpha)` mappings with a transparency legend and
  `scale_alpha_continuous(range = [...])`;
- `aes(shape)` mappings with a shape legend and relabeling;
- `max_points` caps for very large point clouds;
- `geom_bin2d` and `geom_hex` density grids with a count legend;
- left/right closed histogram bins;
- summary layers with independent center/lower/upper functions;
- empirical CDFs through `geom_ecdf`;
- styled label boxes and panel tags;
- arrowheads and curved connectors;
- annotated rectangles through `geom_rect` without x/y;
- 2D density contours (lines and filled bands), binned axes/colors, spokes,
  connector labels, horizontal error bars, linetype and linewidth
  mappings/legends, and programmatic batch panel/data export.
- ribbon/area outlines through `color`, `linewidth` and `linetype`;
- configurable legend block order and spacing, with full-height vertical
  gradients;
- programmatic `@EXPORT` files and daemon `--render` graph exports.
- custom tick labels on continuous and date scales;
- manual/brewer scales with limits, labels and titles;
- linear secondary x/y axes through `sec_axis`, including `coord_flip()`.
- deterministic jittered points;
- loess smoothers with `span` and an approximate confidence band;
- `geom_linerange` and `geom_pointrange` for precomputed intervals;
- `geom_rug` marginal ticks;
- fixed data aspect ratios with `coord_fixed()`;
- reversed axes through `scale_x_reverse()` / `scale_y_reverse()`;
- diverging color gradients with a configurable midpoint;
- multi-stop gradient ramps through `scale_color_gradientn`;
- automatic text labels for bar values, counts and percentages, with nudge,
  rotation and justification controls;
- `geom_bar(stat = "count")` directly from raw categorical data;
- theme control for tick size/angle, plot title and legend title sizes;
- plot captions through `labs(caption = ...)`;
- `theme_gray`, `theme_light` and `theme_void` surfaces;
- grid/axis-line/panel-border toggles.

It supports character x and y columns as ordered categories, categorical
boxplots and violins, dodged bars/boxes/violins, `coord_flip()` for every
geometry, and per-layer `x`/`y`/range and style mappings. Statistical layers
still compute their groups from the global mapping.

### `ggnative` gallery

The `examples/ggnative_*.json` projects are runnable references:

| File | What it shows |
| --- | --- |
| `ggnative_dates.json` | Date axis, line, dashed rule, caption |
| `ggnative_gradient.json` | Viridis gradient plus an OLS confidence band |
| `ggnative_loess.json` | Loess wage curve with a confidence band |
| `ggnative_gradient_facets.json` | One shared gradient range across `facet_wrap` panels |
| `ggnative_free_scales.json` | `facet_wrap(scales = "free_y")` for sex-specific wage ranges |
| `ggnative_areas.json` | Layered area + line and a vertical rule |
| `ggnative_bars.json` | Two-node pipeline: collapse, bars, labels and a rule |
| `ggnative_log.json` | Log–log axes, gradient color and the dark theme |
| `ggnative_distributions.json` | Categorical violin + boxplot and dodged bars |
| `ggnative_flip.json` | Horizontal notched boxplot with variable width |
| `ggnative_summary.json` | Mean fare by year with standard-error bars |
| `ggnative_freqpoly.json` | Frequency polygon with bins anchored at zero |
| `ggnative_stacked.json` | Default stacked bars with rotated categories |
| `ggnative_histogram.json` | Binned wage distribution without a y aesthetic |
| `ggnative_density.json` | Kernel density without a y aesthetic |
| `ggnative_density_groups.json` | Stacked wage densities by sex |
| `ggnative_ecdf.json` | Cumulative wage distributions by sex |
| `ggnative_annotations.json` | Boxed airfare labels and a panel tag |
| `ggnative_density2d.json` | Wage density contours |
| `ggnative_density2d_filled.json` | Filled wage density bands |
| `ggnative_spoke.json` | Angle/radius spokes with arrows |
| `ggnative_linetype.json` | Colour + line type wage ECDFs |
| `ggnative_linewidth.json` | Colour + line thickness wage ECDFs |
| `ggnative_errorbarh.json` | Horizontal xmin–xmax intervals |
| `ggnative_positions.json` | `dodge2` bars with `jitterdodge` points |
| `ggnative_stats.json` | Independent `stat_summary` / `stat_smooth` layers |
| `ggnative_after_stat.json` | `stat_count` with `after_stat(count)` |
| `ggnative_theme_elements.json` | `theme()` elements, facet strips, legend keys |
| `ggnative_transforms.json` | `scale_x_log2()` with `scale_y_ln()` |
| `ggnative_time_scales.json` | `scale_x_time()` with timezone datetimes |
| `ggnative_date_breaks.json` | Explicit `date_breaks` and `date_labels` |
| `ggnative_polar.json` | `coord_polar(theta = "y")` pie chart |
| `ggnative_radial.json` | `coord_radial` arcs, grid and donut hole |
| `ggnative_crossbar.json` | `geom_crossbar` intervals with a middle line |
| `ggnative_ellipse.json` | 95% confidence ellipses through `stat_ellipse` |
| `ggnative_dotplot.json` | Stacked `geom_dotplot` bins |
| `ggnative_guides.json` | `guides()` titles and hidden legends |
| `ggnative_scale_semantics.json` | `oob = "squish"` with custom expansion |
| `ggnative_manual_scales.json` | Manual shape/linetype and size-area scales |
| `ggnative_annotate.json` | Fixed-coordinate text, rect, arrow and point |
| `ggnative_facet_labellers.json` | Multi-variable facets with `label_both` |
| `ggnative_facet_labeller_wrap.json` | Wrapped strip labels with explicit text |
| `ggnative_facet_labeller_parsed.json` | Plotmath-style Greek labels and indices |
| `ggnative_facet_switch.json` | Bottom facet strips via `switch = "x"` |
| `ggnative_facet_drop.json` | Empty combinations kept with `drop = false` |
| `ggnative_facet_space.json` | Free panel sizes with `space = "free"` |
| `ggnative_facet_as_table.json` | Bottom-up grid rows with `as.table = false` |
| `ggnative_strip_position.json` | Right-side facet strip |
| `ggnative_contour.json` | Contour lines from x/y/z data |
| `ggnative_summary_2d.json` | Mean z per rectangular bin |
| `ggnative_summary_hex.json` | Mean z per hexagonal bin |
| `ggnative_unique.json` | Duplicate rows removed with `stat_unique` |
| `ggnative_function.json` | `stat_function` with sin and cos curves |
| `ggnative_text_repel.json` | Overlapping labels pushed apart deterministically |
| `ggnative_summary_bin.json` | Binned mean/se through `stat_summary_bin` |
| `ggnative_stack_vjust.json` | Stacked labels centred with `vjust = 0.5` |
| `ggnative_quantile.json` | 10th/50th/90th quantile regression lines |
| `ggnative_legend_inside.json` | Legend positioned inside the panel |
| `ggnative_extension_demo.json` | Plugin-provided `geom_range` and `stat_trend` |
| `ggnative_scale_extension.json` | Plugin `asinh` transform and `ocean` palette |
| `ggnative_scale_extension_breaks.json` | Plugin `percent` axis breaks and labels |
| `ggnative_scale_extension_discrete.json` | Plugin discrete order/labels |
| `ggnative_stat_pipeline.json` | Extension stat column via `after_stat(trend)` |
| `ggnative_scale_guide.json` | Per-scale `guide = "none"` for axis and legend |
| `ggnative_guide_axis.json` | `guide_axis(angle = 45)` and hidden y guide |
| `ggnative_guide_steps.json` | Stepped colourbar with `guide_coloursteps()` |
| `ggnative_guide_bins.json` | `guide_bins()` with per-bin interval labels |
| `ggnative_identity_scales.json` | Direct size/alpha/linewidth values |
| `ggnative_theme_rel.json` | Relative text sizes with `rel()` |
| `ggnative_theme_units.json` | `theme_set` and `unit()` margins |
| `ggnative_strip_sides.json` | Per-side strip elements |
| `ggnative_legend_direction.json` | Horizontal legend keys |
| `ggnative_legend_justification.json` | Inside legend justification |
| `ggnative_custom_guide.json` | Custom guide painted by a plugin |
| `ggnative_extension_theme.json` | Plugin theme and annotation |
| `ggnative_geom_sf.json` | Polygon features with `geom_sf`/`coord_sf` |
| `ggnative_geom_map.json` | `geom_map` with `map_id` grouping |
| `ggnative_coord_trans.json` | Post-stat `coord_trans(y = "log10")` |
| `ggnative_geom_raster.json` | `geom_raster` heatmap |
| `ggnative_geom_count.json` | `geom_count` overplot size |
| `ggnative_geom_label_repel.json` | `geom_label_repel` boxes |
| `ggnative_geom_contour_filled.json` | `geom_contour_filled` bands |
| `ggnative_geom_qq.json` | `geom_qq`/`geom_qq_line` with `sample` |
| `ggnative_geom_blank.json` | `geom_blank` reserving space |
| `ggnative_annotation_logticks.json` | `annotation_logticks` on a log axis |
| `ggnative_interaction.json` | Zoom/pan/hover/brush interaction demo |
| `selection_demo.json` | Brush → selection DataFrame → downstream node |
| `ggnative_after_stat_terms.json` | Histogram density via `stage(density)` |
| `ggnative_after_stat_prop.json` | Bar heights from `after_stat(prop)` |
| `ggnative_fill_stat.json` | Histogram bars filled by `after_stat(count)` |
| `ggnative_layer_aes.json` | Per-layer geometry and `inherit.aes` |
| `ggnative_binned_counts.json` | Binned axes and stepped count colors |
| `ggnative_binned.json` | Binned education axis |
| `ggnative_binned_dates.json` | Binned ISO date axis without `scale_x_date` |
| `ggnative_sqrt.json` | Square-root wage axis |
| `ggnative_decimal_dates.json` | Numeric decimal years with `date = true` |
| `ggnative_rects.json` | Annotation-only recession bands |
| `ggnative_heatmap.json` | Route × year heatmap with a continuous fill |
| `ggnative_segments.json` | Crossing segments with arrowheads |
| `ggnative_abline.json` | Predicted vs actual wages with a y = x line |
| `ggnative_shapes.json` | Diamond markers and a connecting line |
| `ggnative_rug.json` | Marginal rugs on a wage scatter |
| `ggnative_jitter.json` | Jittered log wages by sex |
| `ggnative_theme.json` | Rotated year labels and a larger title |
| `ggnative_theme_gray.json` | Grey panel with a white grid |
| `ggnative_bin2d.json` | 2D wage density with count colors |
| `ggnative_hex.json` | Hexagonal wage density with a count legend |
| `ggnative_sec_axis.json` | Hourly wage with an annual secondary axis |
| `ggnative_summary_bounds.json` | Mean airfare with Q1–Q3 bars |
| `ggnative_legend_order.json` | Reordered and spaced legend blocks |
| `ggnative_fixed.json` | Square calibration plot through `coord_fixed()` |
| `ggnative_reverse.json` | Airfare trend with a reversed time axis |
| `ggnative_diverging.json` | Residuals colored by a diverging gradient around zero |
| `ggnative_count_bars.json` | Row counts by sex without a y column |
| `ggnative_size.json` | Point area mapped to experience with a custom range |
| `ggnative_alpha.json` | Point opacity mapped to experience with a custom range |
| `ggnative_shape_map.json` | Jittered wages with marker shapes by sex |
| `ggnative_label_position.json` | Rotated labels inside airfare bars |
| `ggnative_gradientn.json` | Four-stop color ramp for education |
| `ggnative_layer_aes.json` | Per-layer geometry, color, style and `inherit.aes` |

Open one with **File → Open Project**; the panel header already shows
`ggnative`. The same specs render from the CLI:

```bash
./qnesto-daemon run haylang-studio/econograph/examples/ggnative_dates.json
```

and export graphs programmatically with `@EXPORT` or daemon `--render`.

### Backend API

A plugin implements `qnesto::sdk::PlotBackendInterface`:

```cpp
class MyBackend : public qnesto::sdk::PlotBackendInterface {
public:
    QString id() const override { return "mybackend"; }
    QString title() const override { return "My backend"; }

    QImage render(const QJsonObject& spec,
                  const QJsonObject& data,
                  const QSize& size,
                  bool dark,
                  QString* error) override;
};
```

`ggnative` additionally exposes an internal geometry extension point in
`ggnative/ggnative_extensions.h`:

```cpp
class GeomExtension {
public:
    virtual QString id() const = 0;              // without "geom_"
    virtual QStringList requiredAes() const;
    virtual QJsonObject defaultParams() const;
    virtual bool paint(PlotGeomContext& context, QString* error) = 0;
};
```

`PlotGeomContext` gives extensions prepared points, layer parameters,
coordinate mapping, colour/size/linewidth helpers and panel bounds; the full
`LayerPaintContext` stays private. `geom_crossbar` now runs through this path
as the built-in proof of concept.

A plugin root can also implement `qnesto::sdk::PlotExtensionInterface` to
contribute `GeomExtension`/`StatExtension` objects. The shell owns a
`PlotExtensionRegistry` and injects it into every backend implementing
`PlotExtensionAware`; backends never call extension plugins directly. The
grammar accepts unknown `geom_<id>`/`stat_<id>` names and the renderer reports
the required aesthetics when the id is missing. `plot_ext_demo` is the
reference plugin: `geom_range` (x/y/xend/yend), `stat_trend` (least-squares
line per group), the `asinh` transform and the `ocean` palette. Extension
transforms are selected like built-ins (`scale_x_continuous(trans = "asinh")`),
palettes through `scale_color_brewer(palette = "ocean")`, and continuous axis
breaks/labels through `scale_y_continuous(extension = "percent")`, and
discrete order/labels through
`scale_color_brewer(palette = "ocean", extension = "ocean_order")`.
`geom_polygon`, `geom_sf` and `geom_map` draw grouped polygons from
`x`/`y`/`group` rows (already projected; `geom_map(map_id = region)` groups by
that column) and `coord_sf()` keeps a fixed aspect ratio.
Backends can implement `PlotViewInterface::viewRanges()` and
`PlotHitTestInterface::hitTest()` to expose interactive zoom/pan and hover
lookups to the shell; `ggnative` implements both.
`ScaleExtension::paintsGuide()/paintGuide()` let a scale draw its own legend
block (`scale_color_gradient(extension = "guide_demo")`), `ThemeExtension`
supplies a named element set (`theme(theme.extension = "mono_dark")`),
`AnnotationExtension` draws custom `annotate("<id>", ...)` entries, and
`PlotCapabilitiesInterface::capabilities()` reports the backend's geoms,
stats, coords, guides and registered extension ids for the UI.

and registers it during `PluginInterface::initialize`:

```cpp
if (host && host->shell())
    host->shell()->plotBackends().add(backend);
```

For vector PDF/SVG export, also implement `VectorPlotBackendInterface`:

```cpp
class MyBackend : public qnesto::sdk::PlotBackendInterface,
                  public qnesto::sdk::VectorPlotBackendInterface {
public:
    bool renderTo(QPainter* painter, const QJsonObject& spec,
                  const QJsonObject& data, const QSize& size,
                  bool dark, QString* error) override;
};
```

The shell calls `renderTo` with the PDF or SVG painter; if the cast or the
call fails, it falls back to the raster widget export for PDF.

The API lives in `src/sdk/qnesto_plot.h`. Backends run in-process; a backend
with a crash can take the UI down. The next isolation step is a separate
process with a file/Arrow data path.

`ggnative` is an original implementation. The grammar is inspired by ggplot2,
which is MIT-licensed; no R or ggplot2 runtime is required.

---

## Export and project files

### Export to Hayashi

`File → Export to Hayashi...` (`Ctrl+Alt+E`) writes the graph as a standalone
`.hay` script. Node outputs become `n<id>_out_<port>` variables, inputs are
bound in dependency order, and unconnected inputs keep their defaults.

The export keeps the computation, not the debugger:

- `@SHOW`, `@LOG` and expression `@TRACE` become prints;
- port-selector `@TRACE` is dropped;
- `@PAUSE` is dropped;
- `@STOP`/`@ASSERT` become `assert(...)`;
- `@SEED` is kept.
- `@GRAPH` blocks are stripped: the exported script is computation only.

Feedback graphs and non-numeric fan-in are refused.

### Project persistence

The project JSON holds nodes, edges, scripts and project options such as
`runOnOpen` (Graph → Run on Open). `@GRAPH` specs, ports and types are
re-derived from the scripts when the project loads. The graph block is part of
the script, so it is versioned with the project.

The live-graph refresh policy is stored globally in `QSettings` under
`live/refreshPolicyMs`. The shell Console height is also stored in
`QSettings`.

The QNEsto workspace restores open Econograph tabs on the next launch (for
every workspace window, with each window's own project/script/view tabs)
through the shell's workspace factories: project canvases (saved path, or inline graph
JSON for an unsaved project), script editors, live graph views, DataFrame
views, text views and the Graph log page. Script and view tabs reference their project by
a session id, so they reconnect to the restored canvas; missing projects,
nodes or `@GRAPH`/`@DATAFRAME`/`@TEXT` specs are skipped. Transient run
outputs are not persisted: restored graph/DataFrame views show their source
until the project runs again. The shell workspace format is documented in the
repository `README.md`.

### Headless project runs

`haylang-studio/qnesto-daemon` (built by `./build.sh`) runs a project without
the GUI:

```bash
qnesto-daemon run project.json
qnesto-daemon run project.json --out results --json
qnesto-daemon run project.json --render graph.pdf --backend libggnative.so
```

- loads the same project JSON, strips `@GRAPH` and executes every node;
- uses the same `GraphRunner` as the canvas, including evaluation order,
  feedback convergence and the persistent `hay-server` session;
- prints `title / output = value` for every output;
- `--out DIR` writes DataFrames as `<node>_<label>.csv` plus `results.json`
  with the envelopes;
- `--json` prints the envelopes instead of the text summary;
- `--quiet` hides execution logs;
- `--render PATH` saves a `@GRAPH` panel as `.pdf`, `.svg` or `.png` after the
  run (`--node`, `--port`, `--width`, `--height`, `--dark`); PDF and SVG are
  truly vector through a backend that implements `VectorPlotBackendInterface`.
  Width and height come from `--width`/`--height` when given, else from the
  graph's `@GRAPH(..., export_size = [width, height])`, else 960×640;
- `--backend PATH` selects the plot backend for `--render` (defaults to
  `QNESTO_GGNATIVE`, then `libggnative.so` next to the daemon);
- `--timeout SECONDS` aborts a stalled run (`0` disables it);
- exit code `0` on success, `1` when a node failed or timed out, `2` for usage
  or project-load errors.

This binary is also the project daemon. `serve` keeps a session alive behind a
local socket and speaks line-delimited JSON:

```bash
qnesto-daemon serve --project project.json --socket /tmp/qnesto.sock
# {"event":"listening","socket":"/tmp/qnesto.sock"}
```

Requests:

| Request | Effect |
| --- | --- |
| `{"id":1,"op":"state"}` | version, running/session flags, node count |
| `{"id":2,"op":"setGraph","graph":{...}}` | replaces the graph, resets the session |
| `{"id":3,"op":"open","path":"..."}` | loads a project file |
| `{"id":4,"op":"run"}` | full run |
| `{"id":5,"op":"step"}` | one node |
| `{"id":6,"op":"stop"}` | stops the current run |
| `{"id":7,"op":"reset"}` | clears outputs and dirty flags |
| `{"id":8,"op":"output","node":1,"port":1}` | returns the port envelope |
| `{"id":9,"op":"render","path":"graph.svg","node":1,"port":1}` | exports a `@GRAPH` panel (PDF/SVG/PNG) and returns its path, byte count and format |
| `{"id":10,"op":"shutdown"}` | closes the session and exits |
| `{"id":11,"op":"watch","all":false,"outputs":[{"node":2,"port":1}]}` | selects observed outputs for selective materialization (`all:false` by default; without `watch` the daemon keeps materializing all outputs) |

Events are interleaved with replies: `ready`, `log`, `runState`, `stepped`,
`paused`, `published` (`version` plus per-node `errors`), `reset`, `finished`,
`stopped` and `macroStop`. Every finished or paused run increments the version,
so a client can cache outputs per version.

`render` accepts the same optional fields as the CLI (`node`, `port`, `width`,
`height`, `dark`, `backend`); omitted width/height fall back to the graph's
`@GRAPH export_size` and then 960×640. The backend defaults to
`QNESTO_GGNATIVE` or a `libggnative.so` next to the daemon. Unlike a run, it
only exports the panel from the values already published, so call `run`
first.

The daemon exits when its client disconnects: closing the project ends the
session.

### GUI bridge

On desktop, a saved project (one with a project path) runs through
`qnesto-daemon` instead of the in-process runner:

- the canvas spawns `qnesto-daemon serve --socket <name>` lazily on the first
  run;
- before each full run, it sends `setGraph` with the current scripts and
  breakpoints;
- `published` carries every output, which the canvas mirrors back into the
  graph so the live panels and the next wiring check keep working;
- `stepped`, `paused`, `finished` and `macroStop` feed the same canvas signals
  as the local runner, so the debugger and execution highlight are unchanged;
- closing the canvas/project kills the daemon and with it the Hay session.

The executable is found through `QNESTO_DAEMON`, then `PATH`, then next to the
application or in `haylang-studio/`. If it cannot start, the canvas logs
`daemon unavailable` and falls back to the in-process runner for that session.
New/unsaved projects and the wasm build always use the local runner.

---

## Performance

The interpreter is the same one the console uses. Representative numbers
(release build, this machine):

| Operation | Cost |
| --- | --- |
| OLS on 200k rows | ~27 ms |
| OLS on 1M rows | ~84 ms |
| `nrow` / `mean` on a 1M-row DataFrame | ~0.2 ms |
| Protocol overhead per node | ~0.03 ms |
| DataFrame envelope for inspection at 200k×2 | ~95 ms |
| DataFrame envelope for inspection at 1M×2 | ~400 ms |

Scalar nodes run at console speed. Observed DataFrame outputs pay the
inspection copy when their envelope is published; unobserved rich outputs stay
reference-only in the session and are fetched on demand (`op:"output"` or when
a live panel needs them). The view projects an observed envelope to at most
5000 rows; the calculation transport is always the session reference.

For large live data, keep few panels observing large frames and choose a
sensible refresh interval. Server-side windowing, decimation and Arrow
transport remain future work.

---

## Known limits

- Rich lists (`List<DataFrame>`, `List<Model>`) only work when the list already
  exists in the session; fan-in of rich objects needs reference lists.
- Models cannot cross feedback edges.
- Nested lists are rejected.
- No session persistence, run manifest or headless CLI yet.
- Live panels are tied to the canvas that owns the session; closing the canvas
  invalidates them.
- The GUI daemon path currently applies to saved projects on desktop; new
  projects, files without a path and wasm run in-process.
- One `hay-server` per project; projects do not share sessions.
- `@GRAPH` does not support per-layer `angle`/`radius` mappings.
- `ggnative` statistical layers derive their groups from the global mapping.
- `ggnative` runs in-process; a crashing backend can crash the UI.
- Export refuses feedback graphs and non-numeric fan-in.
- No tidy evaluation, quasiquotation or arbitrary labeller functions: the
  grammar accepts literal values, `labels = [...]`, `label_parsed` and
  `label_wrap`.
- `legend.box` is accepted, but all aesthetics share one legend box.
- Manual numeric legends need `labels` (or fall back to the data keys).
- Styling is programmatic at the layer/plot level; rich text supports
  bold/italic/inline HTML, not arbitrary CSS.
- Per-facet style overrides and custom grobs beyond the SDK extension hooks
  (annotations and custom guides) are not provided.
- `geom_sf`/`geom_map` consume already-projected x/y/group rows; no CRS
  transform or sf file parser.
- `coord_curved` is not provided; cartesian, flip, fixed, polar/radial,
  `coord_sf` and post-stat `coord_trans` cover the core.
- Interaction covers zoom, pan, reset, hover, rectangle brushing, selection
  copy, focus dimming, a selection output port and sync across views of the
  same output. Cross-dataset selection linking is not provided; facet
  panels support hover/brush but keep a fixed view.

---

## Interaction

Interaction is opt-in per graph. Without it the panel is static: no zoom,
pan, selection, hover or interaction keyboard shortcuts. Enable it explicitly:

```hay
@GRAPH(df, interactive = true) { ... }
```

When enabled, live `@GRAPH` panels support mouse interaction through the
backend's optional view/hit-test interfaces:

- **Wheel** zooms around the cursor on continuous numeric axes.
- **Drag** pans the visible window.
- **Double-click** resets to the full data range.
- **Hover** shows the nearest point's x/y values as a tooltip.
- **Shift+drag** brushes a rectangle; the selected points are ringed and the
  live header shows how many were selected. Right-click the selection to
  **copy the rows**, toggle **Focus selection** or clear it.
  `PlotHitTestInterface::hitTestRect` exposes the same selection to linked
  views.
- **Keyboard**: `+`/`-` zoom, arrow keys pan, `Esc` clears/reset, `R`/`0`
  resets. Key handling is announced through the plot's accessible name.

Point marker sizes scale with the zoom factor (clamped to 0.25–8x), so a
zoomed scatter keeps its visual weight; legends and annotations stay at
screen size. Facet plots support hover/brush but keep a fixed view.

### Styling

Graph and DataFrame panels have no Style button or style editor. Styling is
declared programmatically in the `@GRAPH` block (`labs`, `theme_*`, layer
parameters) and in the active global JSON theme. Legacy per-port style
overrides stored in older project files remain readable.

### Advanced styling

- **Gradient lines**: when `color` is mapped to a continuous column,
  `geom_line`/`geom_path` interpolate the colour along every segment.
- **Custom dashes**: `linetype = "dash:8,4"` (or `custom:6,2,1,2`); named
  styles (`solid`, `dashed`, `dotted`, `dashdot`) still work.
- **Fonts**: `font.family` in the theme sets the base family; element objects
  accept their own `family` (axis text/title, titles, caption, strip).
- **Per-side axis lines**: `axis.line.bottom/top/left/right` accept
  `element_blank()` or `element_line(color, linewidth)`.
- **Rich labels**: `geom_text`/`geom_label`/`annotate()` accept
  `**bold**`, `*italic*` and inline HTML.

### Accessibility

- The default categorical palette is **Okabe–Ito**, safe under common colour
  vision deficiencies; `scale_color_brewer(palette = "okabe_ito")` exposes it
  by name.
- `labs(alt = "...")` sets a description used as SVG `<desc>`, PNG text
  metadata and PDF title; without it the title/subtitle/caption are used.
- Plots expose an accessible name/description and keyboard zoom/pan/reset.

### Selection table and outputs

- A brushed selection rings the points and shows the count in the live
  header. The plot context menu can copy the selected rows, toggle **Focus
  selection** (dim everything outside the selection) or clear the selection.
- Right-click a node and choose **Add Selection Output** to expose a
  `selection` DataFrame port. It carries the selected rows and can be wired
  to any downstream node. Graphs with a selection port run on the local
  runner (the daemon cannot see client-side selections).
- Live views of the same node/output share one selection model, so brushing
  one view updates the others; faceted plots inherit the dimming but do not
  yet hit-test inside individual facet panels.

The view is applied as `coord_cartesian` limits, so export (PNG/SVG/PDF) uses
the current zoom window. Zoom is disabled for date, categorical and polar
plots; hover still reports their labels.



Run the plugin checks:

```bash
./build/qnesto --plugins-dir haylang-studio --check-plugins
```

Run the econograph probe:

```bash
cd haylang-studio/econograph/tests
./run.sh
./run.sh ../examples/graph_macro.json
```

The probe builds a plugin that exercises the engine, data plane, typing,
canvas, runtime, live table, grammar parser and renderer. It loads
`libggnative.so` (or `ECONOGRAPH_GGNATIVE`) and renders every spec through the
backend. It also smoke-tests `qnesto-daemon` against `ols_demo.json`, including
`--out` CSV/JSON files, runs the `ggnative_*.json` examples headless, and checks
that `--render` and the `serve` render op write vector PDF/SVG without embedded
images plus a PNG.

Examples:

| File | What it shows |
| --- | --- |
| `ols_demo.json` | Minimal DataFrame → OLS |
| `ols_chart.json` | OLS fit/residual DataFrames |
| `graph_macro.json` | Point cloud + OLS smooth |
| `graph_facets.json` | `facet_wrap` by sex |
| `graph_grid.json` | `facet_grid` through `ggnative` |
| `graph_backend.json` | Backend selection |
| `ggnative_dates.json` | Date axis and reference rule in `ggnative` |
| `ggnative_gradient.json` | Continuous color and OLS band in `ggnative` |
| `ggnative_loess.json` | `geom_smooth(method = "loess")` |
| `ggnative_gradient_facets.json` | Shared gradient across facets |
| `ggnative_free_scales.json` | Free y scales per facet |
| `ggnative_areas.json` | Area and line layers in `ggnative` |
| `ggnative_bars.json` | Collapse pipeline with bars and labels |
| `ggnative_log.json` | Log axes and dark theme in `ggnative` |
| `ggnative_distributions.json` | Categorical violin/boxplot and dodged bars |
| `ggnative_flip.json` | `coord_flip()` with a notched boxplot |
| `ggnative_summary.json` | `geom_summary` mean and standard error |
| `ggnative_freqpoly.json` | `geom_freqpoly` with `binwidth` and `boundary` |
| `ggnative_stacked.json` | Stacked categorical bars and rotated labels |
| `ggnative_histogram.json` | Histogram with `aes(x=wage)` only |
| `ggnative_density.json` | Density curve with `aes(x=wage)` only |
| `ggnative_density_groups.json` | Stacked densities with a relabeled legend |
| `ggnative_ecdf.json` | Grouped ECDF without a y aesthetic |
| `ggnative_annotations.json` | `geom_label` fill and `labs(tag)` |
| `ggnative_density2d.json` | `geom_density_2d` contours |
| `ggnative_density2d_filled.json` | `geom_density_2d_filled` bands |
| `ggnative_spoke.json` | `geom_spoke` with angle/radius |
| `ggnative_linetype.json` | `aes(linetype = female)` with a line legend |
| `ggnative_linewidth.json` | `aes(linewidth = female)` with a thickness legend |
| `ggnative_errorbarh.json` | `geom_errorbarh` with caps |
| `ggnative_binned_counts.json` | `scale_*_binned` axes and colors |
| `ggnative_binned.json` | `scale_x_binned(bins = 6)` |
| `ggnative_binned_dates.json` | Automatic date strings with a binned axis |
| `ggnative_sqrt.json` | `scale_y_sqrt()` |
| `ggnative_decimal_dates.json` | `scale_x_binned(date = true)` for decimal years |
| `ggnative_rects.json` | `geom_rect` without x/y |
| `ggnative_heatmap.json` | `geom_tile` with a viridis fill |
| `ggnative_segments.json` | `geom_segment` with `arrow = true` |
| `ggnative_abline.json` | Labeled `geom_abline` on a calibration plot |
| `ggnative_shapes.json` | `geom_point(shape = "diamond")` |
| `ggnative_rug.json` | `geom_rug(sides = "bl")` |
| `ggnative_jitter.json` | `geom_jitter` with a discrete x axis |
| `ggnative_theme.json` | Theme text sizes and x label angle |
| `ggnative_theme_gray.json` | `theme_gray` panel and grid |
| `ggnative_bin2d.json` | `geom_bin2d(bins = 20)` with a count legend |
| `ggnative_hex.json` | `geom_hex(bins = 16)` with a count legend |
| `ggnative_sec_axis.json` | `scale_y_continuous(sec_axis = 2080)` |
| `ggnative_summary_bounds.json` | `fun.min = q1, fun.max = q3` |
| `ggnative_legend_order.json` | `legend.order` and `legend.spacing` |
| `ggnative_fixed.json` | `coord_fixed(ratio = 1)` |
| `ggnative_reverse.json` | `scale_x_reverse()` on a time series |
| `ggnative_diverging.json` | `scale_color_gradient2(midpoint = 0)` |
| `ggnative_count_bars.json` | `geom_bar(stat = "count")` on raw data |
| `ggnative_size.json` | `aes(size = exper)` plus `scale_size_continuous` |
| `ggnative_scale_manual.json` | Manual size and alpha values |
| `ggnative_scale_binned.json` | Binned continuous size |
| `ggnative_styles_advanced.json` | Gradient line, custom dash, font, axis sides, rich label |
| `ggnative_alpha.json` | `aes(alpha = exper)` plus `scale_alpha_continuous` |
| `ggnative_shape_map.json` | `aes(shape = female)` with a shape legend |
| `ggnative_label_position.json` | `geom_text` with nudge/angle/justification |
| `ggnative_gradientn.json` | `scale_color_gradientn` with four stops |
| `ggnative_layer_aes.json` | Different mappings per layer |
| `rich_values.json` | DataFrame, model and downstream consumers |

The wasm build lives in the root `wasm/` directory:

```bash
cd wasm
./build.sh
./test.sh
```

---

## Troubleshooting

**The graph does not open.**
Check that the output has an `@GRAPH` spec and that the output is a
`DataFrame`, then run the node again (or use **Graph → Run All**). If the spec
has an error, the graph panel shows the error. For a DataFrame table/chart,
declare `@DATAFRAME(output)` and run the node.

**The panel says the backend is missing or cannot render the spec.**
`ggnative` is the only renderer. Check that `libggnative.so` is installed next
to the studio (or set `ECONOGRAPH_GGNATIVE`). If the panel still reports an
error, the spec uses a feature the backend does not implement yet (for example
per-layer angle/radius mappings).

**Nothing updates periodically in a live panel.**
The default policy is `Off`: runs you start explicitly still update the graph,
but there is no timer. Choose **Graph → Refresh → Every N seconds** to rerun
the project automatically. If the source project was closed, the panel is
intentionally stale.

**A run fails after editing a type.**
Existing wires may now be incompatible; they turn red and block the run.
Reconnect them or fix the declared type.

**`hay-server` is missing.**
Scalar scripts still run through one-shot `hay`, but rich objects cannot be
kept between nodes. Install `hay-server` for full DataFrame/model graphs.

**The UI crashes after changing a plugin header.**
Rebuild all plugins; `haylang-studio/build.sh` now runs `qmake_all` so header
dependencies are refreshed. If an old object tree is suspect, remove
`haylang-studio/build` and rebuild once.

**A graph or project is slow.**
Close live panels that observe large DataFrames or lower the refresh
frequency; unobserved rich outputs are descriptor-only and fetched on demand.
Observed view envelopes are projected to 5000 rows client-side, but the full
inspection envelope is still transferred for each observed output.

---

## License

Econograph is part of QNesto and is distributed under the GNU Lesser General
Public License, version 3 or later (`LGPL-3.0-or-later`). See the repository's
[`COPYING.LESSER`](../../COPYING.LESSER) and [`COPYING`](../../COPYING).

The graph grammar is inspired by ggplot2, which is distributed under the MIT
license. Econograph does not link or embed ggplot2; `ggnative` is an
independent C++ implementation.
