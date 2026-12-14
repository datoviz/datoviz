# Scene Axes

Status: normative v0.4 scene semantics spec.

Axes are panel-owned semantic scene objects. They generate ordinary visual-family contributions, but
they are not ordinary visual families or backend concepts.


## Active Implementation Status

The active implementation includes linear, log and symlog 2D axes, primary and twin domains, secondary guides, top/right guide sides, explicit and automatic minor ticks, and aligned guide reserves. Polar guides follow the panel projection described below. Scientific 3D axes are a separate panel-owned object specified in [AXES_3D.md](AXES_3D.md).

Broader formatter and collision policies, geographic guides, and scale families outside the documented contracts remain deferred. A native API declaration alone does not establish support in an importer or browser transport.


## Purpose

Axes expose data-space semantics, generate ticks and labels from original data coordinates, track
panel navigation, and emit renderable scene contributions.


## Core Rules

1. Tick selection happens in `DataSpace`.
2. Label formatting happens from data-space values.
3. Grid geometry is built in resolved view/data coordinates and plot-clipped.
4. Ticks, spines, and labels are fixed overlay geometry positioned in panel-local coordinates after
   projecting tick anchors through the resolved panel view.
5. Axes emit ordinary visual-family contributions instead of inventing a parallel render path.
6. Axes are owned by panels; free-standing axis objects are not supported.
7. Panel linking is achieved by sharing controllers, not by axis-link APIs.


## Axis Pipeline

| Step | Space/owner |
|---|---|
| determine visible domain | panel view resolver output |
| choose tick values | `DataSpace` |
| format labels | `DataSpace` values and scale policy |
| map tick anchors | `DataSpace` -> resolved `ViewSpace` -> fixed panel interval |
| build spine/tick/grid/label contributions | derived resources |
| render/live move | panel transform |

Each tick conceptually carries both its semantic data value and its resolved view-space anchor.


## Components And Contributions

A logical axis may derive spine lines, major/minor tick marks, labels, axis title, grid lines, and
related annotation/colorbar companions. Contributions may use `segment`, `glyph`, `path`, `image`,
or other ordinary families while still satisfying those family contracts.


## Ownership, Dimension, And Domain

| Concept | Rule |
|---|---|
| owner | panel owns default and custom axes |
| default axes | 2D panels create X and Y axes; 3D panels may create X/Y/Z |
| dimension | declared at creation and fixed |
| active axis count | each panel dimension has at most one primary active axis |
| primary domain | bound `DvzDataDomain` from [TRANSFORM_PIPELINE.md](../pipeline/TRANSFORM_PIPELINE.md) |
| secondary domain | dual-axis domains bind to per-visual override domains |

Axis direction (normal or inverted) comes from the bound domain. The axis scale (`DVZ_AXIS_SCALE_LINEAR`, `DVZ_AXIS_SCALE_LOG` or `DVZ_AXIS_SCALE_SYMLOG`) is per-panel state; see [Per-Axis Scales](../pipeline/TRANSFORM_PIPELINE.md#per-axis-scales). Tick generation and formatting must honor both.


## Visible Domain Selection

Within its bound source domain, an axis selects the visible portion by priority:

| Mode | Behavior |
|---|---|
| explicit axis override | user-set axis min/max suppress panzoom tracking |
| panzoom-linked | default; consume the resolved visible DATA domain from the panel view resolver |
| fit-to-data | one-time initialization that sets controller/domain state, not a live binding |

An axis does not subscribe to panzoom events. During the frame update, it queries the panel view
resolver for the current fitted and visible domains and decides whether the cached layout remains
valid. Equal-aspect view fit must not be observed as a mutation of the source panel domain.


## Regeneration Policy

Axes separate cheap live motion from semantic regeneration.

| Domain | Meaning |
|---|---|
| `visible_data_domain` | current panel/controller view |
| `covered_data_domain` | larger data range for which ticks/labels are already prepared |

If the visible domain stays inside the covered domain and density/readability invariants hold, reuse
derived resources and let panel transforms move them. Regenerate only when coverage, tick density,
panel size, scale, formatter, or label layout policy no longer satisfies the current view.

This makes panzoom/camera motion a possible cause of `AxisLayoutDirty`, but not a per-frame
regeneration trigger. Dirty-scope details are canonical in
[`../pipeline/INVALIDATION_AND_CACHING.md`](../pipeline/INVALIDATION_AND_CACHING.md).


## Axis Label Position

Use `dvz_axis_set_label_position()` and `dvz_axis_get_label_position()` for ordinary 2D axis labels.

| Value | X label | Y label |
|---|---|---|
| `DVZ_GUIDE_LABEL_POSITION_CENTRE` (0, default) | plot midpoint | plot midpoint |
| `DVZ_GUIDE_LABEL_POSITION_START` | left endpoint | bottom endpoint |
| `DVZ_GUIDE_LABEL_POSITION_END` | right endpoint | top endpoint |

Reversing the numeric domain preserves physical position. Axis side and label rotation remain independent. Text, markup, style, tick and visibility changes preserve the position. Repeating the current position leaves the guide unchanged. Invalid enum values and null handles return `DVZ_ERROR` without changing the guide. A failed read leaves its output intact.

Endpoint placement and reserve measurement use the same resolved font or formula box, baseline, rotation and display scale. Long labels contribute endpoint overhang. Numeric and date offsets occupy a separate lane when the axis label sits at an endpoint. An enabled axis keeps its label even with zero ticks, including a secondary axis with no valid conversion interval.

If the requested endpoint label cannot fit the panel, frame emission fails with `guide.label_position.outside_panel`. The caller can enlarge the panel or shorten the label. An unavailable measurement reports `guide.label_position.unmeasurable`. Tick labels, polar guides and 3D axes have separate placement rules.


## Tick And Label Rules

Hiding one Cartesian axis releases its guide band. With automatic reserves, the remaining axis keeps both end tick labels inside the panel, including rotated labels at the current display scale. A perpendicular spine alone also leaves room for those labels. Unaligned panels retain the unrelated outer margin. Aligned panels share the measured edge requirements of their grid. Hiding both axes removes the Cartesian guide reserves.

Tick generation is deterministic for a given domain, panel state, scale type, target density, label
readability policy, and tick policy. Formatting depends on original data values, scale, precision,
and optional user formatters, not low-level render coordinates.

Grid lines should extend slightly beyond the resolved visible plot extent and rely on plot clipping
instead of endpoint equality at the plot boundary. Tick and label placement that must align with a
grid line should project the tick value through DATA -> VIEW and then map that view coordinate back
into the fixed panel overlay interval.

Tick labels are placed from Matplotlib's single-line text box: the advance width, with an ascent and descent equal to the label's glyph ink, raised to at least the ink of `"lp"` in the drawing font. This is Matplotlib's font-measurement rule; for its default DejaVu Sans it equals the typographic box, while the native Source Sans 3 has a 1 em ascender above 0.65 em digits. Y labels are right-aligned with the tick halfway between the baseline and the box top (`center_baseline`); unrotated X labels hang from the box top; rotated X labels put the top edge of their rotated box on the tick-label line and its `xtick` anchor edge on the tick, at the rendered (user-scaled) size. Bitmap text without font outlines uses its layout box.

Automatic linear and datetime major ticks never use more intervals than Matplotlib's tick space: the solved plot length divided by three rendered tick-label sizes on X and two on Y. When this limit changes a linear step, the step comes from Matplotlib's `MaxNLocator` ladder (1, 2, 2.5, 5, 10) and at least two ticks stay in view. Otherwise the target from `target_count` and `min_pixel_spacing` applies unchanged. Explicit ticks, explicit labels and `log_numticks` are kept as set. A step set by this limit is recomputed when the plot length changes, so a resize regenerates the ticks in both directions.

A shown spine lies just outside the plot. The outward part of a tick starts on the drawn spine centre, so its whole length lies outside the plot; the inward part starts on the plot edge. Without a spine, both parts start on the plot edge. Guide text and axis bands start past the spine and the outward ticks.

Tick labels use the major tick color and the axis label the spine color, unless `has_tick_label_color` or `has_axis_label_color` selects an explicit color. The offset text follows an explicit tick-label color, as in Matplotlib, and otherwise keeps the spine color.

Linear, log and symlog scales use the [per-axis scale contract](../pipeline/TRANSFORM_PIPELINE.md#per-axis-scales). Polar guides use the projected-panel contract below; 3D placement follows [AXES_3D.md](AXES_3D.md). Other locator and formatter combinations require their own documented contract.


### Minor Ticks

`DvzAxisTickPolicy.minor_locator` selects the minor ticks. The default, `DVZ_AXIS_MINOR_LOCATOR_SUBDIVIDE`, splits each visible linear major interval into `minor_per_interval + 1` parts; log axes use `LogLocator(subs='auto')` minors and symlog axes have none.

`DVZ_AXIS_MINOR_LOCATOR_AUTO` follows Matplotlib. On linear axes it is `AutoMinorLocator`: `minor_ndivs` divisions per major step, where 0 picks 5 for steps with mantissa 1, 2.5, 5 or 10 and 4 otherwise, laid out from the first major across the whole view. On symlog axes it is `SymmetricalLogLocator(subs=minor_subs)`. Log axes keep their `LogLocator` minors. AUTO minors are recomputed from the visible range on every frame, so they follow pan and zoom.

`dvz_axis_set_minor_ticks()` sets fixed minor positions in data coordinates, like `FixedLocator`. They take precedence over the locator on every scale and do not change with the view.

In every mode, a minor tick is dropped when it lies outside the view or within `1e-5` of the view span from a major tick in scaled space, and minors at the same location are drawn once. Minor ticks have no labels. With `DvzAxisStyle.show_minor_grid`, a minor grid line is drawn at every minor position the axis draws, whether or not the minor marks show, with its own color, width and GPU dash, and with the major grid's paint placement (below the data by default; see [Axis grid placement](TRANSPARENCY.md#panel-paint-order)). Like the major grid, it skips a plot edge covered by the spine.

An axis draws at most `DVZ_AXIS_MAX_MINOR_TICKS` (128) minor ticks per view. When the locator places more distinct visible minors in a view, none are drawn on that axis for that view: never a partial or one-sided subset, and never a thinned lattice. The minor grid follows: no minor grid line is drawn while the minors overflow. `dvz_axis_minor_tick_state()` reports `DVZ_AXIS_MINOR_STATUS_OVERFLOW` with the requested count, and a warning is logged each time the axis enters overflow. A later view that fits draws its complete minors again. Linear lattices with more than 1024 positions, or with indices beyond int64, where Matplotlib's own locator warns or raises, are reported as overflow without being enumerated. Fixed minor lists are limited to 128 values when set.


## 2D, 3D, And Colorbar Relationship

| Object | Contract |
|---|---|
| 2D axes | domain-based guides; visible data ranges follow the resolved panel view |
| polar axes | projected angle/radius guides; replace Cartesian guides while the projection is active |
| 3D axes | separate object; see [AXES_3D.md](AXES_3D.md) |
| colorbars | related annotation objects for scalar-to-color mappings; see [LEGENDS_AND_COLORBARS.md](LEGENDS_AND_COLORBARS.md) |


## Polar Guides

`dvz_panel_polar_axes()` creates or returns the panel-owned guides of a `POLAR` projection. Projection validation, coordinate mapping, source-data preservation, tessellation, image sampling and named refusals follow [Coordinate Transform Stage](../pipeline/TRANSFORM_PIPELINE.md#coordinate-transform-stage). A projected panel keeps its Cartesian axes hidden without destroying their settings; clearing the projection restores those settings and hides the polar guides.

Angle values are radians. Automatic angle ticks use 45-degree steps from the angle-domain minimum on a full circle, or the 2D nice-step generator in degrees on a sector. Labels are formatted in degrees and thinned to fit the arc. Radius ticks use the linear, log or symlog generator over the drawn radius and regenerate after zoom. Explicit values and labels are supported through `dvz_polar_axes_set_ticks()`; values outside the drawn range stay hidden.

The spine comprises the outer arc, sector boundaries and an inner arc when the radius origin lies below the domain minimum. It is drawn above data. Grid rings and rays are drawn below data, using the shared GPU dash primitive. Angle labels stay upright outside the spine; radius labels are anchored in DATA coordinates along the radius-label ray, at 22.5 degrees by default. Label, tick and spine measurements contribute to the [aligned reserve bands](../core/PANEL_LAYOUT.md#aligned-reserves), including their antialiased edge padding. The final plot keeps the projection's equal aspect and sector bounds.

Guide visibility, grids, tick policy, labels and style belong to the polar axes object. Projection parameters and navigation state belong to the panel. Native gesture controls do not establish support for projected navigation in a GSP or VisPy2 session; adapters must advertise and validate that route separately.


## Mixed 2D Attachments

`dvz_panel_add_visual_mixed` binds one component to the final plot rectangle and the other to
its primary axis domain. Fraction X runs from left to right and fraction Y runs from bottom to
top. Zero and one denote the corresponding edges. The fraction component bypasses the axis
scale, inversion and navigation. The data component follows the ordinary scale and camera fit.
The panel clips both against the plot after layout, including changes in guide reserve.

The supported inputs are a planar Cartesian path and a uniform direct-color triangle list with
six vertices covering the two halves of one axis-aligned rectangle. A path or span must have
finite positions and zero Z. A logarithmic data component must be positive. A log scale change
validates all linked panels before modifying any of them. A panel accepts only one mapping per
visual. Replace the visual to change its positions, span colors or mapping. Secondary domains,
local transforms, projections, item ranges and indexed spans are outside this profile.

A hit reports the original mixed pair through `visual_position` with
`has_visual_position` set. Its fraction component uses the actual drawn viewport.
`has_data_position` stays false because only one component has a data coordinate.
Scene-call setter 17 carries the fraction axis separately from `DvzVisualAttachDesc`.


## Panel Linking

Controllers are first-class scene objects. Panels that share a controller automatically show
synchronized axes for the linked dimension. Partial linking uses shared controllers per dimension
(for example shared X with independent Y). The accepted controller handle model is recorded in
[`../decisions/CONTROLLER_BINDING_MODEL.md`](../decisions/CONTROLLER_BINDING_MODEL.md).


## FramePlan And Diagnostics

`FramePlan` consumes derived axis resources; it should not generate ticks from scratch. Axis
diagnostics should report bound domain, visible/covered domain, tick policy, scale, formatter,
whether the layout cache was reused, and why regeneration occurred.

## Remaining Polish Queue

Keep further axes work within the documented scale and guide contracts:

1. preserve the deterministic 1/2/5 tick ladder and formatter policy in tests;
2. add label collision handling, edge clipping, and panel-edge reserve before richer styling;
3. keep reversed-domain support explicit for each scale and projection;
4. let linked panels share domains and controllers while keeping per-panel axis layout caches;
5. add richer text style only through the shared text/label stack;
6. add further categorical, datetime and geographic behavior only with a locator, formatter, invalidation and diagnostic contract; polar and scientific 3D guides follow their existing contracts above.
