# User macros in Econograph

Econograph scripts can define **textual macros** written in Hayashi.
Macros let you package repeated code, generate directives, declare ports and
`@GRAPH` blocks, and keep project-specific data conventions outside the
Econograph engine.

The feature is deliberately a preprocessor, not a new runtime:

- macros are expanded **before** directives and `@GRAPH` metadata are parsed;
- the Hayashi runtime never sees a macro definition or a macro call;
- macros are textual, not functions: they substitute text and do not have
  closures, types, lexical scope or an independent runtime value model;
- the engine knows nothing about specific data sources. A user who wants a
  Quote Watch loader writes that macro in their own macro file.

For value-level reuse inside Hayashi, use ordinary Hayashi functions (`fn`).
Macros are for generating **code and directives**.

---

## Quick start

An expression macro:

```hay
@MACRO[square](x) {
  (($x) * ($x))
}

let area = @[square](5)       // expands to: let area = ((5) * (5))
```

A statement macro that declares an output:

```hay
@MACRO[emit_result](name, value) {
  @OUT[$name, 1, Number] = $value
}

@[emit_result](total, @[square](5))
```

A macro calling another macro:

```hay
@MACRO[square](x) { (($x) * ($x)) }
@MACRO[sumsq](a, b = 0) { @[square]($a) + @[square]($b) }

let total = @[sumsq](3, 4)    // ((3) * (3)) + ((4) * (4))
let same  = @[sumsq](a = 3, b = 4)
```

Macros can also live in a separate file:

```hay
@LOAD_MACRO("macros/math.mhay")

let total = @[sumsq](3, 4)
```

---

## Syntax reference

### Definition

```text
@MACRO[name](param1, param2 = default) {
  body
}
```

- `name` must be an identifier: `[A-Za-z_][A-Za-z0-9_]*`.
- The parameter list is optional: `@MACRO[zero] { 0 }` defines a macro with no
  parameters.
- Spaces are allowed between `@MACRO` and `[name]`, between `]` and `(`, and
  between the signature and `{`. Newlines are allowed before `{`.
- Parameters are separated by top-level commas. Respect for nested `(...)`,
  `[...]` and double-quoted strings applies when splitting parameters and
  arguments.
- A parameter is either `name` or `name=default`. Everything after the first
  `=` is the raw default text (trimmed). Defaults are not required to be
  literals.
- Duplicate parameter names and empty defaults are errors.
- The body is all text between the matching `{` and `}`. Braces inside
  double-quoted strings, `#`/`//` line comments and `/* ... */` block comments
  do not count toward nesting.
- Leading and trailing whitespace of the body is trimmed. Internal newlines,
  indentation and comments are preserved.
- Definitions are removed from the executable program. They are collected
  from the whole script (and `@LOAD_MACRO` files) before any invocation is
  expanded, so definitions may appear after their callers and may call each
  other.

### Invocation

```text
@[name](arg1, arg2, key = value)
@[name]()
@[name]
```

- `@[name](...)` is the explicit macro-call form. It is distinct from built-in
  directives such as `@IN[...]`, `@OUT[...]`, `@GRAPH(...)` and `@TRACE(...)`.
- Spaces and tabs are allowed between `]` and `(`.
- Arguments are separated by top-level commas. Commas inside parentheses,
  brackets or double-quoted strings do not split arguments.
- Positional and named arguments may be mixed. A named argument is recognized
  only when its name is a bare identifier followed by a single top-level `=`:
  `title = "Fitted"` is named, while `a == b`, `a != b`, `a >= b` and
  `"a=b"` are positional.
- Positional arguments fill parameters in order. Named arguments may appear in
  any order and bind by parameter name.
- Required parameters missing from the call, unknown named parameters,
  duplicate parameter bindings, empty arguments and extra positional arguments
  are errors.
- A call with no arguments may be written `@[name]()` or `@[name]`.

### Placeholder substitution

Inside a macro body, placeholders are replaced by the bound argument text:

| Placeholder | Meaning |
| --- | --- |
| `$name` | Replaced by the argument text bound to `name` |
| `${name}` | Same, with explicit braces (useful before identifier characters) |
| `$$` | Emits one literal `$` |
| `$unknown` / `${unknown}` | Left as written when no parameter has that name |

Substitution is **textual and literal**:

- The argument text, including quotes, is inserted verbatim.
- Substitution applies everywhere in the body, including inside double-quoted
  strings and comments. This is what lets a macro build SQL or paths with
  string arguments.
- If a placeholder is unknown, it is left untouched. This lets a macro body
  also contain `@GRAPH` constants such as `$ts`; however, if a macro parameter
  and a `@GRAPH` constant have the same name, the macro placeholder is
  substituted first and wins.
- `$name` consumes the complete identifier that follows `$`. For example, if
  the parameter is `ticker`, `$ticker_close` refers to `ticker_close`, not to
  `ticker` followed by `_close`. Use `${ticker}_close` when you need a
  delimiter.
- Because quotes are part of the argument, do not quote the same value twice.
  If the call passes `title = "Fitted"` (including quotes), write
  `labs(title = $title)` in the body. If the body already writes
  `labs(title = "$title")`, pass the unquoted text `title = Fitted`.
- `$$` is processed before ordinary placeholders. To emit a literal `$name`,
  write `$$name`.

### Macro call nesting

After a macro body is substituted, the resulting text is scanned again for
`@[name]` invocations. This is how macros call macros, including macros defined
later in the same script or loaded from another file.

Calls are recognized only in code positions. A `@[name]` appearing inside a
double-quoted string, a `#`/`//` line comment or a `/* ... */` block comment is
left unchanged. Parameter substitution itself still applies to those regions.

### Grammar

```text
macro-definition := "@MACRO" ws? "[" ws? identifier ws? "]" ws?
                    ( "(" param-list? ")" )? ws "{" body "}"
param-list       := param ( "," param )*
param            := identifier ( "=" raw-text )?

invocation       := "@[" ws? identifier ws? "]" ws? ( "(" arg-list? ")" )?
arg-list         := arg ( "," arg )*
arg              := raw-text | identifier "=" raw-text

load-directive   := "@LOAD_MACRO" ws? "(" path-list ")"
path-list        := path ( "," path )*
```

`ws` means spaces, tabs or newlines where noted; call/load whitespace between
the closing delimiter and `(` is spaces/tabs only.

---

## Loading macro libraries: `@LOAD_MACRO`

```hay
@LOAD_MACRO("macros/prices.mhay")
@LOAD_MACRO("macros/prices.mhay", "macros/math.mhay")
```

`@LOAD_MACRO` reads one or more files containing macro definitions. The
directive is removed before execution.

Macro libraries must use the **`.mhay`** extension. This keeps them visually
and technically distinct from executable `.hay` Hayashi scripts: a macro file
is a declarative library (definitions only), not a runnable program, and
`@LOAD_MACRO` rejects any other extension.

### Macro file rules

A macro file may contain only:

- whitespace;
- `#...`, `//...` and `/* ... */` comments;
- `@MACRO[...] { ... }` definitions;
- nested `@LOAD_MACRO(...)` directives.

Any other content (including bare Hayashi statements) is an error. This keeps
macro libraries declarative and prevents accidentally executing a file when
you meant to load definitions.

### Path resolution

Each path argument is unquoted and resolved as follows:

1. `~` or `~/...` expands to the user's home directory.
2. If the path is relative and the graph belongs to a project file, it is
   resolved relative to the **project file's directory**.
3. Otherwise, a relative path is resolved relative to the process's current
   working directory.
4. Absolute paths are used as-is.

Nested `@LOAD_MACRO` directives inside a loaded macro file resolve relative
paths against the **directory of the file containing that directive**.

`Graph::loadFromFile` and `Graph::saveToFile` keep the project base directory
up to date. Scripts created without a project file use the working directory.

### Names and recursion limits

- Macro names share one namespace across the script and all loaded files.
  Defining the same name twice is an error.
- Macro files must use the `.mhay` extension (case-insensitive); `.hay` and
  extensionless files are rejected.
- Include depth is limited to 16 nested files.
- `@LOAD_MACRO` is collected only at script top level or inside loaded macro
  files. A `@LOAD_MACRO` inside a macro body is not fetched during invocation.
- Macro definitions cannot be produced dynamically by another macro; all
  definitions are collected before expansion starts.

### Example with nested includes

`macros/base.mhay`:

```hay
@MACRO[scale](x, factor = 2) {
  (($x) * ($factor))
}
```

`macros/helpers.mhay`:

```hay
@LOAD_MACRO("base.mhay")

@MACRO[twice](x) {
  @[scale]($x)
}
```

Node script:

```hay
@LOAD_MACRO("macros/helpers.mhay")

let a = @[twice](4)         // expands to ((4) * (2))
let b = @[scale](3, 5)      // expands to ((3) * (5))
```

---

## Expansion order

Understanding the order prevents surprises.

1. **Collect definitions.** All `@MACRO` blocks and `@LOAD_MACRO` directives in
   the node script are read; loaded files may recursively load others. All
   definitions are registered before any call is expanded.
2. **Strip definitions and load directives.** They are replaced by blank lines
   (preserving newline counts) so they never reach port/graph parsing or
   Hayashi.
3. **Expand invocations.** Each `@[name](...)` outside strings/comments is
   replaced by its substituted body, recursively, with cycle/depth/size checks.
4. **Parse graph and directive metadata.** `@IN`, `@INLIST`, `@OUT`, `@INIT`,
   `@TRACE`, `@SEED`, `@GRAPH` and `@GRAPH` constants are parsed from the
   **expanded** script.
5. **Generate the Hayashi program.** `@IN` values, `@OUT` assignments, runtime
   directives (`@ASSERT`, `@SHOW`, `@STOP`, `@LOG`, ...) and graph stripping
   operate on the expanded result.
6. **Execute.** Hayashi runs the resulting program.

Consequences:

- A macro can declare ports, labels, defaults and types, and those declarations
  behave exactly like handwritten `@IN`/`@OUT` lines.
- A macro can emit an entire `@GRAPH` block, and graph metadata is parsed as if
  written inline.
- A macro can emit ordinary Hayashi statements such as `load`, `let`,
  `generate`, `ols`, `print`, etc.
- Macro-generated `@IN`/`@OUT` references follow the normal port rules.
- Graph export (`exportHayScript`) and debugging use the same expansion, so
  macros are not a separate execution path.

---

## Complete examples

### 1. Expression composition

```hay
@MACRO[square](x) {
  (($x) * ($x))
}

@MACRO[sumsq](a, b = 0) {
  @[square]($a) + @[square]($b)
}

let z = @[sumsq](3)          // ((3) * (3)) + ((0) * (0))
let w = @[sumsq](b = 5, a = 4)
```

Wrap expansion results in parentheses inside expression macros when precedence
matters. A macro body is inserted literally; the preprocessor does not add
parentheses for you.

### 2. Defaults, named arguments and delimited placeholders

```hay
@MACRO[describe](value, label = "value", unit = "") {
  "$label=${value}$unit"
}

let a = @[describe](42)                    // "value=42"
let b = @[describe](42, label = "answer")  // "answer=42"
let c = @[describe](42, unit = "ms")       // "value=42ms"
```

### 3. Statement macro declaring an output

```hay
@MACRO[emit_scaled](name, value, factor = 1) {
  @OUT[$name, 1, Number] = ($value) * ($factor)
}

@[emit_scaled](answer, 21, factor = 2)
```

This expands before port parsing, so the node exposes one output port labelled
`answer`.

### 4. Macro generating an `@GRAPH` block

```hay
@MACRO[plot_xy](label, data, xcol, ycol, title = "Plot") {
  @OUT[$label, 1, DataFrame] = $data
  @GRAPH($label) {
    aes(x = $xcol, y = $ycol)
    geom_point()
    labs(title = $title)
  }
}

@[plot_xy](fit, df, educ, lwage, title = "Wage and education")
```

After expansion the node contains `@OUT[fit, 1, DataFrame] = df` and
`@GRAPH(fit) { ... }`. The graph tab, inspection, and export behave exactly as
for a handwritten block. Target outputs must still satisfy the normal `@GRAPH`
rules (for example, the output must be a `DataFrame`).

### 5. A user-owned Quote Watch SQLite macro

This is the pattern that replaces a schema-aware engine built-in. The database
path, table names, columns and filtering policy live in the user's macro file,
not in Econograph.

`macros/prices.mhay`:

```hay
@MACRO[candles](db, ticker, start=2024-01-01, interval=1d) {
  load $db as prices, query="SELECT date(c.ts, 'unixepoch') AS date,
      c.open AS open, c.high AS high, c.low AS low,
      c.close AS close, COALESCE(c.adj_close, c.close) AS adj_close,
      c.volume AS volume
    FROM candles c JOIN tickers t ON t.id = c.ticker_id
    WHERE t.symbol = '$ticker' AND c.interval = '$interval'
      AND date(c.ts, 'unixepoch') >= '$start'
    ORDER BY c.ts"
}
```

Node script in a project located at `/home/me/projects`:

```hay
@LOAD_MACRO("macros/prices.mhay")

@[candles]("/home/me/.config/quotewatch/quotewatch.db", AAPL,
           start=2024-01-01, interval=1d)

@OUT[prices, 1, DataFrame] = prices

@GRAPH(prices) {
  aes(x = date, y = close)
  geom_line(color = "#4e79a7")
  labs(title = "AAPL close", x = "Date", y = "Price")
}
```

Notes:

- `db` is passed as a quoted string at the call site, so the body uses `$db`
  without adding quotes.
- `ticker` is passed bare (`AAPL`), and the body supplies SQL single quotes:
  `'$ticker'`.
- `start` and `interval` defaults are bare text because the body already wraps
  them in single quotes inside the SQL string.
- The macro emits an ordinary Hayashi `load`, not an engine directive. The
  resulting `prices` DataFrame is then published and plotted normally.

The repository ships a ready-to-use library implementing these patterns at
`examples/macros/quotewatch.mhay`: `@[qw_db]` (path), `@[qw_ohlcv]`,
`@[qw_close]`, `@[qw_compare]`, `@[qw_watchlist]` and `@[qw_query]`. Adjust the
path in `@[qw_db]` once, or pass `db="/another/path/quotewatch.db"` when
calling any of them.

### 6. Composing load macros

```hay
// macros/market.mhay
@LOAD_MACRO("prices.mhay")

@MACRO[latest_close](db, ticker) {
  @[candles]($db, $ticker, start=2024-01-01, interval=1d)
  let latest = keep(prices, date, close)
}

// node
@LOAD_MACRO("macros/market.mhay")
@[latest_close]("prices.db", MSFT)
```

A macro body can contain multiple statements; they are inserted as a block of
text at the invocation point.

---

## Macros versus Hayashi functions

| Need | Use |
| --- | --- |
| Compute a reusable value (`square(5)`, `ols(...)`) | Hayashi `fn` / closures |
| Generate statements or directives (`@OUT`, `@GRAPH`, `load`) | `@MACRO` |
| Build code from syntax-like parameters (`xcol`, `title`, paths) | `@MACRO` |
| Wrap another macro or load macro | `@MACRO` + `@[other](...)` |
| Share runtime data between nodes | Graph ports (`@OUT` / `@IN`) |

Textual macros do not replace Hayashi functions; they fill the gap for
syntax-level and statement-level reuse.

---

## Guarantees, limits and pitfalls

### Textual semantics

- **No hygiene.** Macro bodies can capture or collide with names at the call
  site, exactly like textual substitution. Prefer clear local names and pass
  data through parameters.
- **Possible repeated evaluation.** If a parameter appears more than once in
  the body, an argument expression is duplicated in the expanded code and may
  be evaluated more than once. Bind it to a local variable first if it is
  expensive or has side effects.
- **No automatic parenthesization.** Add parentheses in expression macros where
  operator precedence would otherwise change meaning.
- **Quoting is your responsibility.** Arguments include their quote characters.
  Do not quote both in the call and in the body unless you intentionally want
  literal quotes in the final text.
- **Splitting rules are simple.** Arguments split on top-level commas, honoring
  `(...)`, `[...]` and double-quoted strings. Commas inside other constructs may
  need to be wrapped in parentheses/brackets or built with a macro parameter.
- **Trailing/empty arguments are errors.** `@[m](1,)`, `@[m](,2)` and
  `@[m](1, , 3)` fail with an empty-argument error.
- **Whitespace is mostly literal.** The body is trimmed only at its ends;
  internal newlines and indentation remain. Indentation at the invocation site
  is not automatically applied to every body line.

### Recognition boundaries

- `@MACRO` and `@LOAD_MACRO` are recognized in code, not inside double-quoted
  strings, `#`/`//` line comments or `/* ... */` block comments.
- `@[name]` calls are recognized in code, not inside strings or comments.
- `$name` / `${name}` substitution applies to the whole body, including strings
  and comments.
- Macros are collected once before expansion. A macro cannot define another
  macro at expansion time.
- `@LOAD_MACRO` is honored at script top level and inside macro files, not
  inside macro bodies.

### Limits and rejection

| Limit | Behavior |
| --- | --- |
| Recursive macro call | Error with chain, e.g. `macro recursion: a -> b -> a` |
| More than 32 nested macro calls | Error `macro expansion too deep` |
| Substituted body or total expansion over 1,000,000 bytes | Error `... expansion exceeds 1 MB` |
| More than 16 nested `@LOAD_MACRO` files | Error `macro include depth exceeded` |
| Unknown macro name | Error `unknown macro '@[name]'` |
| Duplicate macro definition | Error `macro 'name' is already defined` |

### Diagnostics and execution

Expansion errors are reported with a location (`line N` in the script, or
`file:line N` in a loaded macro file). The node records the error (prefixed
`macro:`), and the expanded program contains an assertion at the failure site
so a run stops with the message instead of executing malformed code.

Definition/load removal preserves newline counts, so ordinary script line
numbers remain usable before expansion. Invocation expansion inserts the
substituted body text, so line numbers after a multi-line invocation can
shift. Code generated by a multi-line macro body carries the body's own line
structure; diagnostics inside nested macros may therefore mention lines of the
macro body rather than the original call site.

### Trust

Macro files are code-generation inputs. `@LOAD_MACRO` can read any local file
readable by the application and its expansion can emit any Hayashi statement.
Only load macro files you trust, and review shared macro libraries like any
other executable script.

---

## Error reference

The table lists the stable message fragments; actual errors also include a
location and, for call failures, the macro name.

| Message fragment | Cause | Fix |
| --- | --- | --- |
| `@MACRO expects [name]` | Missing `[name]` after `@MACRO` | Use `@MACRO[my_name](...) { ... }` |
| `@MACRO name '...' is invalid` | Non-identifier name | Use letters, digits and `_`, starting with a letter or `_` |
| `@MACRO parameter list is not closed` | Missing `)` | Balance the parameter list |
| `invalid parameter name '...'` | Bad parameter identifier | Rename the parameter |
| `parameter '...' is repeated` | Same parameter declared twice | Keep each parameter once |
| `parameter '...' has an empty default` | `name=` with no default | Supply default text or remove `=` |
| `must be followed by a { ... } body` | Missing body | Add `{ ... }` after the signature |
| `body is not closed` | Missing `}` | Balance braces (strings/comments are ignored) |
| `macro '...' is already defined` | Duplicate name across script/files | Use unique names or remove one definition |
| `@LOAD_MACRO expects ("path")` | Missing `(` | Add a quoted path argument |
| `@LOAD_MACRO is not closed` | Missing `)` | Balance the directive |
| `expected at least one macro file path` | Empty `@LOAD_MACRO()` | Provide at least one path |
| `empty macro file path` | Empty path argument | Provide a path string |
| `macro file '...' must use the .mhay extension` | Path does not end in `.mhay` | Rename the macro library to `.mhay` |
| `cannot open macro file '...'` | Missing/unreadable file | Check the path and project-relative resolution |
| `unexpected content in macro file` | Non-definition code in a macro file | Keep only comments, `@MACRO`, nested `@LOAD_MACRO` |
| `macro include depth exceeded` | More than 16 nested loads | Flatten the include chain |
| `macro call '@[...]' is not closed` | Missing `)` on a call with arguments | Balance the call |
| `unknown macro '@[...]'` | Call has no matching definition | Define the macro in the script or in a file loaded by `@LOAD_MACRO` |
| `macro recursion: a -> b -> a` | Direct or mutual recursion | Break the cycle; macros expand statically, not at runtime |
| `macro expansion too deep` | Nested call depth over 32 | Simplify/compose fewer layers |
| `... expansion exceeds 1 MB` | Generated code too large | Reduce generated text or split work |
| `macro '...': empty argument` | Empty argument or trailing comma | Remove empty arguments |
| `macro '...': unknown parameter '...'` | Named argument not in signature | Match a declared parameter name |
| `macro '...': parameter '...' has no value` | `name=` with nothing after it | Supply a value |
| `macro '...': parameter '...' is given twice` | Positional/named duplicate | Pass the parameter once |
| `macro '...': too many arguments` | More positional args than parameters | Remove extras or add parameters |
| `macro '...': missing argument '...'` | Required parameter not supplied and has no default | Supply it or give a default |

`line N` is an approximation in generated code; see "Diagnostics and
execution" above.

---

## Editor support

Both the Econograph script editor and the Hayashi Studio editor highlight:

- `@MACRO` and `@LOAD_MACRO` keywords;
- `@[name]` macro calls/definitions.

Quoted hex color strings still receive inline color swatches, including inside
macro bodies.

---

## Design notes

- **No schema in the engine.** The preprocessor only expands text. It does not
  know about SQLite, Quote Watch, filenames or data schemas.
- **No hidden runtime.** A macro cannot execute code at expansion time; it only
  emits Hayashi text. The resulting script is what runs, exports and debugs.
- **No accidental execution.** `@LOAD_MACRO` parses definitions only; stray
  executable content in a macro library is an error.
- **Explicit syntax.** User macros use `@[...]` instead of overloading
  `@NAME(...)`, so they cannot collide with built-in directives.
- **Predictable failure.** Recursion, cycles, oversized expansions and missing
  files are reported as errors; they never hang the engine.

See also:

- [Econograph README](README.md) — directives, `@GRAPH` and the rest of the
  scripting language;
- `manual/econograph-manual.tex` — the complete Econograph manual.
