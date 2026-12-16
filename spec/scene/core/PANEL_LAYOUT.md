# Panel Layout

This document defines how panels are positioned and sized within a figure in the active v0.4 scene
layer.


## Purpose

The panel layout system should:

1. cover the common case (uniform grid of panels) with minimal user effort,
2. support fixed-size columns and rows for colorbar and legend slots,
3. support row/column span for asymmetric multi-panel figures,
4. support free placement as an escape hatch for non-grid arrangements,
5. remain responsive — proportional layouts adapt when the figure is resized,
6. expose tight layout as an explicit manual call, not an automatic constraint.


## Core Rule

A panel is a logical viewport region occupying a rectangular area of the figure surface.

Panel positions are always expressed in **normalized figure coordinates** `[0, 1]` (x right,
y down, origin at top-left), which makes all proportional layouts automatically responsive to
figure resize.

**Padding and reserve bands** are expressed in logical pixels. A bare panel has no implicit padding
or reserve and therefore renders edge-to-edge by default. Attached adornments such as axes,
colorbars, and legends claim their own pixel reserve bands automatically.

Current implementation note: the public `DvzPanelReserve` object is the only panel reserve
descriptor. `dvz_panel_set_reserve()` is an advanced manual plot-space override for explicit pixel
bands; ordinary plot spacing should use grid margins, grid gutters, panel padding, or adornment
style/layout descriptors.

The active implementation resolves panel reserve from multiple contributions:

1. the explicit user/base reserve set by `dvz_panel_set_reserve()`,
2. attached axis reserve contributions when an explicit positive axis reserve is configured,
3. attached colorbar reserve contributions,
4. attached legend reserve contributions,
5. the panel title reserve.

Each edge of the sum is raised to the minimum set by `dvz_panel_set_min_reserve()`. In an aligned grid, the band applied to each edge replaces the sum (see [Aligned Reserves](#aligned-reserves)).

`dvz_panel_get_reserve()` and `dvz_panel_plot_rect_px()` report the resolved reserve/plot state.


## Panel, Plot, And Adornment Rectangles

The current preferred direction is a small panel-local box model, not a general constraint
solver.

Each panel should expose three conceptual rectangles:

1. **Panel rect**: the full panel viewport in figure pixels.
2. **Plot rect**: the data-rendering rectangle inside the panel.
3. **Adornment area**: the panel-local space outside the plot rect but inside the panel rect,
   reserved for axes, tick labels, axis labels, legends, colorbars, readouts, and similar
   explanatory objects.

The panel rect remains the ownership and attachment boundary: visuals, axes, annotations, and
controllers attach to a panel. The plot rect is the default data viewport: data visuals should be
mapped and clipped to it when layout reserve or margins are active. Adornments may use the whole
panel rect so they can sit outside the axis spines without being clipped by the plot.

A 3D camera projects into the plot rect, so its aspect ratio is the plot rect's width over height. A title, colorbar or legend reserve changes where 3D content is drawn, never its proportions. Draws, queries and the reported 3D view state use this same aspect.

Panel view/framing resolution uses the plot rect, not the full panel rect. Equal-aspect 2D view
policy, framing padding, fitted DATA domains, visible DATA domains, and the DATA-to-VIEW model are
derived from the panel's source domains and current plot geometry. The source panel domains remain
unchanged when the plot rect changes because of resize, reserve, or adornment contributions.

This model intentionally separates two concerns that are currently easy to conflate:

1. **Geometry space**: which coordinate system positions a contribution.
2. **Clip space**: which rectangle limits the contribution at render time.

Recommended internal classification:

| Contribution | Geometry space | Clip space |
| --- | --- | --- |
| panel background | panel | panel |
| plot face (`dvz_panel_set_plot_background_color`) | plot | plot |
| data point, pixel, marker, mesh, image, volume, path | data/plot | plot |
| grid lines | plot | plot |
| axis spines | just outside the plot edge | panel |
| tick marks (outward by default, inward or in-and-out) | across the plot edge | panel |
| tick labels and axis labels | panel | panel |
| legends, colorbars, pinned readouts | panel | panel |
| HUD or external UI overlays | panel or screen | panel or none |

The first implementation does not need a public layout engine. It needs enough internal structure
for frame-plan emission to choose the correct viewport/scissor state for data versus adornment
draws. Public API should stay conservative until the rectangle and clipping model has been tested
with axes, text, colorbars, and multi-panel examples.


## Space Definitions

The scene should distinguish these spaces:

| Space | Meaning |
| --- | --- |
| figure pixels | top-left-origin pixels over the full figure surface |
| panel pixels | top-left-origin pixels relative to one panel rect |
| plot pixels | top-left-origin pixels relative to one plot rect |
| panel coordinates | normalized `[-1, +1]` coordinates over the panel rect |
| view coordinates | metric coordinates in the resolved 2D panel view, rasterized through the plot rect unless explicitly panel-clipped |
| data | user data coordinates before panel domain normalization |

Text and annotation placement that is panel-attached should use panel pixels unless an explicit
data or plot placement mode is requested. Data visuals should not use panel pixels directly; they
should go through data/domain normalization into the resolved view and plot area.


## Clipping Rule

Panel clipping and plot clipping are separate.

Panel clipping prevents one panel's adornments from drawing into neighboring panels or the figure
background. Plot clipping prevents data visuals from drawing into tick-label or axis-label gutters.

When layout reserve is nonzero:

1. data visuals should be rendered with the plot viewport and plot scissor,
2. axis/grid geometry that belongs to the plot should use the plot viewport and plot scissor,
3. labels and explanatory adornments should be clipped to the panel rect,
4. background visuals may fill the panel rect unless a separate plot-background object is requested.

The plot face is that separate object: an opaque fixed fill of the plot rect, painted bottom to top after the panel background and before guide fills, grids and data, in both paint orders and with 3D axes. It is a generated, non-pickable visual. The opaque panel background is always the bottom-most panel layer, below the plot face, guide fills, grids, 3D panes and every authored data layer, so it never hides native 2D guides. Translucent faces are refused rather than drawn opaque.

This means that reserving room for tick labels should not merely move the data-to-visual mapping.
It must also give frame-plan emission enough information to keep rendered data out of the reserved
gutter.

Frame-plan emission may begin a panel pass with panel viewport/scissor state, but every plot-clipped
draw must switch both viewport and scissor to the plot rectangle. When draw order returns to
panel-coordinate adornments, both viewport and scissor must return to the panel rectangle. Native,
framebuffer, and WebGPU emission should derive these rectangles from the same frame-plan plot
descriptor.


## Minimal Implementation Strategy

The initial implementation should avoid a broad layout engine.

Preferred staging:

1. derive panel and plot pixel rectangles from the existing panel descriptor and margin/reserve
   state,
2. keep source data domains, panel view/framing, and controller navigation separate from layout
   solving,
3. add internal geometry-space and clip-space classifications for built-in contributions,
4. group frame-plan render nodes by compatible viewport/scissor state,
5. use plot viewport/scissor for data/view visuals and panel viewport/scissor for text/adornment
   visuals,
6. keep public layout API narrow until the model is validated by axes, colorbars, and examples.

This supports the immediate axis-label use case while leaving room for colorbars, legends, and
screen-space annotations without committing to CSS-like constraints, automatic collision solving,
or full tight-layout behavior.


## Two Placement Modes

### Free Placement

```text
desc = (DvzPanelDesc){x, y, w, h}   // normalized [0,1]
panel = dvz_panel(fig, &desc)
```

`x, y` is the top-left corner; `w, h` is the size.
All four values are in normalized figure coordinates.

Free placement is the escape hatch for non-grid layouts: inset panels, overlapping panels,
and panels whose positions are derived externally.

Inset panels are just free-placement panels with coordinates inside another panel's area.
No special API is needed.


### Grid Layout

```text
DvzGrid* grid = dvz_figure_grid(fig, rows, cols)
dvz_grid_set_margins(grid, &margins_px)
dvz_grid_set_gutter(grid, gutter_x_px, gutter_y_px)
```

`dvz_figure_grid` partitions the figure into a rows×cols grid and returns a `DvzGrid*` handle.
Each cell maps to one panel, accessible via:

```text
panel = dvz_grid_panel(grid, row, col)
```

Row and column indices are zero-based.
Multiple grids may exist in one figure (for mixed-layout figures), but the common case is one.


#### Column Widths And Row Heights

By default all columns have equal width and all rows have equal height.

Override with relative weights or fixed pixel sizes:

```text
dvz_grid_set_col_size(grid, col, DVZ_GRID_SIZE_WEIGHT, 2.0)   // twice as wide as default
dvz_grid_set_col_size(grid, col, DVZ_GRID_SIZE_FIXED_PX, 60)  // exactly 60 px wide
dvz_grid_set_row_size(grid, row, DVZ_GRID_SIZE_WEIGHT, 1.0)   // default weight
dvz_grid_set_row_size(grid, row, DVZ_GRID_SIZE_FIXED_PX, 40)  // exactly 40 px tall
```

`DVZ_GRID_SIZE_WEIGHT` values are relative to each other — `2.0` and `1.0` means the first column
is twice as wide as the second, with remaining space split proportionally.
`DVZ_GRID_SIZE_FIXED_PX` columns/rows consume their declared pixel size before proportional
distribution of the remainder.


#### Row/Column Span

A panel can span multiple contiguous grid cells:

```text
panel = dvz_grid_panel_span(grid, row, col, row_span, col_span)
```

`row_span = 1, col_span = 1` is the default (single cell).
A panel spanning multiple cells occupies the union of those cells including any inter-cell
spacing.

Cells covered by a span that are not the origin cell should not also be used by other panels.
The scene does not enforce this, but overlapping spans produce undefined visual results.


#### Aligned Reserves

`dvz_grid_set_align(grid, DVZ_GRID_ALIGN_RESERVES)` makes a grid an alignment group. The default, `DVZ_GRID_ALIGN_NONE`, keeps the per-panel reserves described above.

App views solve small figures at their logical view size when all live grids use aligned
reserves and their attached cells resolve within the figure content area. This keeps guide
sizes and panel clipping in the same logical coordinates at every device scale. If any grid
is unaligned or a cell cannot resolve after figure insets, grid margins, gutters and fixed
tracks, the retained layout keeps its 200 logical pixel minimum per dimension. The view and
framebuffer sizes remain unchanged.

In an aligned grid:

- Every row and column boundary has one band: the largest space that the panels starting or ending there need. Plots in one row share their top and bottom edges; plots in one column share their left and right edges. A spanning panel takes the bands of its first and last track. A title-only panel has a title and no plot content: no enabled axis, view, controller, colorbar, legend or readout, and no attached visual other than its generated decorations and title glyphs. It keeps its own side bands and does not widen the column bands, so a figure-title strip is centred on the cells it spans. An axis-off panel with data visuals is a plot panel and keeps its column bands.
- Axis bands come from tick labels, axis labels and offset text measured with the drawing font. Attached colorbars measure their tick labels the same way. Polar axes measure their angle and radius labels and spine in each measure pass, so their bands are part of the frame that draws them. Title bands use the title's line count and line height, legends keep their estimated reserve, and the manual base reserve is added as is. A shown spine sits just outside the plot, and the outward part of the shown ticks (the whole length for outward ticks, half for in-and-out ticks, nothing for inward ticks) starts on its centre, or on the plot edge without a spine. The band covers the spine and that outward part, and guide text starts past them.
- Weighted tracks share the space left after margins, gutters, fixed tracks and bands, so their plot extents follow their weights. Fixed tracks keep their outer size.
- Grid margins are the outer padding and gutters the interior spacing. No constant edge reserve is added. With a zero gutter, two plots touch when no spine or guide text sits on their shared edge, and a spine on that edge separates them by exactly its width.
- Guide text is clipped to its panel. An end tick label that passes a plot end adds its measured overhang to that edge's band, on interior edges too, so visible end labels on a shared edge keep the plots apart by that overhang. Matplotlib lets such labels overlap instead.
- `dvz_panel_set_min_reserve()` sets a per-edge lower bound on the band. The band starts after the grid margin and the panel padding. To keep an explicit source margin of `m` pixels on one figure edge, set that grid margin to 0 and the minimum on the panels along that edge to `m` minus their padding. An axis with an explicit style `reserve_px` contributes exactly that value.
- A fixed plot aspect (see [Panel Fixed Aspect Ratio](#panel-fixed-aspect-ratio)) shrinks the plot inside the space the bands leave. Its shrunk edges no longer line up with its neighbours.
- A rotated Y label or offset text starts where its band expects: the edge facing the plot is one label gap past the tick labels, so the whole label stays inside the measured band.
- A centred title in a single weighted column can widen the side bands so that it stays inside the panel. The solver measures the widest line and finds the largest common plot width per unit of column weight that leaves enough room on each side. The added space is temporary and does not feed back into the next frame's measurements. This adjustment excludes spanning cells, title strips and fixed-aspect plots. Compressed columns keep their ordinary allocation. When a title no longer fits above the quarter-width plot floor, the extra bands recede continuously to zero as the width shortfall reaches that floor. The grid reports any remaining title overflow.
- A panel title sits just above its plot. Its bottom is the title gap above the plot top, or above whatever sits between them: a top axis guide, a top colorbar or legend, or the top band of polar axes (angle labels and spine). A centred title is centred on the plot, and left or right titles line up with the plot's left or right edge. With a fixed aspect, the title follows the shrunk plot. The same rule applies outside aligned grids. When a panel is too small for its scaled reserve, the reserve collapses and the plot fills the panel; the title then keeps its own slot from the top of the panel and never ends below it, so it stays visible.

The engine resolves an aligned grid in every emitted frame, before guide lines and spans, colorbars, legends, text and uploads:

1. Lay out the axes of every grid panel on its current rectangle and measure the guide text.
2. Set the bands and place the cells.
3. Lay out the axes again on the final plot rectangles, so tick density and log or symlog ticks follow the final size.
4. If a label no longer fits, grow its band and repeat step 3 once.

The grid starts with bands that fit the measured content. A band can grow immediately. It can shrink only if every panel shows the same data ranges as in the previous frame. While a shrink is pending, the panel reports `DVZ_PANEL_LAYOUT_SHRINK_PENDING` and the engine requests another frame. Changes under half a pixel are ignored when shrinking.

During navigation the grid keeps its bands as long as the labels fit. This keeps plot edges steady even when tick labels change.

- The hold covers the whole grid while any panel is away from home. A panzoom is home at zero pan and unit zoom. For a host that sets domains directly, home means the domains in the first frame after enabling `dvz_panel_set_navigation_reserve()`.
- Held bands cannot shrink. A label inside the plot span needs no extra space at the ends. If automatic linear labels need more room, the axis tries one finer step and then coarser steps on the 1, 2, 2.5, 5 ladder. A replacement must respect the tick spacing policy and leave at least two visible ticks with a gap between labels. The axis keeps the label precision.
- If no step fits, the bands grow to fit the labels. Explicit, calendar, datetime, log, symlog, integer and multiple ticks keep their own plans and can also make the bands grow. An axis with no visible ticks keeps its last measured size.
- Bands can shrink again at home or on the next idle frame after a change to the figure size, scale, grid tracks, margins, reserves, plot aspect, axis scale, labels, style, tick policy or explicit ticks. Lowering a minimum reserve or setting a new base domain on a panzoomed panel also releases the hold. Reapplying unchanged axis settings leaves it in place.

Weighted columns reserve a quarter of the available space for plots. Weighted rows reserve the smaller of a quarter of the space and the amount needed for the lightest row to have a 16-pixel plot at the current user scale. When the bands leave less than this reserve, the bands of those tracks are scaled down and the panels report `DVZ_PANEL_LAYOUT_BAND_COMPRESSED`. A centred X label without offset text can use its gap to avoid clipping. A centred Y label can shift along its axis to fit inside the panel. Text may still be cut if the space runs out. Panel titles follow the same rule: in an aligned grid, Datoviz refuses a title only when the title band and the manual base reserve leave no plot in the panel's current cell, not when the other guide bands of that panel already fill it. `dvz_panel_layout_flags()` reports these states, and `dvz_panel_natural_reserve()` returns the measured bands and end-label overhang of the last frame.

Picking, pan and zoom, layout snapshots and queries read the same final plot rectangles. Free-placement panels are never aligned.


#### Colorbar And Legend Placement

There are two useful placement patterns, and they should not be conflated.

The first rendered colorbar slice uses a same-panel edge band. The `DvzColorbar` remains attached
to the data panel, selects a panel edge through `DvzColorbarDesc.anchor`, and contributes a fixed
logical-pixel band to the panel's resolved reserve. Axes contribute through the same reserve
aggregation path. Data visuals render in the plot rect; the colorbar ramp, ticks, and labels render
as panel adornments clipped to the panel rect. This is the default for one panel explaining one
continuous scale.

Detached colorbars do not reserve plot space. They use `DvzPlacement` with split horizontal and
vertical anchors in either panel or figure pixel space. This gives explicit anchored placement
without adding a general layout solver.

Grid-level colorbar slots are a later layout feature for shared or consolidated colorbars. In that
model, a colorbar or legend uses a fixed-size column or row adjacent to one or more data panels,
with the data column carrying the remaining proportional weight:

```text
// 2-column grid: data panel (proportional) + colorbar (60 px fixed)
DvzGrid* grid = dvz_figure_grid(fig, 1, 2)
dvz_grid_set_col_size(grid, 0, DVZ_GRID_SIZE_WEIGHT,    1.0)   // data panel
dvz_grid_set_col_size(grid, 1, DVZ_GRID_SIZE_FIXED_PX,  60)    // colorbar slot

DvzPanel* data_panel  = dvz_grid_panel(grid, 0, 0)
DvzPanel* cbar_panel  = dvz_grid_panel(grid, 0, 1)
```

In the grid-slot model, no special colorbar-panel type is needed. The slot is an ordinary panel
with a fixed-width column or fixed-height row. The rendered colorbar still explains a `DvzScale`;
only its layout ownership changes from same-panel edge band to dedicated layout slot.

A future convenience wrapper may encapsulate the grid setup above:

```text
DvzPanel* cbar_panel = dvz_panel_attach_colorbar(data_panel, DVZ_PANEL_SIDE_RIGHT, 60)
```

`dvz_panel_attach_colorbar` would create a fixed-width column or row adjacent to the given panel
and return a `DvzPanel*` for the colorbar. `DVZ_PANEL_SIDE_RIGHT`, `_LEFT`, `_TOP`, and
`_BOTTOM` would select the side; the second argument is the width or height in pixels.

For a shared colorbar spanning multiple data rows, use a row-span:

```text
DvzGrid* grid = dvz_figure_grid(fig, 3, 2)
// columns: 0 = data, 1 = colorbar
dvz_grid_set_col_size(grid, 1, DVZ_GRID_SIZE_FIXED_PX, 60)
// colorbar panel spans all 3 rows
DvzPanel* cbar_panel = dvz_grid_panel_span(grid, 0, 1, 3, 1)
```


### ImGui-Driven Layout

A panel can be bound to a Dear ImGui window so that the panel viewport is determined each
frame by the ImGui window's current position and size.

```text
dvz_panel_gui(panel, "Window Title", flags)
```

This is the **third layout mode**, alongside grid and free placement.

In ImGui-driven mode:
1. an ImGui window with the given title is created and managed by ImGui,
2. the user can move and resize that window with the mouse,
3. each frame, the scene reads the ImGui window's current rect and calls
   `dvz_panel_resize()` to update the panel viewport,
4. the `FramePlan` rebuilds with the updated viewport on the next frame.

Docking is enabled with `DVZ_GUI_FLAGS_DOCKING`, which allows panels to be snapped into
ImGui dock spaces and moved collectively.

**Layout serialization** for ImGui-driven panels is handled automatically by ImGui via
`imgui.ini`, which persists window positions and sizes across sessions.
Datoviz does not need its own serialization mechanism for this layout mode.

ImGui-driven panels and grid/free-placement panels may coexist in the same figure.
The grid allocates space for grid panels; ImGui-driven panels float freely over the figure
surface in their own ImGui windows.

See `integration/EXTERNAL_UI.md` for the full ImGui rendering architecture and input routing details.


## Panel Padding

Panel padding is fixed logical-pixel breathing room inside one panel's outer rectangle. It is
applied before reserves are resolved, so the padded inner rectangle contains both the plot rectangle
and any reserved adornment bands.

```text
dvz_panel_set_padding(panel, &padding_px)
dvz_panel_get_padding(panel, &padding_px)
dvz_panel_inner_rect_px(panel, &inner_rect)
```

The resolved rectangle model is:

```text
panel rect
  panel padding
    inner panel rect
      reserve bands
      plot rect
```

Default padding is zero on every side. Padding is not reserve: reserve divides the padded inner
panel rectangle into plot and adornment bands, while padding insets the entire panel-local layout
area. This keeps data visuals, axes, legends, colorbars, probes, and panel-local annotations aligned
to one shared inner panel boundary.

Validation should reject negative, non-finite, or overlarge padding that collapses the inner panel
rect or the resolved plot rect after reserve.


## Panel Margins

Each panel has inner margins that inset the renderable area from the panel boundary.
Margins reserve space for axis tick labels, axis titles, and figure titles.

```text
dvz_panel_margins(panel, top, right, bottom, left)  // pixels, carries forward from v0.3
```

Default margins are system-defined fixed values (e.g., 10 px top/right, 50 px bottom/left
to accommodate typical axis labels).
Users may set explicit margins to override the defaults.

Margins are **not** updated automatically.
See the Tight Layout section below.


## Panel Fixed Aspect Ratio

A panel's plot rectangle can have a fixed pixel aspect ratio:

```text
dvz_panel_set_plot_aspect(panel, width_over_height, anchor_x, anchor_y)  // anchors in [0, 1], y down
dvz_panel_set_plot_aspect(panel, 0, 0.5, 0.5)                            // unconstrained (default)
```

The plot shrinks to the largest rectangle with that ratio inside the space left by padding and reserves (or the aligned bands), and the anchor places it. The leftover space stays empty; it is not given to neighbours. `dvz_panel_layout_flags()` reports `DVZ_PANEL_LAYOUT_ASPECT_SHRUNK` while the plot is smaller than that space.

This is distinct from `DVZ_PANEL_VIEW2D_ASPECT_EQUAL`, which keeps the plot box and widens the data range. A plot aspect is a layout constraint: it sets the plot's pixel shape whatever the data domain.

Typical uses: maps, square heatmaps, image panels.


## Shared-Width Constraint

When two panels in different rows share an X controller (linked panzoom), their column widths
should be identical so that data positions align horizontally across panels.

```text
dvz_grid_link_col_width(grid, col_a, col_b)
```

This forces columns `col_a` and `col_b` to always have the same computed pixel width.
The constraint is satisfied during layout computation before each render when the figure is
resized.

Similarly for shared Y axes across rows:

```text
dvz_grid_link_row_height(grid, row_a, row_b)
```


## Panel Visibility

```text
dvz_panel_set_visible(panel, true)   // show
dvz_panel_set_visible(panel, false)  // hide — panel does not render, space still allocated
```

Hiding a panel does not change the layout — its allocated space remains reserved.
This preserves stable positions of neighboring panels.


## Tight Layout

There is no one-shot `dvz_figure_tight_layout()` call. Measured layout is a grid mode instead: an aligned grid (see [Aligned Reserves](#aligned-reserves)) measures tick labels and titles with the drawing font in every frame. It handles the concerns that used to keep margins manual:

1. When labels change during pan and zoom, the axis fits automatic ticks to the held bands.
2. Figures that need fixed panel sizes keep `DVZ_GRID_ALIGN_NONE`, explicit reserves, minimum reserves or free placement.
3. Repeated frames with unchanged content leave the layout unchanged.


## Panel Size Constraints

**Minimum panel size:** 16 × 16 logical pixels. The layout engine silently clamps any panel to
this minimum on extreme resize rather than producing a zero-size panel.

**Clip regions:** Panel clipping is always rectangular (scissor). Non-rectangular or circular
clip regions are not supported.


## Responsive Behavior On Resize

All proportional (weight-based) column widths and row heights are recomputed when the figure
is resized.
Fixed-pixel sizes remain constant; the remaining space is redistributed proportionally.

The layout system recomputes panel viewport rectangles on every resize event before the next
frame build.
No user call is required.

Aligned grids measure their bands again on every frame, so they follow resizes without a user call.


## v0.3 Correspondence

| v0.3 | v0.4 |
|---|---|
| `dvz_panel(fig, x, y, w, h)` | `dvz_panel(fig, &(DvzPanelDesc){x, y, w, h})` |
| `dvz_panel_resize(panel, x, y, w, h)` | `dvz_panel_set_desc(panel, &(DvzPanelDesc){x, y, w, h})` |
| `dvz_panel_margins(panel, t, r, b, l)` | unchanged, now explicit default values documented |
| `dvz_panel_default(fig)` | `dvz_panel_full(fig)` or `dvz_grid_panel(grid, 0, 0)` |
| — | `dvz_figure_grid` — new |
| — | fixed-size columns/rows — new |
| — | row/column span — new |
| — | `dvz_panel_set_plot_aspect` — new |
| — | `dvz_grid_link_col_width` / `dvz_grid_link_row_height` — new |
| — | `dvz_grid_set_align`, `dvz_panel_set_min_reserve` — new (measured, aligned reserves) |
