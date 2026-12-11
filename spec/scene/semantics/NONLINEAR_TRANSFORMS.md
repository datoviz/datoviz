# Non-Linear Coordinate Transforms

Status: the scene-managed `POLAR` projection runs on the CPU in F64; see [Coordinate Transform Stage](../pipeline/TRANSFORM_PIPELINE.md#coordinate-transform-stage), which wins over this page where they differ. Other entries, GPU projection pre-passes and `dvz_projection_register()` are deferred; for them, CPU-side pre-projection remains the supported pattern.

This document defines how the scene layer handles non-linear coordinate projections
such as geographic projections and polar coordinates.


## Scope

The `pipeline/TRANSFORM_PIPELINE.md` covers the affine normalization and panel-transform stages.
This document covers transforms that are non-linear in data space — projections that
cannot be expressed as a matrix multiply.

Examples:
- geographic projections: Mercator, equirectangular, orthographic globe
- polar coordinates: (θ, r) → (x, y), with the angle on X and the radius on Y; this is the native `POLAR` projection
- custom nonlinear spatial axes; log and symlog 2D axes are native, see [Per-Axis Scales](../pipeline/TRANSFORM_PIPELINE.md#per-axis-scales)
- custom user-defined projections


## v0.4 Path: CPU-Side Projection

In v0.4 non-linear projections are applied on the CPU before upload.

The user projects their data positions into the scene's Cartesian data space
before passing them to the visual:

```text
// user-side, pseudocode
xy = mercator_project(lon_lat)       // CPU, F64
dvz_visual_set_positions(visual, xy) // upload projected positions
```

The scene then applies its normal affine normalization and panel transform pipeline.
No scene-layer API is needed for v0.4 projection support.

This approach is simple, has no shader complexity, and works correctly with the
existing F64 precision policy (projection in F64, downcast at UploadNode).

The v0.4 public API should not expose a projection setter or attachment field that accepts
nonlinear transform parameters but has no effect. The ABI preparation is instead append-only:
growable descriptors such as `DvzVisualAttachDesc` carry `struct_size` and `flags`, unknown flags
are rejected, and future transform fields can be added without changing the default v0.4 Cartesian
behavior.


## Deferred Future Path: GPU Projection Compute Pre-Pass

For large datasets where CPU re-projection on every data update is expensive,
or where the projection must respond to runtime parameters (e.g., globe rotation),
the future scene-managed path should support a GPU projection compute pre-pass. This section is a
design direction, not a v0.4 public API contract.


### Model

The panel declares a non-linear projection:

```text
dvz_panel_set_coord_transform(panel, &transform_desc)  // type = DVZ_COORD_TRANSFORM_MERCATOR
```

This is future API direction only. It is not an installed v0.4 symbol.

When a non-affine projection is set on a panel, the scene:

1. allocates a **persistent derived position buffer** for each visual in the panel,
2. inserts a `ComputeNode` into the `FramePlan` before the render pass,
3. the `ComputeNode` reads the raw position buffer and writes projected positions
   into the derived buffer,
4. the render pass reads the derived buffer instead of the raw position buffer.

The affine pan/zoom panel transform uniform continues to operate on the projected
positions in the render shader, as usual.


### When The Compute Pre-Pass Runs

The compute pre-pass is a **persistent derived resource**.
It runs only when:

1. the source position data is marked dirty (new data upload), or
2. the transform parameters are marked dirty (e.g., `dvz_panel_set_coord_transform` called
   with new parameters).

Pan and zoom updates never trigger the compute pre-pass.
They update only the panel transform uniform, as for affine projections.

This means re-projection cost is paid only when data or projection parameters actually
change — not every frame.


### FramePlan Structure

```text
FramePlan (panel with non-linear projection, positions dirty):
  UploadNode    — raw position data
  ComputeNode   — project raw positions → derived position buffer
  RenderNode    — render using derived position buffer + affine panel transform

FramePlan (panel with non-linear projection, pan/zoom only):
  RenderNode    — render using cached derived position buffer + updated panel transform
```

The `ComputeNode` is omitted when neither positions nor projection parameters are dirty.


### Built-In Projections

The following projections are candidate built-in compute shaders for the deferred scene-managed
path:

| Name | Description |
|---|---|
| `DVZ_COORD_TRANSFORM_MERCATOR` | web Mercator (EPSG:3857) |
| `DVZ_COORD_TRANSFORM_EQUIRECTANGULAR` | equirectangular (plate carrée) |
| `DVZ_COORD_TRANSFORM_ORTHOGRAPHIC_GEO` | orthographic globe |
| `DVZ_COORD_TRANSFORM_POLAR` | polar (θ, r) → (x, y); installed on the CPU path, see [Coordinate Transform Stage](../pipeline/TRANSFORM_PIPELINE.md#coordinate-transform-stage) |

Additional built-in projections may be added without breaking the contract.

**Parameter layout** — indices into `DvzCoordTransformDesc.params[8]` for each built-in transform:

| Projection | params[0] | params[1] | params[2] | params[3] |
|---|---|---|---|---|
| `MERCATOR` | center_lon | center_lat | — | — |
| `EQUIRECTANGULAR` | center_lon | center_lat | scale_x | scale_y |
| `ORTHOGRAPHIC` | center_lon | center_lat | — | — |
| `POLAR` | theta_offset | theta_direction | r_origin | — |

All unused entries are zero-initialized. Geographic coordinates are in degrees; angles in
radians. Entries 4–7 are reserved for future use.

**Per-visual projection overrides** are not supported in v0.4. All visuals in a panel share
the panel's projection. Per-visual projection would require separate transform pre-passes per
visual and is deferred to v0.4+.


### Custom GPU Projections

Deferred: `dvz_projection_register()` does not exist. The sketch below describes the deferred GPU path only.

A user-supplied compute shader can be registered as a named projection:

```text
dvz_projection_register(scene, "my_proj", compute_shader_src, &param_layout)
```

The compute shader receives the raw position buffer, the projection parameter block,
and writes to the derived position buffer.
The scene inserts it into the `FramePlan` using the same mechanism as built-in projections.

This uses the same compute shader registration infrastructure as custom visual families
(see `integration/CUSTOM_VISUALS.md`).


### Interaction With Picking

On the native `POLAR` path, item queries draw the attachment's projected geometry on the GPU, like the draw. A CPU test of the polar clip region makes a query outside the drawn region miss. Attachments that are unsupported or over their derived-geometry budget draw nothing and are not queried. Generated guides are not queryable.

The rest of this section applies to the deferred GPU pre-pass only. The picking compute shader reads the same derived position buffer used by the render pass.
Pick coordinates are screen-space and are already consistent with the projected positions.
No special handling is needed for non-linear projections in the picking path.


### Interaction With Axes

Axes draw ticks and labels in data space.
For non-linear projections, axis tick positions must be projected before display.
The axes layer is responsible for generating tick positions in data space and passing
them through the same projection as the visual data.

The interaction between non-linear projections and axes is deferred to the axes spec.


## Relationship To Other Documents

| Document | Relationship |
|---|---|
| `pipeline/TRANSFORM_PIPELINE.md` | this document extends the pipeline for non-affine stages |
| `pipeline/FRAME_PLAN.md` | projection ComputeNode in FramePlan |
| `pipeline/RESOURCE_MODEL.md` | derived position buffer as persistent compute-derived resource |
| `pipeline/INVALIDATION_AND_CACHING.md` | projection dirty scope: source positions or parameters |
| `integration/CUSTOM_VISUALS.md` | custom compute shader registration |
| `semantics/AXES.md` | tick projection for non-linear panels |
