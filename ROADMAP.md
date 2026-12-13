# QNesto Graphics Roadmap — ggplot2-Style Milestone

This document defines what “ggplot2-style” means for QNesto/ggnative as a
project milestone, what is already done, and the objective criteria for the
next milestones. It is a living document: update the status column whenever a
feature lands.

The goal is **not** to clone R or ggplot2. The grammar is inspired by ggplot2,
but the surface is the QNesto Haystack DSL and the renderer is an original C++
implementation. See `haylang-studio/econograph/README.md` for the user-facing
reference.

## Status vocabulary

| Status | Meaning |
| --- | --- |
| **Done** | Implemented, documented, covered by parser + render probes, and visually validated. |
| **Partial** | Works for the common case but misses options, semantics or edge cases listed in the gap column. |
| **Missing** | Not implemented. |
| **Out of scope** | Deliberately not planned for the current milestone. |

## Definition of done for a feature

A feature is only “Done” when all of these are true:

1. The parser accepts the canonical syntax and rejects invalid usage.
2. Data preparation and stat computation produce the documented result.
3. The renderer draws it with the documented aesthetics and parameters.
4. A probe covers parsing and rendering (non-null image; differs from a
   meaningful baseline where applicable).
5. A gallery example exists under `haylang-studio/econograph/examples/` with
   its expected output sidecar.
6. `haylang-studio/econograph/README.md` documents it.
7. The maintainer has visually validated the render (screenshots are not used
   as automated validation).
8. `make` (core), the debug build, `haylang-studio/build.sh`,
   `--check-plugins` and `econograph/tests/run.sh` are green.
9. Output is deterministic for the same spec, data and size.

## Milestones

### M1 — ggplot2-style core (reached)

A user can build the common analytical chart without leaving the grammar:

- Tier A geoms, core stats, continuous/discrete/date scales, facets, themes,
  legends, cartesian/flip/fixed/polar coordinates and vector export.
- Per-layer aesthetics, `inherit.aes`, independent `stat_*`/`position_*`
  calls, `after_stat` for the computed defaults and `guides()`.
- A gallery with more than 70 runnable examples and probes covering the
  renderer.

Acceptance: **all Tier A items are Done**, the gates above pass, and the
maintainer accepts the gallery.

### M2 — ggplot2-complete subset (reached)

Close the semantic gaps that still surprise a ggplot2 user:

- Full stat pipeline: stats emit derived columns, `after_stat(name)` and
  `stage()` consume them, not only the hardcoded count/density/prop defaults.
- Complete scale/guide semantics for the supported aesthetics, including
  `guide` per scale, date breaks/labels and extension scales/guides.
- Tier B geoms that are useful without a spatial ecosystem.
- Remaining facet and theme options.
- Objective performance and determinism budgets.

Acceptance: **≥95% of the M2 matrix is Done**; every Partial item has an
explicit owner/decision or moves to Out of scope.

### M3 — ecosystem parity (optional)

- Spatial (`geom_sf`/`coord_sf`), text-repel, contour surfaces, extension
  themes/annotations, accessibility and large-data performance.
- Annotation and theme extension points in the public plot SDK.

## Objective scorecard

| Area | Status | Target | Main gaps |
| --- | --- | --- | --- |
| Grammar and data mapping | **Done** | M1 | Tidy evaluation/quasiquotation is intentionally out of scope. |
| Per-layer aesthetics | **Done** | M1 | `angle`/`radius` remain global-only. |
| Positions | **Done** | M1 | `position_nudge`; stack vjust applies to labels, not bar geometry. |
| Tier A geoms | **Done** (39 geoms + `annotate`) | M1 | — |
| Tier B geoms | **Done** (7/7) | M2 | Projected polygon data only; no CRS or sf file parser. |
| Stats | **Done** for the supported set | M2 | Built-in and extension `after_stat` rows are wired; shape/linetype output semantics remain. |
| Scales | **Done** | M2 | Extension breaks/labels, discrete order, dates, identity and manual/binned size/alpha/linewidth; manual numeric legends are omitted. |
| Guides | **Done** | M2 | axis/bins/coloursteps, direction, justification, margins and custom guides; separate legend boxes are out of scope. |
| Themes | **Done** | M2 | `rel`/`unit`, `theme_set`, per-side strips, explicit unknown-key errors. |
| Facets | **Done** | M2 | Labeller functions are out of scope for the DSL; parsed/wrapped/explicit labels cover the common cases. |
| Coordinates | **Done** | M2 | Cartesian/flip/fixed/polar, `coord_sf` and post-stat `coord_trans`; curved coordinates are out of scope. |
| Extension SDK | **Done** | M2 | Geoms, stats, transforms, palettes, scales, guides, themes, annotations and capability discovery. |
| Interaction | **Done** | Beyond M2 | Zoom/pan/reset, hover, brushing, focus, copy/export, selection output, key-based linking, facet hit testing and same-output view sync. |
| Accessibility | **Partial** | Beyond M2 | Okabe-Ito palette, alt text in exports, accessible names and keyboard navigation done; screen-reader summaries and high-contrast themes remain. |
| Output and quality | **Done** | M2 | PNG/SVG/PDF determinism, performance and RSS ceilings are enforced. |

## Feature matrices

### Geoms

Tier A — required for M1:

- [x] `geom_point`, `geom_jitter`
- [x] `geom_line`, `geom_path`, `geom_step`, `geom_smooth`
- [x] `geom_bar`, `geom_col`, `geom_area`, `geom_ribbon`
- [x] `geom_errorbar`, `geom_errorbarh`, `geom_linerange`, `geom_pointrange`
- [x] `geom_boxplot`, `geom_violin`, `geom_dotplot`, `geom_crossbar`
- [x] `geom_histogram`, `geom_freqpoly`, `geom_density`, `geom_ecdf`
- [x] `geom_text`, `geom_label`
- [x] `geom_tile`, `geom_rect`, `geom_bin2d`, `geom_hex`
- [x] `geom_density_2d`, `geom_density_2d_filled`
- [x] `geom_segment`, `geom_curve`, `geom_spoke`
- [x] `geom_abline`, `geom_hline`, `geom_vline`
- [x] `geom_rug`, `geom_summary`, `geom_quantile`
- [x] `annotate()` for text/label/point/rect/segment/curve

Tier B — planned for M2:

- [x] `geom_contour` / `stat_contour`
- [x] `geom_polygon`
- [x] `geom_map`
- [x] `geom_sf`
- [x] `geom_text_repel`
- [x] `geom_crossbar`
- [x] `geom_dotplot`
- [x] `geom_quantile`
- [x] `geom_raster`
- [x] `geom_count`
- [x] `geom_blank`
- [x] `geom_qq` / `geom_qq_line`
- [x] `geom_label_repel`
- [x] `geom_contour_filled`
- [x] `annotation_logticks`

Tier C — extension geoms are Done through the plot SDK; additional geoms are
demand-driven.

### Stats

- [x] `stat_identity`, `stat_count`, `stat_bin`
- [x] `stat_summary`, `stat_summary_bin`, `stat_sum`, `stat_smooth`
- [x] `stat_ecdf`, `stat_density`, `stat_density_2d`, `stat_density_2d_filled`
- [x] `stat_boxplot`, `stat_ydensity`, `stat_ellipse`, `stat_quantile`
- [x] `stat_bin2d`, `stat_binhex`
- [x] `stage()` and computed `after_stat` terms for count/density/prop/ecdf
- [x] Arbitrary stat output columns via `StatExtension::column()` and
      `after_stat(name)` (x/y/color/size/alpha/linewidth/label)
- [x] `stat_function` (named functions, a/b/c scaling)
- [x] `stat_contour`
- [x] `stat_summary_2d`, `stat_summary_hex`
- [x] `stat_unique`
- [x] `stat_qq` / `stat_qq_line`
- [x] `stat_sum` as overplot counts
- [x] Computed-column pipeline for built-in stats and extension columns
- [x] Numeric `after_stat` mapping for shape and linetype

### Scales

Status per aesthetic/type. “Core” means M1 scope.

| Aesthetic | Continuous | Discrete | Manual | Binned | Date/Time |
| --- | --- | --- | --- | --- | --- |
| x/y | Done | Done | — | Done | Done |
| color/fill | Done (gradient/2/n/viridis) | Done | Done | Done | — |
| size | Done (`scale_size_area`) | — | Missing | Missing | — |
| alpha | Done | — | Missing | Missing | — |
| shape | — | Done | Done | Missing | — |
| linetype | — | Done | Done | Missing | — |
| linewidth | Done | — | Missing | Missing | — |

Transform matrix:

- [x] `log10`, `log2`, `ln`, `sqrt`, `exp`, `reciprocal`
- [x] `reverse`, date, datetime/timezone, time-of-day, binned axes
- [x] `oob = keep/censor/squish`, `expand`
- [x] Plugin transforms (example: `asinh`)
- [x] Plugin continuous axis breaks/labels (example: `percent`)
- [x] Plugin discrete order/labels (example: `ocean_order`)
- [x] Scale extensions (breaks/labels/order) for every supported aesthetic
- [x] Custom guide ownership inside a scale extension
- [x] `date_breaks` / `date_labels`
- [x] `guide` per scale
- [x] `scale_*_identity` for size, alpha and linewidth

### Guides

- [x] `guides(<aes> = "none")`, `guide_legend`, `guide_colorbar`
- [x] Titles, `ncol`/`nrow`, `reverse`, `key_glyph`, `override.aes`
- [x] `show.legend`, legend order/spacing, inside-panel position
- [x] `guide_axis` angle and hidden axes
- [x] `guide_axis` `n.dodge` / `check.overlap`
- [x] `guide_coloursteps` / `guide_colorsteps`
- [x] `guide_bins` interval labels
- [x] `legend.margin` and diamond/triangle key glyphs
- [x] `legend.direction` and `legend.justification`
- [x] `legend.box` accepted; all aesthetics share one legend box (separate boxes out of scope)

### Themes

- [x] Base themes: minimal/classic/dark/gray/light/void
- [x] Panel/plot backgrounds, major grid, panel border, axis line/ticks
- [x] Axis text/title size, colour, angle, face
- [x] Plot title/subtitle/caption, legend title, strip background/text
- [x] Legend background/key size, panel spacing
- [x] `theme_set`, `complete =` and per-side strip elements
- [x] `plot.margin`
- [x] Minor grid rendering
- [x] Per-axis `panel.grid.major.x/y` overrides
- [x] `rel()` for theme text sizes
- [x] `unit()` equivalents
- [x] Relative line widths
- [x] `strip.position` top/bottom/left
- [x] Right-side strips (`strip.position = "right"`)
- [x] Per-side strip elements
- [x] Complete `element_*` allowlist with explicit unknown-key errors

### Facets

- [x] `facet_wrap`, `facet_grid`, positional/named/formula forms
- [x] Multi-variable facets (`~ a + b`, `a + b ~ c`)
- [x] `label_value`, `label_both`, `label_parsed`, `label_wrap`
- [x] `scales = fixed/free/free_x/free_y`, `ncol`/`nrow`
- [x] Panel spacing, strips
- [x] `drop = false` and `switch = "x"/"y"` for wrap/grid
- [x] `facet_null`
- [x] `space = "free"/"free_x"/"free_y"` (range-proportional panel sizes)
- [x] `as.table`
- [x] `label_parsed` subset, `label_wrap` and explicit `labels = [...]`
- [ ] Arbitrary labeller functions (the DSL has no function values)

### Interaction

- [x] `PlotViewInterface` ranges for zoom/pan
- [x] Wheel zoom around the cursor and drag pan
- [x] Double-click reset and current-view export
- [x] `PlotHitTestInterface` nearest-point hover tooltip
- [x] Rectangle brushing with selection highlight
- [x] Copy/export selected rows from the context menu
- [x] Marker sizes follow the zoom factor
- [x] Okabe-Ito default palette and named palette
- [x] `labs(alt = ...)` metadata in SVG/PNG/PDF
- [x] Keyboard zoom/pan/reset and accessible plot names
- [x] Manual numeric legends from scale labels
- [x] Selection highlight with focus dimming
- [x] Selection as a node output port (`selection`)
- [x] Selection sync across live views of the same output
- [x] Key-based linking across datasets (shared column)
- [x] Facet-panel hit testing
- [x] Zoom/pan sync between live views of the same output
- [ ] Zoom/pan inside facet panels

### Coordinates

- [x] `coord_cartesian`, `coord_fixed`/`coord_equal`, `coord_flip`
- [x] `coord_polar`, `coord_radial` (end angle, inner radius, grid, arcs)
- [x] `coord_trans` through the scale transform pipeline
- [x] Exact post-stat `coord_trans` semantics
- [ ] `coord_curved` equivalents (not part of ggplot2 core; out of scope)
- [x] `coord_sf` (fixed aspect; no CRS transform)

### Extension SDK

- [x] `GeomExtension`, `StatExtension`, `TransformExtension`,
      `PaletteExtension`
- [x] `PlotExtensionInterface`, `PlotExtensionAware`, shell-owned registry
- [x] Unknown `geom_<id>`/`stat_<id>` accepted by the grammar
- [x] Daemon, shell and probe registration
- [x] Demo plugin (`plot_ext_demo`)
- [x] `ScaleExtension` for breaks, labels and discrete order
- [x] Custom guide drawing/ownership in a scale extension
- [x] Full guide hook (`paintsGuide`/`paintGuide`)
- [x] Theme and annotation extension points
- [x] Capability discovery for the UI

### Output and quality gates

- [x] Repeat the same PNG render and compare bytes.
- [x] Repeat the same SVG render and compare bytes.
- [x] Repeat the same PDF render and compare bytes.
- [x] 10k-point scatter performance budget.
- [x] 100k-row bin2d performance budget.
- [x] RSS ceiling for both workloads.

### Grammar and data semantics

- [x] Per-layer `aes`, ranges and style mappings; `inherit.aes = false`
- [x] `after_stat(count/density/prop/ecdf)` and `stage()` for built-in stats
- [x] `stat()`/`..name..` aliases
- [x] `stat_*` and `position_*` as first-class calls
- [x] `na.rm` accepted; missing/non-finite rows are dropped
- [x] `oob` and `expand`
- [x] Computed `fill` after_stat for histogram bars
- [x] `stage()`
- [ ] Quasiquotation, `vars()` and expression aesthetics (Out of scope for the
      Haystack DSL)
- [ ] Tidy-evaluation compatibility (Out of scope)

## Objective budgets for M2

The determinism and performance items are enforced by `tests/run.sh`; the
memory item remains a target:

1. **Determinism:** the same spec, data and size produces byte-identical
   PNG, SVG and PDF output across runs. PDF metadata is normalised and the
   font-resource order is stabilised.
2. **Performance:** a 10k-point scatter and a 100k-row bin2d render under the
   headless time ceilings (15s/30s by default, overridable with
   `QNESTO_PERF_SCATTER_MS` and `QNESTO_PERF_BIN2D_MS`).
3. **Memory:** the same runs stay under the RSS ceiling (1GB by default,
   overridable with `QNESTO_PERF_RSS_MB`).
4. **Errors:** unsupported syntax names the construct, the layer and the
   accepted alternatives; no silent ignore except documented theme keys.
5. **Documentation:** every Done item appears in the README reference and has
   a gallery example.

## Non-goals

- Cloning R syntax, tidy evaluation or the R graphics device stack.
- Pixel-identical output to ggplot2; visual intent and semantics are the
  target.
- A full spatial stack (`sf`, map data, projections) before M3.
- Loading arbitrary C++ extensions in the wasm build; wasm uses static
  registration.

## Remaining work (out of scope)

1. Arbitrary labeller functions and tidy evaluation: the Haystack DSL has no
   function values, so parsed/wrapped/explicit labels are the supported path.
2. `coord_curved`: not part of the ggplot2 core; cartesian, flip, fixed,
   polar/radial, `coord_sf` and post-stat `coord_trans` cover the core.
3. Separate legend boxes (`legend.box`): every aesthetic shares one legend
   box by design.
4. Manual numeric legends (size/alpha/linewidth): the values render but their
   discrete legend keys are not drawn yet.
5. `geom_sf` CRS transforms and sf file parsing: spatial layers consume
   already-projected x/y/group data.
