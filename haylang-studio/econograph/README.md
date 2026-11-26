# Econograph

Node-graph plugin for QNesto. A project is a `GraphCanvas` with a `Graph` of
script nodes; each canvas owns one Hayashi session and two nodes are never
called directly: values travel along graph edges and are evaluated by the
session.

On the desktop the session is a persistent `hay-server` process per canvas. If
the server is not installed, the canvas falls back to one-shot `hay` processes
(no rich objects in that mode). In the browser the session is the Hayashi wasm
module exposed by the host page.

Session variables are namespaced per node: `__n<id>_in_<port>`,
`__n<id>_inlist_<port>` and `__n<id>_out_<port>`. That keeps one node from
overwriting another node's values.

## Script directives

| Directive | Meaning |
| --- | --- |
| `@IN[label,cardinal[,default][,type]]` | input port; inside the script it expands to the current input value |
| `@INLIST[label,cardinal[,type]]` | input port always exposed as a list (type is the element type) |
| `@OUT[label,cardinal[,type]] = expr` | output port; assigns `expr` to a session variable |
| `@INIT[port,value]` | seed an output before the first iteration |
| `@TRACE` / `@TRACE(selector, ...)` | see *Console output* |
| `@LOG(label, expr)` | log `label = value` |
| `@SHOW(expr)` | print `expr` at the position of the directive |
| `@STOP(cond, "message")` | stop the run when `cond` is true |
| `@PAUSE(cond)` | pause after this node in a debug run |
| `@ASSERT(cond, "message")` | stop the run with an assertion failure |
| `@SEED(n)` | seed the node's random generator |

The third `@IN` argument is a numeric default. A non-numeric third argument is
read as a type, so both `@IN[x,1,0,Number]` (default + type) and
`@IN[x,1,Number]` (type only) work. An `@OUT[...]` line without `= expr` only
declares the port; it is stripped before the script runs.

## Value transport

- Scalars and lists travel as values.
- DataFrames, Series and models stay inside the session. A direct edge sends
  only the variable name: `{"ref": "__n<id>_out_<port>"}`; the runtime binds it
  with `set_ref`, which clones an `Arc` (a reference, not the data).
- **Feedback edges** carry a snapshot (`{"value": <envelope>}`), a real
  serialization/copy. Models are rejected on feedback edges because they
  cannot be reconstructed from JSON.
- **Numeric fan-in** on one input becomes a numeric list. Fan-in of rich
  objects needs reference lists (see *Known limits*) and is refused at
  connection time.
- The UI still receives a serialized envelope of each output for the debug
  panel and the value inspector. That copy is for inspection only; it is not
  the transport between nodes.

## `@IN` is immutable

**Contract: everything passed through `@IN` is read-only.** The binding is a
name for the producer's value in the same session, shared through Hayashi's
copy-on-write (COW) values.

- Reading is free. A write through the binding never reaches the producer.
- Hayashi values are COW, so a write through the binding detaches a private
  copy and charges that copy to the **consuming node**.
- To change a DataFrame, make the copy explicit in the node, so the cost is
  visible and owned by that node:

```stata
@IN[data,1]

let local = @IN[data,1]
generate local z = x + y      // the copy happens here

@OUT[rows,1] = nrow(local)
```

- The same input can feed several consumers (a diamond) without any of them
  seeing another's changes.
- This is a semantic contract backed by COW, not a type-system restriction:
  the language has no `const`. The invariant is covered by a regression test
  (`mutating an @IN binding leaves the producer unchanged`).

## Typed ports

Ports may declare a contract; undeclared ports are `Any` and behave exactly
as before.

```stata
@IN[data,1,DataFrame]            // type, no default
@IN[x,1,0,Number]                // numeric default then type
@OUT[model,1,Model]
@INLIST[models,1,Model]          // always a list of Model
```

Types: `Any`, `Number`, `Bool`, `Text`, `List`, `Matrix`, `DataFrame`,
`Series`, `Model`, `Json`. Names are case-insensitive. `List<T>` declares the
element type; nested lists are rejected. `List` without an argument means
`List<Any>`. Declared types are written to the project JSON.

Same kinds always share one color; `Any` is neutral gray:

| Type | Color | Type | Color |
| --- | --- | --- | --- |
| `DataFrame` | green | `Number` | blue |
| `Model` | amber | `Bool` | purple |
| `Series` | cyan | `Text` | slate |
| `List` / `Matrix` | teal | `Json` | pink |

- **Connection time**: incompatible ports are dimmed while wiring and refuse
  the connection; only `Any` and compatible types are accepted. Port colors
  follow the declared type. An incompatible wire that already exists (after
  editing types or loading an old project) is drawn in red and blocks the run.
- **Run time**: a value that does not match a declared input stops the run
  before the node executes; a mismatching output marks the node with an error,
  keeps its values for inspection, and stops the run.
- A `List<T>` input wraps a single value into a one-element list (`@INLIST` is
  the explicit form). A declared input with no value and no default is a run-time
  type error instead of silently reading zero. Lists of rich objects in a fan-in need reference lists,
  which are not implemented yet; such connections are refused with an explicit
  message.
- Inline uses such as `@IN[x,1]` inside an expression do not erase a type
  declared elsewhere in the same script.

## Running and debugging

| Action | Shortcut | Behavior |
| --- | --- | --- |
| Run All (Rebuild) | `F5` | clears every output and executes the whole graph |
| Run Changed | `F6` | executes only dirty nodes and their descendants |
| Debug Graph | `Ctrl+F5` | executes everything, stopping at breakpoints |
| Step Node | `F10` | executes one node |
| Stop Graph | `Shift+F5` | stops the session |
| Toggle Breakpoint | `F9` | breakpoint on the selected node |
| Reset Graph | `Ctrl+Shift+F5` | clears values, errors and highlights; keeps nodes, wires, scripts and breakpoints |

When a session is paused at a breakpoint, `F5` resumes it instead of starting
a new run; `F6` stops the paused session first. `Run Changed` is disabled when
nothing is dirty and while a run or paused session is active.

A breakpoint pauses **before** the node runs. `@PAUSE` pauses after the node
and only in a debug run. The canvas highlights the executing node and the last
executed node, and the debug header reports node, iteration and step.

### Incremental runs

A node is dirty when its script or ports change, when its wiring changes, when
a wire or an upstream node is deleted, when the project is reset, or when
feedback settings change. Clean nodes keep their outputs, and the debug panel
keeps showing them, so a small edit does not re-run the whole graph.

- Full and debug runs execute every node and clear the dirty flags on success.
- A node that fails stays dirty, so the next incremental run retries it.
- Graphs with feedback are conservative: an incremental run executes the whole
  graph and says so in the log.
- Incremental execution cannot see dependencies on session globals, random
  draws or external files. Use `@IN` for data dependencies; a run manifest and
  a disk cache will cover the rest later.

### Feedback and convergence

Closing a cycle automatically marks the closing edge as a feedback edge (a
unit delay); it is drawn dashed. Feedback graphs iterate until the largest
output change is below the tolerance or the iteration limit is reached.
`Graph → Simulation Settings...` changes both values.

## Export to Hayashi

`File → Export to Hayashi...` (`Ctrl+Alt+E`) writes the whole graph as one
standalone `.hay` script. Node outputs become variables
(`n<id>_out_<port>`), inputs are bound in dependency order
(`n<id>_in_<port>`), and unconnected inputs keep their declared defaults (or
zero). The end of the file lists every exported output variable.

The export keeps the computation, not the debugger:

- `@SHOW`, `@LOG` and expression `@TRACE` become `print` calls; a
  port-selector `@TRACE` has no single-script equivalent and is dropped.
- `@PAUSE` is debug-only and is dropped.
- `@STOP` and `@ASSERT` become `assert(...)`, so a stop fails the script
  instead of ending a graph run gracefully.
- `@SEED` is kept; `@INIT` only matters for feedback and is dropped.

Limits: feedback graphs are refused (there is no single-script convergence
loop yet) and non-numeric fan-in is refused (the canvas would flatten it to
text). Numeric fan-in exports as a list; `@INLIST` wraps a non-list source.
Plugin imports and API keys stay inside the node scripts, so the target
machine needs the same Hayashi plugins. The script runs silently unless a
node uses `@SHOW`, `@LOG` or an expression `@TRACE`; the exported output
variables are listed at the end for inspection.

## Console output

Every line a script prints reaches the Graph log under the node title:
`print`, `display`, `summarize`, `describe`, `esttab`, warnings and errors.
Only the internal `ECONO_*` control lines are filtered.

`@TRACE` has two forms:

- port selectors (`all`, `in`, `out`, a port label, or a cardinal number)
  produce a concise summary before/after the node, built by the canvas;
- anything else is an expression and is displayed at that point in the script
  with the language's formatting:

```stata
@TRACE(df)        // prints the DataFrame table where the line sits
@TRACE(model)     // port label: prints "out: model = OLS(...)" instead
```

`@LOG(label, expr)` logs a labelled value; `@SHOW(expr)` is an explicit
`print`. Neither is required to see output.

## Graph Debug panel

The right-hand panel has two areas in a vertical splitter:

- **Outputs**: one row per node output, with its summary, selection and
  statuses (paused, last executed, executed).
- **Inspector**: selecting an output shows it below, with a title and the
  value tree.

The inspector is lazy: sections load when expanded and long values page through
"load more" rows (200 values per page) instead of truncating.

- **DataFrame**: row/column counts and one expandable node per column, with
  type, value count, missing count and indexed values.
- **Model**: fit statistics, a coefficients table (estimate, standard error,
  t, p, confidence interval), residuals, fitted values and intervals.
- **Series / List / Matrix**: indexed values, paged.
- **Text / JSON**: full text (with tooltip) or a nested object tree.

**DataFrame view**: right-click a DataFrame output (or double-click it) in
the Outputs list and choose *View DataFrame...* for a read-only table. Graphs
are declared in the script with `@GRAPH` (next section), not chosen from a
DataFrame popup: an output with a spec opens its graph on double-click. Large
frames show the first 5000 rows and say so in the header.

The inspector reads the envelope stored on the port and refreshes when the
selected node runs and when a run finishes or stops. When the summary/inspect
protocol lands, the same tree will fetch pages from the session on demand.

## Live panels

DataFrame and `@GRAPH` views opened from Graph Debug are live: the header
exposes a refresh policy (Off, 1–60 s) and a *Refresh* button. Each run publishes a monotonic
version through `ModelRuntime`; the open table or chart reads the current
output only when that version changes. The table is a `QAbstractTableModel`,
so a refresh updates cells through `dataChanged` instead of rebuilding a
`QTableWidget`; the chart keeps its widget and replaces the projected series.

The runtime coalesces refresh requests: if a run is in progress, one follow-up
run is scheduled after the current version publishes. A failed node or a
stopped run leaves the last good version visible and marks the panel with the
error; `@STOP` publishes the outputs it reached.

The refresh policy is stored per view in `QSettings`, keyed by project path,
node and port. This first host is canvas-bound: closing the source project
invalidates its panels. Moving the session and scheduler into a project
daemon is the next step, so panels survive their canvas tab.

## Declarative graphs (`@GRAPH`)

A graph is declared in the script and attached to a named output. `@GRAPH`
is studio metadata, not Hayashi code: the econograph parser removes the block
before executing the script.

```hay
let fit = keep(df, educ, lwage, yhat)
@OUT[fit, 1, DataFrame] = fit

@GRAPH(fit) {
  aes(x = educ, y = lwage, color = factor(region))
  geom_point(alpha = 0.3, size = 2)
  geom_smooth(method = ols, se = false, color = "#e45756")
  labs(title = "Wage and education",
       x = "Years of education", y = "Log wage")
  theme_minimal(base_size = 11)
}
```

The macro points at the output label (`fit`) or its one-based index. The
output must be a DataFrame. Double-click the output in Graph Debug to open
its declared graph; the old generic DataFrame graph popup is gone. The panel
honours the same Off/1–60 s refresh policy as the table and updates through
`ModelRuntime`.

Current grammar subset:

- aesthetics: global `x`, `y`, `color`, `fill`, `group`, `label`, `ymin`,
  `ymax`; fixed per-layer `color`, `fill`, `size`, `alpha`,
  `linewidth`, `linetype`, `se`, `method`, `width`, `label`;
- layers: `geom_point`, `geom_line`, `geom_path`, `geom_step`,
  `geom_smooth` (OLS with optional CI band), `geom_bar`, `geom_col`,
  `geom_area`, `geom_ribbon`, `geom_errorbar`, `geom_hline`,
  `geom_vline`, `geom_text`;
- scales: linear and base-10 log axes (`scale_x_log10` / `scale_y_log10`),
  `title`, `limits`, `breaks`, `labels`; `scale_color_brewer` (`Dark2`,
  `Set1`, `Set2`, `Paired`), `scale_color_manual` / `scale_fill_manual`, and
  continuous gradients (`scale_color_gradient`, `scale_color_viridis`);
- facets: `facet_wrap(by = ..., ncol = ...)` and
  `facet_grid(rows = ..., cols = ...)`;
- `labs`, `theme_minimal`, `theme_classic`, `theme_dark` and `base_size`.

Bars, areas, ribbons and error bars currently require a numeric x axis. Not
implemented yet: `coord_flip`, date axes, categorical x axes, boxplots and
per-layer aesthetic mappings. These are reported as errors instead of being
silently ignored.

`examples/graph_macro.json` is the reference example.

## Plot backends

The native grammar renderer is the default. An optional backend can be
selected per graph:

```hay
@GRAPH(fit, backend = "ggnative") {
  aes(x = educ, y = lwage)
  geom_point()
  geom_smooth(method = ols)
}
```

A plugin implements `qnesto::sdk::PlotBackendInterface`, registers itself on
`ShellInterface::plotBackends()`, and receives `GraphSpec::toJson()` plus
`portValueEnvelope()` as a raster request. If the backend is missing, returns
a null image, or does not understand the spec, the native renderer takes over.
The backend is deliberately optional: wasm keeps the native path, and the
desktop can load a ggplot2-style engine without making it a hard dependency.

`haylang-studio/ggnative` is the seed backend: it currently supports points,
lines, OLS smooths, bars/cols, error bars, reference lines, text labels,
`facet_wrap`/`facet_grid` with shared ranges, base-10 log axes, and a
dark/light surface. Continuous color gradients and unsupported native features
(for example `coord_flip`) still fall back to the native renderer. It is the extension point for a
fuller grammar engine, not yet a ggplot2 replacement.

## Performance expectations

The interpreter is the same one the console uses; the graph adds transport and
inspection costs. Representative numbers (release build, this machine):

- OLS on 200k rows: ~27 ms inside a node; on 1M rows: ~84 ms.
- A node that only reads a DataFrame by reference (`nrow`, `mean`): ~0.2 ms at
  1M rows. The binding itself is free.
- Protocol overhead per node: ~0.03 ms.
- A DataFrame output is serialized for the panel and inspector: ~95 ms at
  200k x 2 (~8 MB) and ~400 ms at 1M x 2 (~40 MB), including the canvas parse.
- Model outputs are a few KB and effectively free.

So scalar and model nodes run at console speed; DataFrame-heavy nodes pay the
inspection copy. The summary/inspect protocol in *Known limits* removes that
cost.

## Practical use

Good fit today:

- cross-sectional econometrics with several specifications sharing one
  dataset (robustness tables, specification curves, estimator comparisons);
- medium datasets (tens of thousands to a few hundred thousand rows);
- work where the structure matters and outputs must be inspected side by side.

Not yet a good fit:

- millions of rows flowing through many DataFrame nodes;
- long cleaning pipelines split into micro-nodes (keep the deep cleaning in
  one script node);
- iterative estimators that refine a model across feedback edges;
- archival reproducibility, CI, headless batch runs or multi-user sharing.

Testing with real projects: pick two or three analyses with a concrete
deliverable, keep a friction log, version the project JSON in git, record the
Hayashi version and seeds, and add a `<project>.expected.json` sidecar so the
built-in probe can catch regressions. Keeping the same analysis reproducible
as a single Hayashi script is a useful escape hatch (`File → Export to
Hayashi...`).

## Known limits

- Rich lists (`List<DataFrame>`, `List<Model>`) are only supported when the
  list already exists in the session. Fan-in of rich objects needs reference
  lists and is refused for now.
- Models cannot cross feedback edges yet; feedback values are snapshots.
- Nested lists are rejected.
- There is no session persistence, run manifest or headless CLI yet; reopening
  a project starts from the scripts.
- The inspector consumes the in-memory envelope, so large DataFrames still pay
  the inspection copy per run. Live panels also project the current envelope
  (up to 5000 rows); server-side windowing/decimation is not implemented yet.
- Live panels are tied to the canvas that owns the graph session. Closing that
  canvas invalidates the panel instead of keeping the model running.
- One `hay-server` process per project; projects do not share sessions.

## Tests and examples

- `tests/run.sh [project.json]` builds a probe plugin and runs the engine,
  data-plane, typing and canvas checks; an extra project is run and compared
  with its `<project>.expected.json` sidecar.
- `tests/build_wasm.sh` rebuilds the Hayashi wasm module and compares its
  results with `hay-server`.
- `examples/ols_demo.json` is a minimal DataFrame -> OLS graph.
- `examples/ols_chart.json` is a small OLS whose fitted values and residuals
  come out as separate DataFrames: run it, then open `fit` or `resid` from
  Graph Debug to inspect the table. Add an `@GRAPH(fit) { ... }` block to
  declare its graph.
- `examples/graph_macro.json` declares a point cloud plus an OLS smooth for
  Wooldridge `wage1` and is the reference for `@GRAPH`.
- `examples/graph_facets.json` is the same idea split by sex with
  `facet_wrap(by = female, ncol = 2)`.
- `examples/graph_backend.json` selects the optional `ggnative` backend with
  `@GRAPH(fit, backend = "ggnative")`.
- `examples/graph_grid.json` exercises `facet_grid` with the `ggnative`
  backend.
- `examples/rich_values.json` exercises a DataFrame, a model, a model-derived
  DataFrame and a second consumer of the same DataFrame.

Build the plugin with `haylang-studio/build.sh` (from the repository root).
The wasm build lives in the root `wasm/` directory (`wasm/build.sh` and
`wasm/test.sh`).
