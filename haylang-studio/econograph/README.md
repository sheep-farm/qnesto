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

The inspector reads the envelope stored on the port and refreshes when the
selected node runs and when a run finishes or stops. When the summary/inspect
protocol lands, the same tree will fetch pages from the session on demand.

## Known limits

- Rich lists (`List<DataFrame>`, `List<Model>`) are only supported when the
  list already exists in the session. Fan-in of rich objects needs reference
  lists and is refused for now.
- Models cannot cross feedback edges yet; feedback values are snapshots.
- Nested lists are rejected.
- There is no session persistence, run manifest or headless CLI yet; reopening
  a project starts from the scripts.
- The inspector consumes the in-memory envelope, so large DataFrames still pay
  the inspection copy per run.
- One `hay-server` process per project; projects do not share sessions.

## Tests and examples

- `tests/run.sh [project.json]` builds a probe plugin and runs the engine,
  data-plane, typing and canvas checks; an extra project is run and compared
  with its `<project>.expected.json` sidecar.
- `tests/build_wasm.sh` rebuilds the Hayashi wasm module and compares its
  results with `hay-server`.
- `examples/ols_demo.json` is a minimal DataFrame -> OLS graph.
- `examples/rich_values.json` exercises a DataFrame, a model, a model-derived
  DataFrame and a second consumer of the same DataFrame.

Build the plugin with `haylang-studio/build.sh` (from the repository root).
The wasm build lives in the root `wasm/` directory (`wasm/build.sh` and
`wasm/test.sh`).
