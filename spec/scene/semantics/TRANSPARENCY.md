# Transparency And Depth Ordering

Status: normative transparency semantics. A declared alpha mode does not establish implementation support for every visual family or backend. The [v0.4 scientific 3D profile](../slices/V04_SCIENTIFIC_3D_PROFILE.md) defines required pre-final coverage; the [execution handoff](../../../agents/now/SCIENTIFIC_3D_PROFILE_HANDOFF.md) records current gaps and validation work.

This document defines how the scene layer handles transparent visuals, depth ordering, and order-independent transparency.


The accepted [polygon paint contract](POLYGON_PAINT.md) specifies a separate ordered, depth-free source-over policy for semantic 2D polygons. RC3 ships the existing rendering correction with diagnosed unsupported paint queries; the linked contract separates RC3 evidence from RC4 composed picking. It does not change the ordinary visual defaults below. A panel can apply the same ordered pass to all of its data with the [panel paint order](#panel-paint-order).

## Alpha Modes

Every visual declares an `alpha_mode` that tells the scene how to handle its fragments:

| Mode | Description |
|---|---|
| `DVZ_ALPHA_OPAQUE` | all fragments fully opaque; depth test enabled, depth write enabled |
| `DVZ_ALPHA_BLENDED` | ordinary transparent pass using the visual's blend mode; depth test enabled, depth write disabled |
| `DVZ_ALPHA_WBOIT` | weighted blended order-independent transparency; depth test enabled, depth write disabled |
| `DVZ_ALPHA_DEPTH_PEEL` | depth-peeling transparency; depth test enabled, depth write controlled by peeling passes |
| `DVZ_ALPHA_MASK` | binary alpha cutout (alpha < threshold → discard); depth write enabled |

`DVZ_ALPHA_OPAQUE` is the default.
`DVZ_ALPHA_WBOIT` is the active order-independent transparency path.
`DVZ_ALPHA_MASK` requires a shared effective-alpha cutoff across every participating shading, capture, occlusion and query path. Textured meshes support masked shading and raster depth using texture, vertex and material effective alpha. `dvz_visual_set_alpha_cutoff()` sets an independently retained finite cutoff in [0, 1], defaulting to 0.5; alpha below the cutoff is discarded, equality survives, and effective zero alpha is always discarded. Material replacement preserves the cutoff. GPU queries on textured meshes evaluate the same effective alpha and cutoff (see [GPU query system](../interaction/GPU_QUERY_SYSTEM.md#transparency-and-compositing)). Other families remain rejected. Textured-mesh AO capture and scene-occluder production remain excluded until conformant coverage providers exist.

Depth behavior in the table applies to eligible 3D raster visuals with depth testing enabled. Screen-space images and overlays are separate: the current image pipeline does not test or write raster depth, even when the common depth-test setter succeeds. Use a depth-capable textured mesh for a physical 3D plane until an explicit 3D image contract is implemented.

Unsupported family, attribute, alpha-mode, or backend combinations must produce a clear validation diagnostic before invalid frame emission. An OIT path must preserve the family's texture sampling, silhouette coverage, material alpha, clipping, and corrected fragment depth. Substituting a primitive fragment shader is not sufficient for image, sphere, or point support.


## Blend Modes

Blend mode is independent from alpha mode. It controls how a visual in the ordinary transparent
pass combines its fragment output with the current color target:

| Mode | Linear RGB equation | Purpose |
|---|---|---|
| `DVZ_BLEND_SOURCE_OVER` | `src.rgb * src.a + dst.rgb * (1 - src.a)` | ordinary transparency |
| `DVZ_BLEND_ADDITIVE` | `src.rgb * src.a + dst.rgb` | luminous particles, density, glow, and emission |

Both modes preserve source-over alpha coverage:

```text
out.a = src.a + dst.a * (1 - src.a)
```

`DVZ_BLEND_SOURCE_OVER` is the default. `DVZ_BLEND_ADDITIVE` requires
`DVZ_ALPHA_BLENDED`; combining it with WBOIT or depth peeling is invalid because those techniques
own their accumulation equations. Opaque and masked visuals ignore blend mode while retaining it as
visual state, so callers may configure blend mode before switching alpha mode.


## Render Pass Structure

In the default `DVZ_PANEL_PAINT_ORDER_PHASED` panel order, the scene splits rendering into ordered passes per panel:

1. **Opaque pass** — all `DVZ_ALPHA_OPAQUE` and `DVZ_ALPHA_MASK` visuals,
   depth test and depth write enabled.
2. **Ordinary transparent pass** — `DVZ_ALPHA_BLENDED` visuals, depth test enabled,
   depth write disabled.
3. **WBOIT accumulation/resolve passes** — `DVZ_ALPHA_WBOIT` visuals.
4. **Depth-peeling passes** — `DVZ_ALPHA_DEPTH_PEEL` visuals when requested.

Transparent passes always execute after the opaque pass.
Opaque visuals are never rendered after transparent visuals in the same panel.

This split is inserted automatically by the scene during frame planning.
The user does not need to specify pass ordering explicitly.

## Panel Paint Order

Status: normative for `dvz_panel_set_paint_order()`. This is the approved 2D painter order for imported Matplotlib-style panels (C-ALPHA, IR-15).

| Order | Behavior |
| --- | --- |
| `DVZ_PANEL_PAINT_ORDER_PHASED` (default) | The alpha mode chooses the pass, as in [Render Pass Structure](#render-pass-structure). An opaque visual is never drawn after a blended one, whatever their `z_layer`. |
| `DVZ_PANEL_PAINT_ORDER_SOURCE` | Every participant draws in the existing ordered paint pass, opaque and blended together, by attachment `z_layer`, then attachment order. Participants neither test nor write depth. |

Rules for `SOURCE` panels:

- **Participants.** Plain attachments, generated data defaults and annotation guides (`GUIDE_LINE`, `GUIDE_FILL`, `GUIDE_OUTLINE`) participate. Visuals flagged with `dvz_visual_set_paint()` keep participating.
- **Guides that keep their phase.** Panel background and plot face draw before the ordered pass, and so does the axis grid by default. Panel border, axis marks and text, colorbars, legends, scalebars, overlay cards and bounds draw after it. This holds in either call order, including for text realized after the panel switches to `SOURCE`.
- **Axis grid placement.** `dvz_axis_set_grid_paint()` with `DVZ_GRID_PAINT_ORDERED` and a `z_layer` moves that axis's major and minor grid lines into the ordered pass. At equal `z_layer` they draw after every other participant, whatever the creation order. Grid slots at one `z_layer` draw in this order: the primary X axis, the primary Y axis, then axes added with `dvz_panel_add_axis()` in add order; for each axis the major grid comes before its minor grid. Every grid slot has its own rank, so the order never depends on sort stability. Only the grid lines move: tick marks, tick labels, axis labels and spines stay after the pass, and the face stays below the grid. The default `DVZ_GRID_PAINT_BELOW_DATA` keeps frame plans byte-identical to a panel without a placement. On a `PHASED` panel, or a panel with 3D axes, the placement is stored but not effective: `dvz_axis_grid_paint_state()` reports `effective` false, the grid draws below the data and one warning per axis is logged. Visibility (`dvz_axis_set_grid()`, `dvz_axis_set_visible()`) is independent of placement; a hidden grid draws nowhere and gets its placement back when shown. Grid lines keep their geometry, dashes and caps, have no query capability and do not change picking, layout reserves or DPR scaling. With panel MSAA they draw with the samples of the ordered pass (see **MSAA** below). Placement is a native C API; browser scene calls do not include it yet.
- **Order.** The order is total and stable: `z_layer` ascending, then attachment order. Removing a panel background, border or overlay card renumbers attachment order, composite parents included, without changing the relative order of the rest. `dvz_visual_destroy()` empties a visual in place and renumbers nothing. Semantic composites keep their item and role order inside their attachment.
- **Blending.** Every participant composites source-over with its authored alpha; the alpha mode never reorders it. Alpha 255 replaces the destination and alpha 0 leaves it unchanged. Path joins and GPU dashes keep alpha-once coverage.
- **Scope.** The policy belongs to the panel and is resolved per attachment. Visuals are not mutated, so one visual attached to a `SOURCE` panel and a `PHASED` panel follows each panel's policy there. Clipping and viewports stay per attachment.
- **Eligibility.** Participants follow the paint rules of `dvz_visual_set_paint()`: `OPAQUE` or `BLENDED` alpha with source-over blending, no indexed item-state bank, no depth cue, no volume proxy, and `DVZ_MATERIAL_MODEL_UNLIT` for material-capable families. Emission fails with a diagnostic naming the panel order otherwise; nothing moves silently to another pass.
- **Color pipeline.** Blending follows the figure pipeline: linear light by default, encoded values with `DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND`. The two give different pixels and neither stands in for the other.
- **Queries.** Participants keep the ordinary query routes; the panel-wide refusal used for `dvz_visual_set_paint()` visuals does not apply. The per-visual route scans from the top of the `(z_layer, attachment order)` order. An item query over overlapping opaque participants at equal depth names the last painted one. The multi-visual identity pass still arbitrates on GPU depth, so content whose depth disagrees with paint order has no picking guarantee.
- **Axis scales.** On a panel with a log or symlog axis, participants draw the scaled geometry described in [Per-Axis Scales](../pipeline/TRANSFORM_PIPELINE.md#per-axis-scales). The scale changes where they draw and how images sample, not their order, blending or eligibility. A visual that the scale does not draw is left out of the order.
- **MSAA.** With panel MSAA, the ordered paint pass continues the opaque pass's multisample color target without alpha-to-coverage. The color resolves once, at the end of the last ordered paint pass and before overlays, so overlays stay single-sample. The opaque scene color is a multisample product, and the paint output is its resolved product. WBOIT, depth peeling, EDL and depth-tested blending keep the panel single-sample, and emission reports a warning. `dvz_msaa_supported_scopes()` reports `DVZ_MSAA_SCOPE_SOURCE_PAINT` when a build has this coverage.

3D panels keep `PHASED` unless a caller opts in; depth testing, WBOIT and depth peeling are unchanged.


## Linear Color Contract

Standard alpha blending, order-independent transparency, WBOIT accumulation, revealage, and resolve
passes operate in linear color space. Accumulation targets such as `rgba_f16` store linear color.
WBOIT must not accumulate sRGB-encoded colors.

The final transparent/composited output remains linear until final display or standard image-export
encoding. Alpha, revealage, and transmittance are scalar linear quantities and are not
gamma-corrected.

See [COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md).


## Ordinary Transparent Blending

`DVZ_ALPHA_BLENDED` uses `DVZ_BLEND_SOURCE_OVER` by default. A visual may select
`DVZ_BLEND_ADDITIVE` without changing its render-pass assignment.

Source-over is useful for simple overlays and already-ordered transparent geometry. It is not
order-independent; intersecting or unsorted transparent geometry can show ordering artifacts.
Additive blending is order-independent for finite nonnegative RGB contributions, although the
target format may still saturate.


## Weighted Blended OIT (Active OIT Path)

Weighted blended OIT (McGuire & Bavoil 2013) is the active path for
`DVZ_ALPHA_WBOIT` visuals.

WBOIT is implemented in the active scene -> DRP2 -> runtime stack for ordinary untextured mesh/primitive visuals, textured meshes, points and splats. Point accumulation preserves disc coverage, style and depth cue; textured meshes preserve sampled color, material alpha and depth cue. These families share logarithmic accumulation and resolve in GLSL and WGSL. Pixel/marker, image/labels/glyph, analytic sphere, stroked path/segment/vector and volume WBOIT remain rejected. Item-state styling works under WBOIT for ordinary mesh/primitive and points; textured meshes and splats have no item-state WBOIT variant, and depth peeling excludes item state. Native advanced-effect overrides clear unavailable WGSL sources so backend preflight cannot accept an ordinary shader as a conformant advanced-technique route.

It is selected from lower-level runtime capabilities rather than from a standalone WBOIT flag. The
required ingredients are compatible floating-point render targets, enough color attachments for the
accumulation and reveal targets, color blending support, and the ability to run the accumulation and
resolve passes.

**How it works:**

1. The transparent pass writes to two accumulation targets:
   - `accum`: `rgba_f16` — weighted color accumulation
   - `reveal`: `r_f16` — transmittance accumulation
2. A resolve pass composites the accumulation targets onto the opaque background.

**Properties:**

- No geometry sorting required
- Single extra render pass and two small render targets
- Approximate — ordering artifacts can appear for large overlapping opaque-alpha regions
- Scales to millions of transparent fragments without CPU sort overhead
- Works on hardware with the required floating-point render-target and blending support

The resolve pass is inserted automatically into the `FramePlan` after the WBOIT accumulation pass.


## Depth Peeling

`DVZ_ALPHA_DEPTH_PEEL` uses depth peeling for higher-quality order-independent transparency.

**How it works:**

1. The transparent path peels successive depth layers.
2. The peeled layers are composited in order.

**Properties:**

- More accurate than weighted blended OIT for difficult overlapping transparent geometry
- More expensive than WBOIT because it needs multiple passes
- Capability- and pass-budget-gated

`DVZ_ALPHA_DEPTH_PEEL` is appropriate when WBOIT approximation errors are unacceptable and the runtime can afford the extra passes. Current primitive/ordinary-mesh variants use four fixed dual-peeling iterations; this is a bounded technique, not arbitrary-depth exact OIT. Other families require compatible, coverage-preserving variants before support is declared. Effective-zero-alpha fragments must not consume the peeling budget.


## Deferred Exact OIT

Per-pixel linked-list OIT remains a deferred possible future path. It is not the installed public
alpha mode; use `DVZ_ALPHA_DEPTH_PEEL` for the current explicit higher-quality OIT mode.


## CPU Depth Sort (Deferred Source-Over Fallback)

There is no current scene-managed sorted source-over control. A future fallback could sort items by CPU-visible representative depth:

1. item world positions are read from the CPU-side copy of the position buffer,
2. they are sorted by depth (distance from camera) each frame,
3. the sorted index array is uploaded as a draw-order index buffer.

This fallback is O(N log N) per frame and breaks for intersecting geometry.
For static scenes or scenes where items do not intersect, it can produce acceptable results.


## Volume Visuals

Composite volumes already return opacity-weighted RGB from their internal ray integration. Their ordinary `DVZ_ALPHA_BLENDED` source-over pass therefore uses `src.rgb + dst.rgb * (1 - src.a)`; multiplying source RGB by alpha again would darken the medium. For `DVZ_BLEND_ADDITIVE`, the corresponding equation is `src.rgb + dst.rgb`. Both modes retain source-over alpha. Opaque volume replacement and non-volume blend equations remain unchanged.

Volume visuals use fragment shader ray casting and handle their own internal compositing. Existing sampled-field slice, MIP, and composite routes do not establish WBOIT or depth-peeling support: the current volume shader has no WBOIT accumulation variant, and generic primitive peeling does not preserve volume semantics. Preserve existing bounded volume behavior; advanced geometry/volume transparency integration is deferred beyond v0.4. The nearest-layer scene/volume occlusion approximation remains governed by [OCCLUSION_EFFECTS.md](../implementation/OCCLUSION_EFFECTS.md).


## Interaction With Item-State Highlight

Where a transparent shader variant supports item-state styles, alpha styling must modify effective per-fragment alpha before OIT accumulation. Do not infer item-state support from an ordinary or opaque family variant; unsupported combinations require diagnostics.

Depth-raising or z-bias item-state effects are not meaningful for `DVZ_ALPHA_BLENDED`,
`DVZ_ALPHA_WBOIT`, or `DVZ_ALPHA_DEPTH_PEEL` visuals because normal depth write is disabled in the
transparent pass. If those effects are added later, the scene should diagnose unsupported
transparent-visual combinations.


## FramePlan Structure

For a panel containing both opaque and transparent visuals:

```text
FramePlan (panel):
  RenderNode  — opaque pass  (DVZ_ALPHA_OPAQUE, DVZ_ALPHA_MASK visuals)
  RenderNode  — ordinary transparent pass  (DVZ_ALPHA_BLENDED visuals)
  RenderNode  — WBOIT accumulation pass  (DVZ_ALPHA_WBOIT visuals)
  RenderNode  — OIT resolve pass  (fullscreen composite)
  RenderNode  — depth-peeling passes  (DVZ_ALPHA_DEPTH_PEEL visuals, when present)
  RenderNode  — volume pass  (DVZ_VISUAL_VOLUME visuals)
```

Panels with no WBOIT visuals have no WBOIT accumulation or resolve nodes.
The scene omits unused transparent nodes during frame planning — there is no per-frame overhead
for purely opaque panels.


## Declaring Alpha Mode On A Visual

Alpha mode is a visual-level property, not a per-item property:

```text
dvz_visual_set_alpha_mode(visual, DVZ_ALPHA_WBOIT)
```

It can be changed at any time.
Changing `alpha_mode` marks the visual's render-pass assignment dirty and triggers
a `FramePlan` rebuild for the affected panel.

Per-item alpha is expressed through the item's color alpha channel or an opacity scale.
`alpha_mode` controls the rendering path, not the per-item opacity value.

Blend mode is also a visual-level property:

```text
dvz_visual_set_blend_mode(visual, DVZ_BLEND_ADDITIVE)
```

Changing blend mode invalidates the affected draw pipeline, but it does not create a different
render pass.


## Relationship To Other Documents

| Document | Relationship |
|---|---|
| `pipeline/FRAME_PLAN.md` | render pass split and resolve node in FramePlan |
| `validation/ADAPTATION.md` | exact OIT fallback to weighted OIT; weighted OIT fallback to CPU sort |
| `interaction/SELECTION.md` | highlight alpha multiplier applied before OIT accumulation |
| `semantics/LIGHTING.md` | transparent visuals with PBR shading use the same OIT paths |
| `../semantics/VISUAL_CONTRACT.md` | custom visuals must declare their alpha mode |


## Transparent Output

Transparent capture is opt-in. Native callers select `DVZ_VIEW_FLAGS_TRANSPARENT` on an offscreen view, or `DVZ_FRAME_PLAN_EMIT_TRANSPARENT` when emitting a frame plan. The browser scene selects `transparentOutput: true` at construction. Ordinary output keeps its existing behavior.

- Clear uncovered pixels to transparent black. Compose the complete figure in an associated-alpha floating-point working target, then normalize once at the final output boundary. Resolve supported multisampling before normalization.
- Preserve the working color encoding in product metadata: linear scene color in the ordinary pipeline, encoded scene color in the explicit legacy pipeline. Alpha stays linear in both. Standard capture returns straight sRGB RGBA; a zero alpha byte has zero RGB. Float targets preserve tiny positive alpha.
- For a surviving OPAQUE or MASK fragment, force authored alpha to one after zero-alpha and mask-cutoff rejection, then apply geometric coverage. This does not turn an antialiased edge into a fully covered pixel. BLENDED fragments retain authored opacity. Built-in composite volumes already produce associated color and use a matching source blend convention.
- Identity queries use their own formats and bypass color normalization and alpha-one variants.
- Browser capture returns straight sRGB bytes from the completed presentation frame. Page presentation premultiplies after sRGB encoding. Replacing a working texture on resize must invalidate its dependent final-pass bind group even when the texture id is unchanged.
- Reject unsupported configurations before emission effects or view mutation. The initial contract excludes native window views, GUI overlays and GUI viewport-source use, per-node compatibility emission, and alpha-to-coverage on visual pipelines that enable it. Ordinary MSAA remains available where qualified. Effective additive color draws are rejected for every visual family because their contribution over an arbitrary backdrop cannot be represented faithfully by this straight-alpha capture contract. Ordinary-output additive rendering and internal OIT accumulation remain separate policies.

The contract does not establish support for every visual family or backend. In particular, browser query, alpha-mode, legacy-pipeline and MSAA controls are not all exposed by the current public WASM wrapper; native tests do not establish browser coverage for those cases.
