# Scene 3D Axes

Status: normative v0.4 scene semantics. The native `DvzAxes3D` implementation follows `axes3d_far_panes_v1`, including the perspective far-pane correction below.

## Ownership And Scope

`dvz_panel_axes3d()` returns a panel-owned object for panes, grids, axis lines, major ticks and labels. It requires a 3D camera, a valid DATA box and the PHASED paint order. A panel has Cartesian 2D axes or 3D axes, never both. Clearing the DATA box stops its 3D axes from drawing. Destruction follows the panel lifetime.

3D axes share tick generation and text rendering with [2D axes](AXES.md). They have their own handles, style, selection and cache; 2D guide reserves do not determine their placement. Their contributions use the ordinary mesh, segment and text families and the existing [frame plan](../pipeline/FRAME_PLAN.md).

The supported policy uses Z as the vertical axis and finite, increasing linear limits. Reversed limits, other vertical axes, minor ticks, log scales, translucent panes, guide picking and an elevation dead band remain outside this policy. Public examples and each browser transport require their own route qualification.

## DATA Box And Camera

`dvz_panel_set_data_box3d()` maps each DATA coordinate into box-world coordinates before the camera: `world_i = (data_i - lo_i) / (hi_i - lo_i) * box_aspect_i`. Limits must be finite with `lo < hi`; aspect components must be finite and positive. Invalid descriptors leave the panel unchanged. Source arrays are retained unchanged. Native float32 positions and the box matrix cannot recover detail already lost at large offsets; producers must shift float64 data and limits together before upload when required by their precision contract.

Selection uses the resolved draw matrices, including the controller's model rotation, and the final plot viewport. Axes never change the camera, box transform or authored visual clipping. Any box corner at or behind the eye plane, in either projection, suppresses axes for that frame with a diagnostic.

## Face And Edge Selection

Every frame computes selection from the camera and viewport without a previous-choice cache. For an axis, its two faces are the box faces at its low and high limits. A tick edge runs parallel to that axis.

| Choice | Rule |
|---|---|
| Far face | Compare camera-forward depths of the two face centres; larger is far. Relative differences within `1e-9` count as a tie and select the low face. |
| Perspective amendment | When the eye lies outside an axis's DATA slab, use the face opposite the eye. Within the slab, and for orthographic views, use the depth rule. This keeps panned perspective views from selecting a front pane. |
| Candidate edges | Use the two silhouette edges adjacent to one far and one near face of the other axes. Exclude the far-far and near-near edges. |
| Z tick edge | Select the candidate with the leftmost projected midpoint. |
| X/Y tick edge | Exclude a candidate sharing a corner with the Z tick edge and lying within 30 degrees of it when the Z edge is at least 100 logical pixels long. Select the remaining candidate with the lowest projected midpoint. If both were excluded, choose from both. |
| Candidate ties | Keep the first: other-axis far/near, then near/far. |
| Label angle | Fold the projected edge angle into `(-75, 105]` degrees. Use zero for an edge shorter than one logical pixel. |

The outward vector points from the projected box centre to the tick-edge midpoint. If its length is below `1e-3` logical pixel, use down for X/Y and left for Z. Far-face flips at the horizon and cardinal azimuths can move the selected edge abruptly. The policy accepts those jumps; adding hysteresis requires a separate policy.

## Ticks And Labels

Tick values are selected in DATA coordinates and formatted by the shared tick engine. Automatic target counts follow projected edge length: `clamp(floor(length / 45), 2, 6)` for the default spacing. Explicit ticks and labels remain explicit. Below 40 logical pixels, hide tick labels while retaining tick marks and the axis label.

Tick marks extend along the outward vector. Tick labels start one tick length plus the tick-label gap from the edge. For outward vector `o`, let `m = max(abs(o.x), abs(o.y))`; the facing text-box anchor is `(0.5 - 0.5 * o.x / m, 0.5 - 0.5 * o.y / m)` in box units, with Y down. A diagonal vector therefore uses a corner anchor.

The axis label is centred on the tick edge and rotated to its label angle. Its outward distance includes the tick length, tick-label gap, the maximum tick-label extent along the outward vector, the axis-label gap and half the rotated axis-label extent. Use the drawing font's measurements where available. Screen offsets remain fixed on screen; a text backend that rotates offsets must counter-rotate them before placement.

Each dimension starts with plain axis-label text. `dvz_axes3d_set_label_markup()` selects `DVZ_TEXT_MARKUP_MATHTEXT` for mixed text and `$...$` formulas or restores `DVZ_TEXT_MARKUP_PLAIN`. Markup persists when the label changes. The rotated extent uses the measured formula box, including its ascent and descent. Tick labels always stay plain. With markup enabled, a numeric offset follows the label as a separate plain item along the same rotated baseline direction, with a gap of 0.3 times the scaled axis-label size. The pair is centred as one box. An offset without an axis label remains plain.

Axis labels accept up to 127 UTF-8 bytes. Longer axis labels are rejected without changing the prior configuration. Plain explicit tick labels retain their bounded prefix of up to 127 bytes, ending at a UTF-8 character boundary. Numeric offsets do not consume this allowance. Clients loading older runtimes must check for the setter before requesting axis-label markup.

Cull overlapping tick labels greedily in X, Y, Z order and then tick order. Grow each candidate text box by two logical pixels and discard it if it overlaps a previously retained box. Axis labels are never culled by this rule. Selection and culling remain deterministic.

## Geometry, Paint And Invalidation

| Contribution | Placement and update |
|---|---|
| Panes | Three opaque quads on the far faces. Rebuild when selection, box, style or tick geometry changes. |
| Grids | Major-tick segments spanning the other axes' far panes. Use the same DATA-to-world mapping as their ticks. |
| Axis lines and ticks | CPU-projected anchors with logical-pixel offsets; update for camera, viewport or DPI changes. |
| Labels | DATA anchors with screen offsets, rotation and text anchors; update with the current draw matrices. |

Panes and grids draw before data, with depth testing and writing disabled. Data uses its normal depth and transparency rules. Axis lines, ticks and labels draw in the existing overlay phase after opaque and weighted-blended data. See [Transparency](TRANSPARENCY.md). Pane colors must be opaque in this policy.

The geometry cache key includes far sides, tick edges, box limits and aspect, tick values, and resolved style. Camera-dependent tick counts belong in the key. Overlay placement uses the current camera even when pane and grid geometry can be reused. `dvz_axes3d_selection()` exposes the selected sides, edges, label angle and culling state for diagnostics and conformance.

## Adapter Contract

GSP's `DataBox3D` and `Axes3DGuide` records describe the same DATA box and selection policy. The reference rule and native selection must agree. Importers must report unsupported limits, scale families and vertical axes by name; they may not silently draw another orientation. Translucent surface adaptations belong in the importer outcome record and follow the shared transparency contract.
