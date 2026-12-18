# Hayashi scope and architectural boundaries

Planning note — status: **direction agreed, implementation pending**.

This document records the architectural direction discussed for Hayashi,
Econograph and QNEsto. It is a reference for future planning, not a record of
completed changes.

## Core decision

Hayashi should follow the Unix philosophy: **do one task and do it well**.

Its task is **econometric computation**. Graphics, visual DSLs, report
rendering, workspace UI and orchestration belong outside the Hayashi core.

The R ecosystem is a useful warning and counterexample. R became a platform
where estimation, plotting, reporting, GUIs and visual DSLs all live in the
same runtime. That gives short-term convenience but increases coupling,
maintenance surface and conceptual overlap. Hayashi should not follow that
path.

## Responsibility boundary

| Layer | Owns | Does not own |
| --- | --- | --- |
| **Hayashi runtime** | Language, tabular data, transformations, statistics/econometrics, models, numeric diagnostics, data I/O formats (CSV, SQLite, Parquet, JSON, ...) | Plot rendering, themes, axes/legends, GUI panels, workspace/state, visual DSLs, report presentation |
| **Econograph** | `@GRAPH` metadata/DSL, graph specs and views, inspection, graph/DataFrame panels, `@MACRO` expansion, macro libraries (`.mhay`) | Core econometric estimation and the Hayashi language runtime |
| **ggnative / plot backends** | 2D rendering, faceting, scales, themes, legends, vector/raster export | Econometric computation, project/workspace state |
| **QNEsto shell** | Window, center splits, open tabs, Console/Sidebar visibility, menus, workspace persistence, plugin lifecycle | Econometric models, plots, plugin-specific data policy |
| **User macro libraries** | Project/data-source conventions (paths, SQL, schemas, reusable code generation) | Hard-coded knowledge inside the Econograph engine |

### In the Hayashi core

- language, parser and runtime;
- DataFrames and data manipulation;
- econometric estimators and post-estimation diagnostics;
- numeric/statistical computation;
- data loading/saving in interchange formats, including SQLite queries;
- structured outputs (DataFrames, models, series, matrices, diagnostics).

### Outside the Hayashi core

- native plotting commands and plot themes;
- graphical composition/DSL inside Hayashi scripts;
- report presentation (HTML/LaTeX-oriented formatting, dashboards);
- GUI/workspace panels and inspection UI;
- orchestration of tabs, splits, Console and Sidebar;
- project-specific schema shortcuts.

Presentation layers consume structured output from Hayashi. Hayashi emits data
and results; Econograph/ggnative or another external tool renders them.

## Existing architecture already aligned with this boundary

- **`@GRAPH` is studio metadata**, parsed by Econograph and stripped before
  Hayashi runs. The graph block never becomes part of the Hayashi runtime.
- **User macros (`@MACRO` / `@LOAD_MACRO`) are a preprocessor owned by
  Econograph.** They expand to ordinary Hayashi and directives before parsing.
  The extension uses `.mhay` files and keeps data-source policy in user code.
- **ggnative is a rendering backend**, not part of the econometric engine.
- **Workspace persistence belongs to the QNEsto shell.** It stores layout and
  tab state through explicit plugin factories; it is not a Hayashi concern.
- **Plugin decoupling** remains mandatory: plugins never call each other;
  communication goes through the bus and shell surfaces. User macro libraries
  are a data/code-generation contract, not a cross-plugin call.

## Policy for out-of-scope Hayashi features

The direction is to treat features outside econometric computation as
obsolete and no longer maintained. The transition should be explicit and
clean:

1. **Freeze** out-of-scope features: no new functionality, no new examples, no
   further design work in the Hayashi core.
2. **Declare the boundary in documentation** so users know what belongs to
   Hayashi and what belongs to Econograph/ggnative/external tools.
3. **Mark them deprecated** with user-visible warnings where appropriate and
   remove them from examples and first-line docs.
4. **Remove them from the core in a later version**, with release notes and a
   migration path.
5. **Do not replace them with another in-core DSL.** For example, removing
   plotting from Hayashi must not create a new “Hayashi plot” layer inside
   Hayashi; plotting is delegated to the external presentation layer.

Avoid leaving deprecated features half-maintained forever: a permanently
ambiguous boundary is worse than a clear removal.

## Risks and guardrails

- **Do not over-shrink the core.** Data I/O, tabular operations, model
  diagnostics and structured outputs are part of econometric work and stay in
  Hayashi.
- **Keep an end-to-end path.** Econograph/ggnative must be able to consume
  Hayashi outputs for visualization and inspection; removing presentation from
  Hayashi should not leave users without a workflow.
- **Presentation is a consumer, not a privilege.** External tools and plugins
  may generate graphs/tables from Hayashi output; that is compatible with the
  Unix boundary.
- **No deceptive sugar.** Do not add engine built-ins that hide schema or
  policy behind a special directive (the rejected `@QWLOAD` experiment is the
  precedent). Prefer explicit generic mechanisms such as user macros.
- **Tests and docs are part of the contract.** New core features need
  headless tests; features in the presentation/orchestration layers belong to
  their own plugins and test suites.

## Related decisions already made

- **Macros are textual and explicit.** They are a code-generation layer, not a
  new Hayashi runtime feature. They can generate directives, `@GRAPH` blocks
  and Hayashi code, and macros can call macros.
- **Macro libraries require `.mhay`** and are loaded with `@LOAD_MACRO`.
- **Plot threshold coloring** etc. belong to ggnative/Econograph, not Hayashi.
- **Workspace persistence** currently stores one global snapshot for the
  application (`workspace/state`) and restores all open tabs/areas together.
  Per-project workspaces are deferred until the application is more mature and
  will be handled through **Preferences**.
- **QNEsto shell layout** channels (`app.console`, `app.variables`) are owned
  by the shell and are not Hayashi state.

## Follow-up checklist

- [ ] Inventory Hayashi features that fall outside the boundary and classify
      each as keep / move to an external layer / deprecate.
- [ ] Update Hayashi documentation with an explicit “in scope / out of scope”
      section.
- [ ] Add deprecation notices to out-of-scope APIs and remove them from
      examples.
- [ ] Plan the removal release and migration notes.
- [ ] Verify Econograph and ggnative cover the presentation use cases that
      remain.
- [ ] Revisit per-project workspace state in QNEsto Preferences later.
