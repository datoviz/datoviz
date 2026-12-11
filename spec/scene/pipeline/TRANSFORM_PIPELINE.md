# Scene Transform Pipeline

Status: normative v0.4 scene pipeline spec.

This document defines scene coordinate spaces, transform stages, panel data domains, panel view
framing, attachment-space rules, and CPU precision policy. DRP2 should receive visual-ready
resources plus resolved panel transform state, not scientific coordinate semantics.


## Purpose

The transform pipeline keeps these concerns separate:

1. user/domain coordinates in scene state;
2. data-to-visual normalization;
3. panel-local navigation and camera state;
4. final render-facing clip/NDC transforms.


## Core Rules

1. Panel data domains, panel view/framing, and controller navigation are separate concepts.
2. Data normalization belongs above DRP2 and is usually CPU-side and cached.
3. Panel view/framing resolves 2D aspect policy and DATA-to-VIEW state from panel domains and the
   plot rectangle.
4. Controller navigation mutates visible view state and gesture policy; it must not usually
   re-normalize or reupload visual resources.
5. All CPU-side normalization and geometry utility operations run in F64; downcast to F32 happens
   only at `UploadNode` time after normalization.


## Coordinate Spaces

User-facing scene coordinates use a Cartesian, right-handed convention:

1. `+X` points right in the default panel view.
2. `+Y` points up in the default panel view.
3. `+Z` points from back to front, toward the default camera.

This is the convention for `DataSpace` and `VisualSpace`. Backend clip-space differences, such as
Vulkan's framebuffer Y direction and depth range, are handled below the scene layer and are not
visible to users.

| Space | Meaning |
|---|---|
| `DataSpace` | user or domain coordinates: measurement, voxel, geographic, simulation, plot |
| `ViewSpace` | metric 2D panel view coordinates after panel DATA-to-VIEW mapping and view framing |
| `PanelSpace` | normalized panel coordinates over the full panel rectangle, intentionally viewport-shaped |
| `VisualSpace` | family-ready coordinates after normalization/layout, used by non-panel-specific or 3D visuals |
| `ClipSpace` / `NDC` | final render-facing normalized device coordinates |


## Backend Clip And Pixel Boundaries

CPU-authored scene matrices use a right-handed OpenGL clip convention with Cartesian Y and depth in `[-w, +w]`. Built-in vertex shaders must pass every scene-clip position through the shared backend conversion helper exactly once.

| Backend | Scene clip -> device clip |
|---|---|
| Vulkan with the positive-height viewport used by Datoviz | `(x, -y, 0.5 * (z + w), w)` |
| WebGPU | `(x, y, 0.5 * (z + w), w)` |

Framebuffer pixels use a top-left origin on both runtime paths. Panel-local intermediate textures also use top-left texel coordinates. A product presentation pass maps fragment coordinates into source texels from the explicit target rectangle; it must not derive texture orientation from fullscreen-triangle clip coordinates. Browser canvas scaling is a later backend-private presentation boundary and must not compensate for scene, product, or framebuffer orientation.


## Perspective Bounds

`dvz_camera_set_perspective_bounds()` sets an explicit near-plane rectangle: left/right and bottom/top are ordered camera-space coordinates at `z = -near`, with `0 < near < far`. All six inputs, the resulting float projection and its computed inverse must be finite and representable. Invalid input leaves the camera unchanged. `dvz_camera_get_perspective_bounds()` returns that state only while explicit bounds are active; it leaves output arguments untouched otherwise.

The bounds produce the canonical perspective projection in the projection slot. They preserve world-space geometry and lighting rather than embedding a compensating shear in the model transform. Resize and camera-view changes preserve the bounds. Ordinary perspective and orthographic setters clear this mode. `DvzCameraProjection` alone does not retain explicit bounds, so callers copying camera state must use the bounds getter too.

Low-level camera mutation follows existing scheduling: request a view frame after changing it. Controllers retain their existing view/model ownership and do not silently reset the projection bounds. FIXED overlays retain their documented transform bypass. Backend clip conversion still applies exactly once as specified above.


## Transform Stages

| Stage | Input -> Output | Owner | Invalidated by | Not invalidated by |
|---|---|---|---|---|
| A: normalization | source data -> family-ready resources | scene/resource/family | source data, scale, family interpretation | pan, zoom, camera |
| B: panel view | `DataSpace` -> `ViewSpace` and `ViewSpace` -> plot clip | panel view resolver | panel domains, plot rect, view aspect/framing policy | controller pan or zoom that only changes visible extent |
| C: navigation | `ViewSpace` or `VisualSpace` -> `ClipSpace` / `NDC` | panel/controller | panzoom, camera, viewport, controller state | source data or normalization policy |

`FramePlan` resolves Stage A first when dirty, resolves panel view state from panel domains and
plot geometry, then combines normalized resources with current panel-local transform state before
DRP2 emission.


## Family Notes

| Family | Stage A expectation |
|---|---|
| `pixel`, `point`, `marker`, `segment` | normalize per-item positions/endpoints |
| `path` | normalize grouped source coordinates while preserving spans |
| `glyph` | perform layout/family placement before panel navigation |
| `image` | place sampled field in visual-ready coordinates; volume slice remains a `volume` mode |
| `mesh` | normalize source geometry before camera transforms |
| `sphere` | normalize centers/radii; impostor versus mesh variant does not change semantics |
| `volume` | frame volumetric data in `VisualSpace`; traversal remains family logic |


## Panel Domains

The panel owns a source data-space domain per dimension for visuals attached with `DVZ_VISUAL_COORD_DATA`
unless a per-visual override is provided. The panel view resolver may derive fitted and visible
domains from this source state, but it must not rewrite the source domain to apply view aspect
policy. `DvzDataDomain` has:

| Field | Description |
|---|---|
| `min` | lower bound in data-space units; may be greater than `max` for inversion |
| `max` | upper bound in data-space units |

The axis scale is separate panel state; see [Per-Axis Scales](#per-axis-scales).

Domain source modes:

| Mode | Behavior |
|---|---|
| explicit | user declares bounds; normalization and axis ticks use them |
| fit-to-data | one-time scan sets bounds, then behaves as explicit |
| pass-through | no domain exists; data is already `VisualSpace`; axes may suppress labels or show normalized coordinates |

Rules:

1. A nonlinear axis maps its domain through the axis scale before interpolation.
2. `min > max` inverts the axis; ticks follow the declared order from `min` toward `max`.
3. All visuals using the same panel domain must already share the same data coordinate system; the
   scene does not reconcile mixed physical units.
4. For ordinary `min < max` linear domains, smaller X values appear to the left, larger X values
   appear to the right, smaller Y values appear lower, and larger Y values appear higher.


## Per-Axis Scales

Status: normative for 2D panels. Each panel dimension has a `DvzAxisScaleDesc`, set with `dvz_panel_set_scale()`. The default is linear. Panels whose controllers are linked by pan, zoom or matching extent share the scale. `dvz_controller_link()` refuses to link two panels whose scales differ on a dimension the link shares; set the same scale on both panels first.

| Kind | `f(x)` | Nonpositive and invalid input |
|---|---|---|
| `DVZ_AXIS_SCALE_LINEAR` | `x` | NaN stays NaN |
| `DVZ_AXIS_SCALE_LOG` | `log10(x)` for every base | `x <= 0`: `CLIP` gives `-1000 * log10(base)`, `MASK` gives NaN |
| `DVZ_AXIS_SCALE_SYMLOG` | Matplotlib `SymmetricalLogTransform` with `base`, `linthresh`, `linscale` | NaN stays NaN |

The log base selects ticks and labels only. `dvz_axis_scale_forward()` and `dvz_axis_scale_inverse()` expose `f` and its inverse in F64.

Rules:

1. Stage A applies `f` on the CPU in F64 to the positions of `DVZ_VISUAL_COORD_DATA` attachments and uploads F32 results. Each attachment resolves its own chain: local transform, then the scales of the X and Y domains it binds (`domain_x`, `domain_y`, see [Visual Attachment](#visual-attachment)). Scaled geometry is stored per visual and coordinate signature, so one visual can draw on linear and log panels at the same time. The retained source data never changes.
2. The coordinate signature of an attachment hashes the scales of its bound X and Y domains and is zero when both are linear. Attachments with a zero signature use the linear path unchanged, byte for byte. Interpolation is not hashed: on Cartesian panels CHORD and DATA draw the same geometry. On projected panels, DATA-interpolated attachments of tessellating families (paths and triangle primitives) add the zoom bucket to the signature ([rule 9](#coordinate-transform-stage)), so the linear fast path keeps signature 0. An attachment whose bound domain does not exist gets its own signature and is not drawn; it never reuses another binding's geometry.
3. A local visual transform is applied before `f`, on the CPU, as `f(local * p)`.
4. Stage B fits the affine DATA-to-VIEW map on `[f(min), f(max)]`. Stage C stays affine: pan and zoom never rerun Stage A.
5. Domain endpoints stay in DATA units. On a log axis, `dvz_panel_set_domain()` rejects nonpositive endpoints; a domain stored before the switch to log resolves to `[1, 10]` until a positive domain is set.
6. Source data, scale and local-transform changes rebuild scaled geometry. Scaled resources no longer used by any attachment are released at the end of the frame plan.
7. A NaN from `MASK`, or from the source, breaks finite runs. Path drawing and dash arc length use the same scaled geometry and revision.
8. `dvz_panel_data_to_position()`, `dvz_panel_position_to_data()`, visible domains, axis ticks, frame guides and screen-space bounds apply `f` or its inverse. On a log axis, screen-space bounds whose minimum is nonpositive start at the smallest positive coordinate, like Matplotlib's `minpos`; they fail when no coordinate is positive. Visual-space bounds stay in source values.
9. Queries test the scaled geometry and return the original item ids. Path queries build runs, joins and endpoint gaps from the same scaled positions as the render. An image item that is not drawn is not hit. Image sample-value queries are declined on nonlinear axes.
10. A query hit on a DATA attachment (not `DVZ_CONTROLLER_FIXED`) of a 2D panel sets `has_data_position` and `data_position[0..1]` to the inverse of the query pixel through the geometry the attachment was drawn with. The attachment is the one whose placement answered the query, not the first attachment of the hit visual: a visual attached several times to one panel (for example DATA in the PLOT and PANEL viewports, and VIEW) is drawn, queried and inverted once per attachment, and a hit on its VIEW placement has no DATA position. The inverse uses its resolved viewport (PLOT, PANEL or TARGET, snapped on the physical target grid like draw emission, or on the logical figure grid the query rasterizes in when no frame was drawn), the navigation extent, the affine model, then the inverse scales of its bound domains. `data_position[2]` is 0. The affine model and navigation extent are stored in F32 and evaluated in F64; the scale inverses run in F64. For a PLOT viewport whose plot rectangle lies on the physical pixel grid, the value equals `dvz_panel_position_to_data()` at that pixel up to F64 rounding. Misses, other statuses, 3D panels, non-DATA or fixed attachments, empty viewports and non-finite inverses leave the flag false. It is the value under the pixel, not the item's value: read the retained source by item id for that.

| Family | On a panel with a nonlinear axis |
|---|---|
| point, pixel, marker, mesh, primitive, glyph, splat | positions are scaled |
| text and text labels (DATA placement, clipped or `NO_PLOT_CLIP`) | anchor points are mapped in the X and Y domains named by `DvzTextPlacement.domain_x` and `domain_y` (twin text binds the twin, on both routes); glyph offsets, size and rotation stay in logical pixels. Text has no query route yet (the text and glyph query families have no build or decode), so text hits and their Q1 values do not exist |
| vector | straight: tail and head are derived in DATA, then both are mapped; curved: the path points are mapped and the stroke rebuilt; stroke width and caps stay in logical pixels |
| path (stroked or thin) | positions are scaled and the stroke bundle is rebuilt; envelope and automatic modes draw stroked |
| segment | endpoints are scaled |
| image with generated quads | the quad uses scaled corners, and the fragment shader inverts `f` so texels stay uniform in DATA; an item whose extent reaches a nonpositive value on a log axis is neither drawn nor hit; an image whose local transform is not axis-aligned is not drawn and not queryable |
| image with explicit vertices or pixel-space placement, sphere, volume, `dvz_labels()` categorical image | not drawn and not queryable; one warning per visual; `dvz_panel_visual_coord_supported()` returns false. `dvz_labels()` is an integer image with image placement (`position`, `extent`), not an anchor family; the "labels" of the anchor families are text labels |

`dvz_panel_visual_coord_supported()` checks every attachment of the visual on the panel, each through the scales of the domains it binds, and returns true only when all of them draw. A sphere attached once in VIEW and once in DATA on a log panel returns false.

Only vertices are transformed. Triangle edges stay straight in scaled space, so a producer that needs curved edges must tessellate in scaled space.

Log ticks follow GSP `auto-log-v1`, a port of Matplotlib's `LogLocator`. Decade labels use Unicode superscripts, such as `10³` or `2⁻³`. Other ticks, such as explicit ticks at 2 or 50, get plain number labels. Minor ticks have no labels. `DvzAxisTickPolicy.log_numticks` sets the tick density. Symlog ticks follow Matplotlib's `SymmetricalLogLocator` with `subs=[1]`. An automatic symlog major that is not a decade only occurs when the view lies inside the linear region; it gets the `LogFormatterSciNotation` form, such as `1.5×10⁰`, while explicit ticks keep plain labels. Minor ticks follow [Axes](../semantics/AXES.md#minor-ticks). Like Matplotlib, a tick is kept when it lies within a relative tolerance of `1e-10` of the range in scaled space.

Panel projections such as polar follow [Coordinate Transform Stage](#coordinate-transform-stage). Custom nonlinear axes remain deferred.


## Coordinate Transform Stage

Status: normative for the projection slot, the `POLAR` entry (ARCH-XFORM-1 stage X1), DATA-interpolation tessellation (stage X2) and projected images (stage X3). Other entries are deferred.

A 2D panel may carry one projection, set with `dvz_panel_set_coord_transform()` (`NULL` or kind `NONE` clears it). The projection runs after the per-axis scales, on the CPU in F64, for every DATA attachment:

```text
DATA -> local transform -> scales f (F64) -> projection (F64) -> F32 rows -> affine fit -> navigation -> clip
```

| Entry | Input | Output | Parameters (`params[0..2]`) |
|---|---|---|---|
| `DVZ_COORD_TRANSFORM_NONE` | Cartesian | unchanged | none |
| `DVZ_COORD_TRANSFORM_POLAR` | `(theta, r)`: X is the angle in radians, Y the radius | `(rho cos theta, rho sin theta)`, `rho = f_r(r) - f_r(r_origin)` | `theta_offset` (default 0), `theta_direction` (+1, or -1 clockwise; 0 reads as +1), `r_origin` (NaN: radius-domain minimum) |

Rules:

1. `POLAR` follows Matplotlib `PolarTransform`. Points with `rho < 0`, `|theta| > 1e6` or non-finite values become NaN: they are not drawn and break runs. The angle is never wrapped on input.
2. `theta_offset` and `theta_direction` rotate and mirror the projected plane inside the affine fit: `VIEW = fit * R(theta_offset) * diag(1, theta_direction) * (u, v)`. Changing them never rebuilds geometry. The fit covers the bounding box of the projected sector (an annular sector when `r_origin` lies below the radius domain), with the panel's padding and aspect; `DVZ_PANEL_VIEW2D_ASPECT_EQUAL` gives a round plot.
3. The coordinate signature of an attachment on a projected panel hashes its bound scales, the entry and the resolved `f_r(r_origin)`. A change of `r_origin`, of the radius scale or of the radius-domain minimum (default `r_origin`) re-projects; the angle domain, pan and zoom do not, except that a DATA-interpolated path rebuilds when its zoom bucket changes (rule 9).
4. `dvz_panel_position_to_data()`, `dvz_panel_data_to_position()` and Q1 `data_position` invert the affine fit, the projection and the scales in F64. The angle is reported in `[theta_min, theta_min + 2 pi)` of the angle domain; a point within `1e-12 * rho_max` of the pole reads as `(theta_min, r_origin)`. `dvz_coord_transform_forward()` and `dvz_coord_transform_inverse()` expose the projection alone (before the affine fit, NaN `r_origin` read as 0, angle in `(-pi, pi]`).
5. While a projection is set, the panel's Cartesian axes are hidden and reserve no band; their state is kept and restored when the projection is cleared. `dvz_panel_axis()` and `dvz_panel_set_axes_2d()` are refused, and `dvz_panel_visible_domain()` returns false.
6. Refused, with the panel unchanged: an invalid descriptor (unknown kind, flags, reserved or unused parameters, infinite parameters, `theta_direction` other than -1, 0 or +1), a 3D panel (camera, DATA box or 3D axes), a panel sharing a controller link, a nonlinear angle scale, a reversed angle or radius domain, and an explicit `r_origin <= 0` on a log radius. A projected panel refuses a camera, a 3D view, a nonlinear angle scale, reversed domains and controller links. Twin domains and secondary axes on projected panels are refused when they exist (v1).
7. Families draw as on a nonlinear axis ([Per-Axis Scales](#per-axis-scales)): positions and anchors are projected; CHORD attachments join projected vertices with straight chords and DATA attachments follow rule 9. Images follow rule 10.
8. Panels without a projection keep the identity chain and their DRP2 stream byte for byte.
9. Tessellation (plan item 4b). An attachment with `DVZ_COORD_INTERPOLATION_DATA` follows the projection between its vertices. Paths are tessellated on the CPU in F64: each source edge is split at its parameter midpoint in scaled coordinates while the projected midpoint lies more than 0.25 device pixel from the chord, at the largest zoom of the current zoom bucket. The bucket is `floor(log2(device pixels per projected unit))`, using the largest singular value of the plot-to-pixel map; its signature term makes a bucket change rebuild once, while pan and zooms within the bucket reuse the variant. POLAR edges are first split into pieces turning by at most a quarter turn; each quarter turn then gets at most 256 pieces, and a deeper need is recorded as depth-limited with its worst error. Constant-radius edges (rings) use the angular step whose sagitta meets the same tolerance. Source rows are kept unchanged and in order; added rows record their source edge and parameter, interpolate color and width along it, and continue the path distance, so joins, caps, endpoint gaps and dashes follow the curve and restart only where the source run breaks. Query item ids are the authored edge ids. Triangle primitives (list, strip or fan) are fills (XA4): each source edge gets the smallest power-of-two number of equal pieces, in scaled coordinates, whose projected chords stay within the same tolerance (at least one piece per quarter turn, at most 256 per quarter turn, then depth-limited). The count depends on the edge only, so two triangles sharing an edge draw the same projected polyline along it. Each triangle is split into a regular grid at the largest count of its edges; grid points on an edge snap to that edge's polyline vertices. Colors and normals are interpolated barycentrically, query item ids are the source triangle ids, and a triangle with a corner outside the projection domain is hidden and counted. The budget (4,000,000 derived vertices per attachment by default) bounds the derived vertices, and the derived upload bytes must fit the largest buffer of the capability snapshot; above either, only that attachment is not drawn and not hit, `coord.tessellation.budget_exceeded` is logged, and `dvz_panel_visual_coord_state()` reports `DVZ_COORD_ATTACH_BUDGET_EXCEEDED`. Paths count four stroke vertices per tessellated row. Segment, vector and mesh attachments, line and point primitives, and primitives with item state have no tessellated form: with DATA interpolation on a projected panel they are not drawn and not queryable (`coord.projection.unsupported`); with CHORD they draw straight chords. Anchors (points, markers, glyphs, text, labels) have no edges and draw the same with either value. On Cartesian panels DATA and CHORD draw the same geometry and keep signature 0.
10. Images with generated quads (an axis-aligned local transform, not pixel space) draw on a POLAR panel by inverse sampling on the GPU, the only GPU part of the chain. Each item draws one quad covering the bounding box of its projected sector; the fragment stage (`image_projected.frag`, `image_projected.frag.wgsl`) inverts the projection (`theta = atan2(v, u)`, `rho = |(u, v)|`) and the radius scale in F32, samples the texture linearly in DATA across the item's rectangle, and discards fragments outside it. The angle is measured from the item start modulo one turn, so an item crossing the angle seam draws once; an item whose x extent is negative is mirrored. A linear radius is sampled linearly in the projected radius, without adding `f_r(r_origin)` in F32. Accuracy: the native frame matches a F64 CPU reference on every pixel whose center and half-pixel neighbors fall in the same texel, for `rho >= 1e-3 rho_max`; nearer the pole the F32 angle is not guaranteed. Not drawn, with one `coord.projection.image_item_hidden` warning per visual: an item with a collapsed or non-finite extent, an angle extent above one turn (F32 rounding of `2 pi` is accepted), `|theta| > 1e6`, a log radius reaching a non-positive value, or no part above `r_origin`; the part of an item below `r_origin` is not drawn. Item queries hit the projected sector, built on the CPU as annular-sector triangles within 0.25 device pixel of the drawn arcs; texture PIXEL and SAMPLE queries are declined, as on log axes. Images with explicit vertices or pixel-space placement are not drawn and not queryable, as on log axes.

Reserved names, not installed: `EQUIRECTANGULAR`, `MERCATOR`, spherical and globe transforms. `dvz_projection_register()` and generated GPU forward code are out of scope; see [Non-Linear Coordinate Transforms](../semantics/NONLINEAR_TRANSFORMS.md).

The installed v0.4 public ABI supports `coord_space=DVZ_VISUAL_COORD_VIEW`,
`coord_space=DVZ_VISUAL_COORD_DATA`, `coord_space=DVZ_VISUAL_COORD_PANEL`, and
`coord_space=DVZ_VISUAL_COORD_PANEL_PIXEL` in `DvzVisualAttachDesc`. Future domain-override or
nonlinear transform descriptor fields should be appended to `DvzVisualAttachDesc` or introduced
through a new growable descriptor with the same `struct_size`/`flags` prologue. v0.4 must reject
unknown attachment flags or unsupported coordinate-space values rather than accepting no-op
projection requests.

`dvz_visual_attach_desc()` and `dvz_panel_add_visual(panel, visual, NULL)` default to
`coord_space=DVZ_VISUAL_COORD_DATA`. Without an explicit panel domain, DATA uses the default `[-1, +1]`
domain and therefore maps normalized examples like VIEW. With explicit domains or axes, uploaded
positions are interpreted as semantic data coordinates. Use `DVZ_VISUAL_COORD_VIEW` explicitly for
pre-normalized view-space/reference visuals.


## Aspect Ratio

Aspect ratio is a panel view/framing property, not a data-domain or controller-storage property.

| Value | Behavior |
|---|---|
| `DVZ_ASPECT_FREE` | X and Y scale independently |
| `DVZ_ASPECT_EQUAL` | zoom uses the same data-unit-per-pixel ratio for X and Y |

The constraint is resolved by the panel view resolver using the panel's source DATA domains and the
current plot rectangle. Controllers may expose gesture policy for preserving equal aspect during
navigation, but they do not own viewport aspect or rewrite panel domains.


## Visual Attachment

`DvzVisualAttachDesc` declares controller application, draw order, coordinate interpretation, optional render rectangle routing, and the coordinate domains the attachment binds.

| Field | Rule |
|---|---|
| `coord_space` | `DVZ_VISUAL_COORD_VIEW`, `DVZ_VISUAL_COORD_DATA`, `DVZ_VISUAL_COORD_PANEL`, or `DVZ_VISUAL_COORD_PANEL_PIXEL` |
| `clip_rect` | `DVZ_VISUAL_CLIP_AUTO`, `DVZ_VISUAL_CLIP_PANEL`, or `DVZ_VISUAL_CLIP_PLOT` |
| `viewport_rect` | `DVZ_VISUAL_VIEWPORT_AUTO`, `DVZ_VISUAL_VIEWPORT_PANEL`, `DVZ_VISUAL_VIEWPORT_PLOT`, or `DVZ_VISUAL_VIEWPORT_TARGET` |
| `coord_transform` / `transform_params` | future field: optional pre-normalization transform |
| `controller_mode` | `DVZ_CONTROLLER_APPLY`, `DVZ_CONTROLLER_FIXED`, or `DVZ_CONTROLLER_APPLY_VIEW_PROJ` |
| `domain_x`, `domain_y` | bound X and Y domain: `0` is the panel's primary domain (default), `1` the panel's twin domain on that dimension, refused while the panel has no twin axis there; other values are refused |
| `interpolation` | `DVZ_COORD_INTERPOLATION_CHORD` (default) or `DVZ_COORD_INTERPOLATION_DATA`; on Cartesian panels both draw the same; other values are refused |
| `z_layer` | signed draw order; lower draws first; same layer uses insertion order |

The fields after `viewport_rect` were appended: a `struct_size` of `DVZ_VISUAL_ATTACH_DESC_SIZE_V0` (28 bytes) is accepted and reads no byte past it, leaving the appended fields at their defaults. This covers descriptors the caller builds. `dvz_visual_attach_desc()` returns the current 40-byte struct by value, so code calling it must be built against matching headers, bindings and library; old binaries calling it against a newer library are not supported. A second attachment of the same visual on the same panel must bind the same `domain_x`, `domain_y` and `interpolation`; otherwise `dvz_panel_add_visual()` refuses it (`attach.domain_conflict`) and the panel is unchanged. `dvz_panel_add_composite()` applies the same rule to roles already on the panel: an identical re-add is a no-op, and another binding is refused before any role is attached.

Retained DATA text names its domains in `DvzTextPlacement.domain_x` and `domain_y` (appended; a `struct_size` of `DVZ_TEXT_PLACEMENT_SIZE_V0`, 72 bytes, leaves both at `0`). `dvz_text_set_placement()` refuses a domain other than `0` or `1`, a nonzero domain without DATA placement, and domain `1` while the text's panel has no twin axis on that dimension; a refusal leaves the text and panel unchanged. Clipped DATA text attaches its glyphs with these domains; `NO_PLOT_CLIP` text projects its anchors on the CPU through the same domains, and its cache probe keys on their scales and mapping, so a twin-only domain change moves it. Annotations and scale bars are screen-space and refuse nonzero domains.

Coordinate-space meanings:

| Value | Meaning |
|---|---|
| `DVZ_VISUAL_COORD_VIEW` | metric panel view coordinates, affected by equal-aspect panel view fit |
| `DVZ_VISUAL_COORD_DATA` | mapped through panel DATA domains and the resolved DATA-to-VIEW model |
| `DVZ_VISUAL_COORD_PANEL` | normalized panel coordinates over the full panel rectangle, intentionally viewport-shaped |
| `DVZ_VISUAL_COORD_PANEL_PIXEL` | panel-local logical pixels with a top-left origin, positive X right, and positive Y down |

`coord_space` and `controller_mode` are independent. Typical combinations include
default `DATA+APPLY` for data visuals, `PANEL+FIXED` for normalized static panel overlays,
`PANEL_PIXEL+FIXED` for generated text and pixel-sized adornments, and
`VIEW+APPLY_VIEW_PROJ` for reference aids that follow camera view/projection but ignore
controller/object model transforms. Panel geometry is resolved into the panel-pixel attachment MVP
at frame-plan time; pixel-authored visual resources do not need regeneration when the panel moves
or resizes.

`clip_rect=AUTO` and `viewport_rect=AUTO` preserve the default routing policy: generated visual
roles use their explicit role policy, panel-clipped visual families use panel rectangles, and normal
DATA/VIEW visuals use plot rectangles. Non-AUTO values override those inferred defaults for custom
overlays, composites, and generated helpers that do not need a dedicated generated-visual role.


## Dual-Axis And Mixed-Space Overlays

Per-visual domain overrides enable:

1. dual axes (`twinx`/`twiny`), where visuals share one dimension but normalize another against a
   separate domain;
2. mixed-space overlays, where visuals in one panel use different data coordinate systems.

The scene normalizes each visual independently into the same `VisualSpace` and applies the same
controller rules. Semantic consistency between unlike domains remains the caller's responsibility.
Secondary axes bind to the override domain, not the primary panel domain.


## CPU Precision Policy

Stage A uses F64 on the CPU. F64 source positions from C or Python/NumPy must not be silently
downcast at ingestion. F32 source data is accepted and remains F32 until normalization needs its
declared type. After normalization to a bounded `VisualSpace`, F32 GPU coordinates are sufficient for
rendering. GPU-side double-single/F64 emulation is reserved for future compute paths that must work
on unnormalized high-precision coordinates.

Geometry utilities follow the same F64 policy; see
[`../semantics/GEOMETRY_UTILITIES.md`](../semantics/GEOMETRY_UTILITIES.md).


## Relationships

| Spec | Relationship |
|---|---|
| [RESOURCE_MODEL.md](RESOURCE_MODEL.md) | stores source and normalized resources plus panel-derived parameter state |
| [INVALIDATION_AND_CACHING.md](INVALIDATION_AND_CACHING.md) | defines `NormalizationDirty` and `PanelTransformDirty` |
| [`../semantics/AXES.md`](../semantics/AXES.md) | axes choose ticks in `DataSpace` and place geometry in `VisualSpace` |
| [`../semantics/ANNOTATIONS.md`](../semantics/ANNOTATIONS.md) | anchors may originate in data, visual, panel, or viewport space |
