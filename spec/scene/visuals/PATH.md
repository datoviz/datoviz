# Visual Family: `path`

This document defines the per-item data contract, parameter schema, and behavioral rules for the
`path` visual family.

It refines `../semantics/VISUAL_FAMILIES.md`, `../semantics/VISUAL_FAMILY_RULES.md`, `../pipeline/ATTRIBUTE_SOURCES.md`, and
`../semantics/VISUAL_CONTRACT.md`.

Shared attribute and behavioral definitions are in `SHARED_ATTRIBUTES.md`.
Durable family-level decisions should live here. `IMPLEMENTATION_DECISIONS.md` records the landed
first-slice history when useful, but this document is authoritative for `path` semantics.


## Current Implementation Status

Status on 2026-05-21: the active v0.4 runtime implements both the earlier line-strip path and the
path-native stroked path slice.

The implemented path supports:

1. retained `path` visual construction via `dvz_path()`;
2. dense `position` and `color` attributes;
3. primitive line-strip rendering when `stroke_width_px` is absent;
4. optional dense per-point `stroke_width_px` in screen pixels;
5. `dvz_path_set_subpaths()` for explicit open subpath lengths in the stroked path lane;
6. `dvz_path_set_caps()` and `dvz_path_set_join()` with round caps/joins by default and a default
   miter limit of `4.0`;
7. repeated first/last points in a stroked subpath are treated as a closed-ring sentinel for
   adjacency and cap suppression, which is the current polygon-stroke path;
8. stroked lowering through path-native adjacency resources carrying previous/current/next
   positions, color, internal `line_width`, per-vertex role/subpath flags, cumulative distance, and
   indices when `stroke_width_px` is present;
9. GLSL/Vulkan frame-plan and DRP2 emission through the `scene.path` stroke pipeline for stroked
   paths, while `segment` remains the independent endpoint-pair stroke pipeline;
10. GPU-backed item picking for stroked paths.

Retained positions and styles preserve every authored row. Stroked lowering omits exact zero-length edges and uses distinct neighbors for joins; an all-identical subpath retains one degenerate stroke. Coincident open endpoints use the original first/last styles, while interior nonzero edges use their authored endpoint styles. GPU query IDs keep the original edge numbering across omitted edges.

Round, miter and bevel joins preserve segment bodies and bounded join pieces. Ordinary adjacent joins apply authored alpha once, so straight-line subdivision does not accumulate opacity. Frustum clipping may remove a join piece without disabling ownership of overlapping visible bodies. Color and query coverage share the projected geometry and linear screen-space interpolation. Alpha-mode changes preserve family-owned cap, join and miter parameters.

Sharp turns beside short segments can retain layered inner overlap to avoid dropping valid coverage; translucent strokes can be darker there. Nonadjacent self-intersections and numerically unresolved reversals also retain layered overlap. Near-reversal classification depends on projected segment length and coordinate magnitude, so there is no universal angular accuracy guarantee. At a discontinuous width change, the wider half of a join can end with a sharp edge at the bisector.

`stroke_width_px` is the public attribute name. The current retained storage and shader width input
still use the historical internal name `line_width`.

Current limitations:

1. thin line-strip paths do not yet consume explicit subpath lengths;
2. a first-class closed-path API, path/span identity picking, SVG parsing, filled
   paths/polygons, data-space stroke width, analytic curve tessellation helpers, and WGSL lowering
   are deferred.

Screen-space dashes on the stroked lane are implemented; see [Dashes](#dashes).

The following sections describe the target path contract. Closed subpaths, filled
paths/polygons, SVG parsing, path/span picking, data-space stroke width, and fuller backend parity are
planned capabilities unless explicitly marked as implemented above.


## Semantic Purpose

`path` renders connected polylines, each defined as an ordered sequence of vertices.

The primary semantic unit is one path (one connected sequence), not a single segment.
For independent unconnected segments with per-segment styling, use `segment`.

Typical uses: signal traces, time series, contour lines, trajectories, graph edges with bends,
scientific line plots.


## Analytic Curve Lowering

`path` remains a polyline/span visual. Analytic curves such as Bezier, Catmull-Rom, or B-spline
inputs are prepared by CPU-side geometry utilities, which tessellate control data into ordinary
path vertices before upload.

The intended user workflow is:

1. call a `dvz_tessellate_*` geometry helper to produce F64 polyline vertices;
2. downcast or upload through the normal scene path as the `"position"` attribute;
3. set `"color"`, `"stroke_width_px"`, caps, joins, and subpath lengths on `dvz_path()`.

This keeps curve rendering on the same `path` frame-plan, DRP2, picking, styling, and backend
adaptation path as authored polylines. Datoviz should not add a separate `curve` visual for the
v0.4 baseline.

Curves that require a physical radius, surface normals, corrected tube depth, material/SSAO
participation, ribbons, or tube-specific rendering modes should use the future `tube` family rather
than extending `path` beyond screen-space strokes.


## Item and Span Model

`path` is a **span-structured visual**: each logical span is one path (a connected sequence of
vertices). The vertices within a path form the rendering primitive, not individual points.

This maps to a `GroupedItemTable`: spans are paths, items are vertices within each path.
The user provides:
- a flat array of vertex positions (across all paths, concatenated),
- a path count and per-path vertex count via `dvz_path_set_subpaths()`.

`PER_ITEM` attribute sources are indexed by vertex.
`PER_SPAN` attribute sources are indexed by path.

The target picking model returns the path (span) index as item identity, not the vertex index.


## Per-Item (Per-Vertex) Attributes

Each entry in the flat vertex arrays corresponds to one vertex.

### `position`

| Property | Value |
|---|---|
| Type | `vec3`, `(x, y, z)` in visual space |
| Accepted sources | `PER_ITEM` only |
| Typical mutability | `dynamic` or `streaming` |


### `color`

Standard — see `SHARED_ATTRIBUTES.md`. Per-vertex color produces a gradient along the path.
Accepted sources: `CONSTANT`, `PER_ITEM`, `PER_SPAN`, `PER_GROUP`.

`PER_SPAN` means one color per path (all vertices of a path share the same color).
`PER_ITEM` means one color per vertex, enabling along-path gradients.
`CONSTANT` means one color for all vertices of all paths.


### `stroke_width_px`

Standard — see `SHARED_ATTRIBUTES.md`.
Accepted sources: `CONSTANT`, `PER_ITEM` in the active descriptor. `PER_SPAN` is a target
capability.

Per-point stroke width enables tapered paths. The active first slice averages neighbouring endpoint
widths when lowering each path edge to the segment stroke pipeline.


## Visual-Wide Parameters

### `cap_start` and `cap_end`

| Property | Value |
|---|---|
| Type | enum — same cap type list as `segment` |
| Default | `round` for both in the target contract |
| Mutability | `dynamic` |

Cap styles applied to the start and end of each open path independently.
Ignored for closed paths.

Status on 2026-05-21: path-specific cap parameters are implemented for open stroked paths in the
GLSL/Vulkan path pipeline.

The cap and join vocabulary below is the focused home for the useful path enum sketch from the
retired broad scene API draft. Arrow-style caps may be added here when the `path` or `segment`
families grow rendered caps.

| Cap | Description |
|---|---|
| `none` | no cap |
| `round` | semicircular |
| `square` | rectangular extension |
| `butt` | flat exactly at endpoint |
| `triangle_out` | triangular pointing outward |
| `triangle_in` | triangular pointing inward (notch) |

Setting both to the same value is equivalent to a single cap parameter.
Use `cap_end = triangle_out` with `cap_start = butt` for directed paths (arrow at end only).


### Endpoint disk gaps

`dvz_path_set_endpoint_gaps(visual, start_px, end_px)` sets finite nonnegative disk radii in logical screen pixels, defaulting to zero. Each open stroked subpath uses its original authored first and last positions as disk centers. Every segment excludes the union of these disks, including later segments that return into an endpoint disk. The original positions, retained rows, adjacency, cap styles, and depth testing are unchanged.

Coverage is zero through each positive radius and transitions to full stroke coverage over one physical pixel outside it. Overlapping disks may hide a short path completely. A zero radius bypasses the mask. Closed subpaths and primitive line-strip paths ignore gaps. An original endpoint behind the camera or outside its near/far depth interval contributes no disk; lateral offscreen endpoints remain eligible. Authored relationships to markers are explicit: changing marker size or visibility must update the gap style separately.

Native color, picking, integer query, and surface-depth variants share disk coverage. WGSL color shaders use the same mask and packed vertex layout. Query targets use logical panel dimensions, so query style lowering applies user scale while render uploads apply device and user scale.


### `join`

| Property | Value |
|---|---|
| Type | enum: `miter`, `round`, `bevel` |
| Default | `round` |
| Mutability | `dynamic` |

Corner join style between consecutive segments of a path.

| Join | Description |
|---|---|
| `miter` | sharp corner, extends to intersection point |
| `round` | circular arc at the join |
| `bevel` | flat diagonal cut |

Status on 2026-05-21: path-specific join parameters are implemented for open stroked paths in the
GLSL/Vulkan path pipeline.

`miter` may produce very long spikes at near-180° angles.
The miter limit is controlled by `miter_limit` (see below).


### `miter_limit`

| Property | Value |
|---|---|
| Type | `float32` |
| Default | `4.0` |
| Mutability | `dynamic` |

Maximum miter length as a multiple of `stroke_width_px`. When a miter join would exceed this limit,
the join falls back to `bevel` automatically. `4.0` is a standard SVG/PostScript default.
Set to a large value to disable the limit (allows arbitrarily long miter spikes).

When target `stroke_width_px` `PER_SPAN` support is installed, the miter limit is evaluated per-path
using that path's own stroke width — a path with a wider stroke uses its width as the reference
multiple.

Status on 2026-05-21: path-specific miter-limit handling is implemented for GLSL/Vulkan stroked
paths.


### `closed`

| Property | Value |
|---|---|
| Type | `bool` |
| Default | `false` |
| Mutability | `static` — set at visual creation time |

When `true`, each path is closed: the last vertex connects back to the first.
Cap style is ignored for closed paths.

Cannot change at runtime. Paths in a `closed` visual are all closed; paths in an `open` visual
are all open.

Status on 2026-05-25: a repeated first/last point in the stroked path lane is treated as a closed
ring for adjacency and cap suppression. A first-class closed-path API is not implemented yet.
`dvz_path_set_subpaths()` still records point counts only.


### `stroke_width_space`

Standard — see `SHARED_ATTRIBUTES.md`. Default: `screen`.


## Defaults And Missing Values

| Field | Default | Missing-value policy | `DvzStyle` override |
|---|---|---|---|
| `position` | required | A NaN/Inf coordinate breaks stroked paths into finite runs | no |
| subpath lengths | optional | invalid lengths are validation errors | no |
| `color` | opaque white RGBA | scalar NaN uses scale missing color | yes |
| `stroke_width_px` | family-defined screen width | NaN falls back to default | yes |
| `cap_start`, `cap_end`, `join` | defaults described above | n/a | yes |


In stroked lowering, an edge touching a non-finite row has no coverage. Adjacency stops at that row, finite runs use the authored caps, and queries retain the original edge IDs. An isolated finite point between invalid rows has no segment; an explicitly authored finite point-only subpath keeps its existing dot behaviour. A closed-ring sentinel still joins its adjacent finite runs when a different row breaks the ring. Endpoint gaps apply only at the authored subpath ends; an invalid end has no endpoint gap. Empty finite geometry has neither coverage nor query hits.

These rules are qualified for the stroked lane. The default line strip used without `line_width` remains unqualified for non-finite positions, and it connects consecutive subpaths. Callers should supply finite runs, use the stroked lane, or request `DVZ_PATH_LINE_THIN`.


## Line Modes

Status: normative for all four modes. `DVZ_PATH_LINE_AUTO` uses measured calibration rows for qualified Linux x86_64 Release execution scopes; other scopes draw `STROKED`. Eligibility and output-size reasons take precedence over `UNCALIBRATED`. See the [calibration record](../implementation/PATH_AUTO_CALIBRATION.md) for measured domains and limitations.

| Mode | Draws | Ignores | Queries |
|---|---|---|---|
| `STROKED` (default) | The stroked lane with `line_width`, otherwise the primitive line strip. | — | Unchanged |
| `THIN` | One `LINE_LIST` pair per finite authored segment over the retained positions, one physical pixel wide, rasterized by the backend without anti-aliasing. | `line_width`, caps, joins, endpoint gaps | Item targets return the stroked authored segment ID |
| `ENVELOPE` | Per physical pixel column, the stroked min/max envelope of each finite run, computed on the GPU and drawn as one instanced stroke. Run-end caps follow the path caps; inner caps are round. | — (requires uniform style, see below) | A hit reports `DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION` with `hit = false` |
| `AUTO` | Per attachment, `ENVELOPE` when it is eligible and its measured cost wins, otherwise `STROKED`. Never `THIN`. | As the effective mode | As the effective mode |

Rules:

- The visual owns the requested mode (`dvz_path_set_line_mode()`). Mode changes follow the usual mutation guards and re-upload from retained data. No mode is chosen implicitly and no data is dropped.
- `THIN` uses the stroked gap rule: a row with a non-finite x, y or z is a gap. A segment joins rows `i` and `i + 1` of one subpath only when both are finite, so `THIN` never connects across a gap or a subpath boundary. Isolated finite rows draw nothing.
- Segment IDs count every authored segment of every subpath in order, finite or not, as the stroked query does. Segments whose two endpoints have alpha 0 report no identity.
- `THIN` needs CPU-resident `vec3` positions and does not support item ranges. If the index cannot be built, for example when subpath lengths do not cover the rows, the emission fails rather than drawing a stale or unindexed list.
- `ENVELOPE` is accepted only for a view-independent eligible series: no paint, custom shader, item range or item state; opaque alpha mode, opacity, base alpha and colours; `SOURCE_OVER`; no depth cue; one colour and one finite positive width over rows that match the positions; no closed subpath or endpoint gap; constant z; monotone x; at least one finite run and no singleton run. Otherwise the setter returns an error with the reason in the log, leaves the mode unchanged and allocates nothing.
- At planning, each attachment that cannot use the envelope (unsupported controller mode or transform, unequal views across its draws, precision or resource limits, or a series that became ineligible) draws exactly `STROKED` and reports `REQUEST_FAILED` with the reason and details. The error is logged once per attachment and reason. Limits come from the capabilities supplied to that emission, not the scene default, so a later emission with larger capabilities recovers without a data edit. The stroke reach widens the pixel-column domain, whose edges must fit 32-bit integers: a reach that does not is `RESOURCE_LIMIT`, checked before any conversion or allocation.
- `AUTO` is accepted for any path; only a state allocation failure rejects it. Each planned attachment resolves, in order: eligibility and the view plan as for `ENVELOPE` (the reason is reported, without `REQUEST_FAILED` and without an error log); `OUTPUT_NOT_SMALLER` when the `4S` submitted instances are not fewer than the `STROKED` submitted segments; `UNCALIBRATED` when the emission has no verified execution scope, the scope has no valid row, the workload is outside the row's measured domain, the envelope would upload or create buffers and the row has no measured cold terms, or a prediction is not finite; then the measured comparison, which draws `ENVELOPE` when the predicted envelope cost is at most `ENTER` times the predicted `STROKED` cost, or `STAY` times it while the attachment's last successful commit drew `ENVELOPE`, and otherwise `BELOW_THRESHOLD`. The prediction counts submitted work, gap rows and inactive instances included, and only the draw when the emitter holds results for exactly this plan. Each attachment prices the full pending shared source/run upload from the committed emitter, even when another attachment has staged it. The emitter still uploads shared data once. This conservative policy keeps current queries and emission independent of draw order. A failed emission never advances this history. Unknown devices, drivers, executors and retirement options never use another scope's row, and no threshold comes from a vendor or a shader format. Only the native app route currently supplies a verified scope. A CURRENT query uses the figure's latest successful execution scope, capabilities, scales and physical target, including when that frame was empty or the attachment was hidden. Before the first successful frame the scope is UNKNOWN. A successful emission without a verified owner clears the known scope; a failed emission leaves it unchanged. Hysteresis still uses the attachment's last successful effective mode.
- Density warning: once per visual lifetime, a planned `STROKED` draw (requested, fallback or `AUTO`) at or above the measured `T_warn` of the emission's verified scope, in `submitted_samples / columns`, logs one warning. A draw outside the row's submitted-segment domain does not warn or consume the latch. It is latched only by the successful emission that planned it; failed emissions, emitter resets, detaches and other figures neither consume nor reset it. Statuses committed after the latch set `DENSITY_WARNED`; older ones are not rewritten. An empty draw, an unknown scope, `THIN` and `ENVELOPE` never warn.
- The representation is resolved before any stroke buffer is built. An `ENVELOPE` or `AUTO` path builds and uploads its stroke buffers only in an emission where some attachment draws `STROKED`, and then exactly as `STROKED` does; otherwise it builds none, retires resident ones and frees their CPU expansion. Picking does not keep them; figure emission has no picking pass for an `ENVELOPE` or `AUTO` attachment. The material buffer is shared and always uploaded.
- Envelope buffers are keyed per visual and per attachment panel. Each successful emission retires those that no longer back an envelope draw: after detach, panel or visual destruction, hiding, an undrawn or fallen-back attachment, or a mode change. Retirement is deferred buffer destruction, so submitted recordings stay valid.
- The envelope reuses its GPU results while data, view, span and capacity are unchanged; a style change rewrites only the style rows. A fresh, other or reset emitter recomputes. Range updates of positions upload only the changed rows.
- Each mode keeps its derived upload pending until a successful emission carries it: the index for `THIN`, the stroke buffers for `STROKED`. `ENVELOPE` and `AUTO` keep their own demand: a failed series index build fails the emission and the same data retries with no edit, while valid empty or nonfinite data is a fallback, not a failure. Its stroke buffers count only while the last emission drew some attachment `STROKED`. A failed emission does not consume it, whether the failure comes after the frame plan was built or from an upload that could not be added to the plan. An emitter reset makes it pending again. Subpath and endpoint-gap updates follow this rule like data updates. A thin path reports no pending work for stroke-only state such as caps or endpoint gaps.

Status (`dvz_panel_path_line_status()`) is per (panel, visual) attachment and is versioned by `struct_size`:

- It is committed only by a successful figure emission and records that emission's `emit_serial`. A failed emission leaves it unchanged. Before the first emission that draws the attachment, `reason` is `NOT_EMITTED`.
- A new attachment starts at `NOT_EMITTED`. The lookup fails for a visual attached to the panel zero times or more than once.
- An emitter reset keeps the status and sets `GPU_STATE_DROPPED`; the next commit clears it.
- `submitted_samples` counts position rows; `submitted_segments` counts segments sent to the rasterizer: stroked segments, every strip pair including gap pairs, or finite thin pairs. `submitted_runs` counts finite runs of at least two rows. `columns` counts the physical pixel columns the attachment's draw covers: its viewport (panel, plot or target) clipped by its scissor (panel or plot), with a column counted when its pixel center is inside. It uses the actual emission target grid and the emitted viewport/scissor, including target-size changes that leave the logical figure size unchanged. For a drawn envelope, `SPAN_KNOWN` is set, `span_samples` and `span_runs` describe the rows that can reach the draw, `submitted_segments` and `submitted_instances` are 4 per envelope slot, `compute_passes` is zero when results were reused, and `envelope_gpu_bytes` is the attachment's GPU memory. These stay zero otherwise, except that an `AUTO` attachment drawn `STROKED` after a valid view plan also sets `SPAN_KNOWN`, `span_samples` and `span_runs`. For `BELOW_THRESHOLD`, `reason_detail` holds the predicted envelope cost and the threshold, in rounded nanoseconds; for `OUTPUT_NOT_SMALLER`, `4S` and the submitted segments; for `UNCALIBRATED`, a cause code and a value.


## Dashes

Status: normative and implemented for the stroked lane on GLSL/Vulkan and WGSL/WebGPU.

`dvz_path_set_dash(visual, &dash)` sets one `DvzStrokeDash` for the whole visual. `dvz_stroke_dash()` returns the solid default, and `NULL` or `count = 0` makes the stroke solid again. Axis guides use the same record through `DvzAxisStyle` (see [Guides use the path dash](#guides-use-the-path-dash)).

| Field | Meaning |
|---|---|
| `count` | Number of entries in `pattern_px`, at most `DVZ_STROKE_DASH_MAX_ENTRIES` (16). An odd pattern is repeated once, as in SVG, so an odd `count` is at most 8. |
| `pattern_px` | Alternating on and off lengths in logical pixels, starting with on. |
| `offset_px` | Dash phase in logical pixels, with the SVG `stroke-dashoffset` sign. It is reduced to `[0, period)`. |
| `cap` | Cap drawn at each dash end inside a run. Run ends keep the path caps. |

Rules:

- Lengths are logical pixels, scaled to physical pixels like `stroke_width_px`. Dash lengths on screen do not change with pan, zoom, resize or DPI.
- At screen arc length `s`, measured in physical pixels from the start of the finite run in the attachment's current view, the stroke is on when `(s + offset) mod period` lies in a half-open on interval `[P_2k, P_2k+1)`.
- The pattern restarts at every subpath start and every finite run start. It continues across vertices and joins, and never restarts at clip edges, viewport edges or buffer boundaries. A closed ring starts at its first vertex and does not wrap.
- A join is drawn when its vertex lies inside an on interval. A dash cap within half a width of a vertex continues along the next segment.
- Translucent dashes keep alpha-once ownership at joins.
- Validation rejects more than 16 entries, negative or non-finite entries, an all-zero pattern, a non-finite offset and an unknown cap. A rejected call returns `DVZ_ERROR` and keeps the previous dash. Zero-length entries are allowed: a zero on entry draws only its caps.
- Dashes change painted coverage only. Picking and queries keep the solid stroke footprint, gaps included.
- Only `STROKED` draws dashes. `THIN` and `ENVELOPE` refuse a dashed path in both setter orders, and `AUTO` draws a dashed path `STROKED` with reason `DVZ_PATH_LINE_REASON_DASHED`. A dashed path without `stroke_width_px` fails emission instead of drawing solid.

GPU arc length:

- For each attachment and view, three compute passes project the stroke segments with the draw's MVP and viewport, run a segmented prefix scan that restarts at run starts, and write the arc at each segment start, modulo the period. The fragment stage adds the distance along the segment and the offset. The CPU does not split dashes or accumulate arcs per frame.
- Arcs are recomputed when the stroke content, the view matrices, the viewport size or the period changes. An offset change reuses them. Each view of a figure gets its own arcs, up to four per attachment.
- Nonlinear scales must change the positions the scan reads, or apply the same transform in the scan as in the vertex stage. A transform applied only in the vertex stage would dash untransformed arcs and is not allowed for dashed paths.
- A draw whose arcs were computed for another view fails emission instead of drawing stale dashes.

### Guides use the path dash

Axis grid lines, spines and ticks are two-point subpaths of stroked path visuals with butt caps, so they share the data-path dash and shaders. `DvzAxisStyle` has `grid_dash`, `spine_dash`, `major_tick_dash` and `minor_tick_dash`; a style struct that ends before `grid_dash` gets solid guides.

- Each axis has one grid path visual. Mark roles with equal dashes share one mark path visual; a role with a different dash gets its own, created when needed. The spine draws last.
- Guide roles, z layers, alpha modes, controller modes, clip rectangles and viewport rectangles did not change when guides moved to path visuals. A grid with alpha 255 is opaque: it is drawn in z order under an opaque panel background, which hides it. A translucent grid, such as the default alpha 180, is drawn in the blended pass on top of the background.
- The first mark visual stays the axis guide identity; extra mark visuals are line contributions of the same guide.

## Line coverage

Stroked paths, dashed paths, envelope paths and segments share one antialiasing ramp. With `d` the signed distance in physical pixels from the pixel centre to the stroke edge, negative inside, coverage is `1 - smoothstep(-0.5, 0.5, d)`: it falls from 1 to 0 over one pixel. Half coverage lies on the nominal edge, so the ramp does not change the stroke width. A pixel-snapped guide one or two pixels wide fills whole pixel rows. The shaders share the half width as `DVZ_STROKE_AA_HALF`.

A stroke narrower than one pixel would fold this ramp at its centreline, so the ink of a pixel column would depend on the sub-pixel position of the line. Across the line, such a stroke is shaded as the one-pixel stroke of the same centreline, joins and ownership, and its coverage is multiplied by its width `w`. For an isolated body, this keeps integrated coverage nearly independent of its position within a pixel and bounds each fragment’s coverage by `w`. Overlapping primitives can still accumulate coverage. Caps and dash caps are the authored caps dilated across the line to one pixel, so they keep their authored shape and reach along it. Triangle-out heads are sized from the outer half width and are not scaled. Zero-width bodies have no coverage; triangle-out heads retain their separate sizing rule. Strokes one pixel wide or more are unchanged. Picking and queries keep the color coverage footprint, so a sub-pixel stroke is hit wherever it paints.


## Variant Axes

| Axis | Values | Default |
|---|---|---|
| `color_mode` | `rgba`, `scalar` | `rgba` |
| `closed` | `true`, `false` | `false` |

`closed` is listed as a variant axis because it affects internal geometry generation, not just
a parameter value. Set at visual creation time.


## Transform Model, Stage Participation, Picking

Standard — see `SHARED_ATTRIBUTES.md`.
The target contract returns the path span index as item identity. Sub-item vertex identity is not
returned.

Status on 2026-05-27: GPU-backed stroked-path item picking is installed, but richer path/span
identity is still deferred.


## Relationship To Other Families

| Situation | Preferred family |
|---|---|
| Independent segments with per-segment styling | `segment` |
| Raw lines, no caps or joins | `primitive` with `line_strip` |
| Single closed polygon | `path` with `closed = true` |


## Streaming And Partial Updates

Partial path updates (e.g., streaming new vertices into an existing path without re-uploading
the full buffer) use the standard byte-range upload mechanism from `integration/THREAD_SAFETY.md`. No
dedicated streaming API is needed.


## Minimum Cases This Spec Must Support

1. single signal trace — one path, `color` `CONSTANT`, `stroke_width_px` `CONSTANT`,
2. 20 overlaid signal traces — `color` `PER_SPAN`, `stroke_width_px` `CONSTANT`,
3. per-vertex colored trajectory — `color` `PER_ITEM` rgba (gradient along path),
4. scalar-colored fiber bundle — `color` `PER_ITEM` scalar,
5. per-path-width contour lines — target `stroke_width_px` `PER_SPAN`,
6. closed polygon outlines — `closed = true`, `join = miter`.


## v0.3 Correspondence

| v0.3 | v0.4 |
|---|---|
| `dvz_path_position` with `path_lengths` | `position` `PER_ITEM` + group structure |
| `dvz_path_color` | `color`, extended sources and scalar mode |
| `dvz_path_linewidth` | `stroke_width_px`, active `PER_ITEM`, target `PER_SPAN` |
| `dvz_path_cap` | `cap_start` + `cap_end` (split; both default `round`) |
| `dvz_path_join` | `join`, extended to `miter`/`round`/`bevel` |

v0.4 adds: `PER_SPAN` color sources, target `PER_SPAN` stroke widths, scalar color mode,
`stroke_width_space`, and closed subpath support.
v0.3 `join` had only `square`/`round`; v0.4 renames `square` to `bevel` and adds `miter`.


## Follow-Up Pressure

1. SVG parsing remains an authoring/import layer over Datoviz visuals, not a separate renderer.
2. Curve examples should tessellate CPU-side Bezier or spline controls to ordinary `dvz_path()`
   data rather than adding a separate curve visual.
