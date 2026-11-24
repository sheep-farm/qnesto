# Econograph

Node-graph plugin for QNesto. A project is a `GraphCanvas` with a `Graph` of
script nodes; each canvas owns one Hayashi session (`hay-server` on the
desktop, `WasmSession` in the browser). Nodes never call each other: values
travel along graph edges and are evaluated by the session.

## Script directives

| Directive | Meaning |
| --- | --- |
| `@IN[label,cardinal[,default]]` | input port; inside the script it expands to the current input value |
| `@INLIST[label,cardinal]` | input port always exposed as a list |
| `@OUT[label,cardinal] = expr` | output port; assigns `expr` to a session variable |
| `@INIT[port,value]` | seed an output before the first iteration |
| `@TRACE` / `@TRACE(selector, ...)` | see *Console output* |
| `@LOG(label, expr)` | log `label = value` |
| `@STOP(cond, "message")` | stop the run when `cond` is true |
| `@PAUSE(cond)` | pause after this node in a debug run |
| `@ASSERT(cond, "message")` | stop the run with an assertion failure |
| `@SEED(n)` | seed the node's random generator |

`@SHOW(expr)` is a convenience alias for `print(expr)`; it is not needed to
see output (see below).

## Value transport

- Scalars and lists are sent as values.
- DataFrames, Series and models stay inside the session. A direct edge sends
  only the variable name: `{"ref": "__n<id>_out_<port>"}`; the runtime binds
  it with `set_ref`, which clones an `Arc` (a reference, not the data).
- **Feedback edges and fan-in** carry a snapshot: the engine sends
  `{"value": <envelope>}`, a real serialization/copy. Models are rejected on
  feedback edges because they cannot be reconstructed from JSON.
- The UI still receives a serialized envelope of each output for the debug
  panel and the value inspector. That copy is for inspection only; it is not
  the transport between nodes.

## Value inspector

Selecting an output row in the Graph Debug panel shows a hierarchical
inspector below the outputs, inside the same panel (the splitter is
resizable). It is lazy: sections load when expanded and long values page
through "load more" rows (200 values per page) instead of truncating.

- **DataFrame**: row/column counts and one expandable node per column, with
  type, value count, missing count and indexed values.
- **Model**: fit statistics, a coefficients table (estimate, standard error,
  t, p, confidence interval), residuals, fitted values and intervals.
- **Series / List / Matrix**: indexed values, paged.
- **Text / JSON**: full text (with tooltip) or a nested object tree.

The inspector currently reads the envelope stored on the port. When the
summary/inspect protocol lands, the same tree will fetch pages from the
session on demand.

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
`Series`, `Model`, `Json`. `List<T>` declares the element type; nested lists
are rejected. `List` without an argument means `List<Any>`.

- **Connection time**: incompatible ports are dimmed while wiring and refuse
  the connection; only `Any` and exact (or compatible list) matches are
  accepted. Colors follow the declared type. An incompatible wire that already
  exists (after editing types or loading an old project) is drawn in red and
  blocks the run.
- **Run time**: a value that does not match a declared input stops the run
  before the node executes; a mismatching output marks the node with an error
  and keeps its values for inspection.
- A `List<T>` input wraps a single value into a one-element list (numeric
  values natively, `@INLIST` for others). Lists of rich objects in a fan-in
  need reference lists, which are not implemented yet; such connections are
  refused with an explicit message.
- Inline uses such as `@IN[x,1]` inside an expression do not erase a type
  declared elsewhere in the same script.

## Incremental runs

`F6` (**Run Changed**, incremental) executes only the dirty nodes and their
descendants. `F5` (**Run All (Rebuild)**) rebuilds every node. A
node becomes dirty when its script or ports change, when its wiring changes,
when a wire or an upstream node is deleted, when the project is reset, or when
feedback settings change. Clean nodes keep their outputs, and the debug panel
keeps showing them, so a small edit does not re-run the whole graph.

- Full runs (`F5`) and debug runs (`Ctrl+F5`) still execute every node and
  clear the dirty flags on success.
- A node that fails stays dirty, so the next incremental run retries it.
- Graphs with feedback are conservative: an incremental run executes the whole
  graph and says so in the log.
- Incremental execution cannot see dependencies on session globals, random
  draws or external files. Use `@IN` for data dependencies; a run manifest and
  a disk cache will cover the rest later.

## `@IN` is immutable

**Contract: everything passed through `@IN` is read-only.** The binding is a
name for the producer's value in the same session, shared through Hayashi's
copy-on-write (COW) values.

- Reading is free. A node must never expect a write through its `@IN`
  binding to reach the producer: it never does.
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

## Tests and examples

- `tests/run.sh [project.json]` builds a probe plugin and runs the engine,
  data-plane and canvas checks; an extra project is run and compared with its
  `<project>.expected.json` sidecar.
- `tests/build_wasm.sh` compares the wasm session against `hay-server`.
- `examples/ols_demo.json` is a minimal DataFrame -> OLS graph.
