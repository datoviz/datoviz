# Queries

Queries connect rendered output back to retained scene state. Public pick/probe entry points have been replaced by a unified panel query model.

Use "picking" for identity questions and "probing" for sampled-value questions, but route both through query APIs.

## Model

| Term | Meaning |
| --- | --- |
| Query | One outer-panel-local logical-pixel question about the rendered scene at a coordinate or region. |
| Picking | Query use case that resolves visual/item/group/instance identity. |
| Probing | Query use case that resolves sampled field, image, label, or volume values. |
| Readback | Runtime operation that returns GPU-produced query payloads to scene/application code. |

The core question is: what rendered scene contribution is under this panel coordinate?

## Current API Shape

The current v0.4 API uses:

```c
DvzResult dvz_panel_query_px(DvzPanel* panel, double x, double y, const DvzQueryRequest* request);
DvzResult dvz_panel_query_data(DvzPanel* panel, double x, double y, const DvzQueryRequest* request);
bool dvz_scene_poll_query(DvzScene* scene, DvzQueryResult* out_result);
uint32_t dvz_figure_process_queries(
    DvzFigure* figure, DvzDrp2Runtime* runtime, const DvzCapabilitySnapshot* caps);
DvzResult dvz_panel_query_now_px(
    DvzPanel* panel, DvzDrp2Runtime* runtime, double x, double y,
    const DvzQueryRequest* request, DvzQueryResult* out_result);
```

Check the generated [scene C API](c-api/scene.md) for exact signatures in the current tree.

`dvz_panel_query_px()` takes `DVZ_PANEL_COORD_PANEL_PX` coordinates: logical pixels local to the outer panel rectangle. `DvzQueryResult.panel_position` echoes the same coordinate frame. Convert pointers, plot pixels, and data points with `dvz_panel_transform_point()`; use `dvz_panel_query_data()` when the query point is already in panel data coordinates.

## Result Semantics

| Result field class | Examples |
| --- | --- |
| Request identity | request id, freshness serial, panel id. |
| Status | hit, miss, outside panel, stale/dropped, unsupported target/family/profile, GPU/readback/decode failure. |
| Scene identity | visual id, visual family, item/group/instance/primitive/face/voxel/texel ids where available. |
| Coordinates | framebuffer position, outer-panel-local position, data coordinate, visual-local coordinate, UV/UVW or texel coordinate. |
| Values | scalar, vector, category, text, displayed RGBA, or opaque family payload. |

A miss is not a capability failure. A capability failure is not a background hit.

Read optional fields only when their discriminator says they are present: for example, `has_data_position`, `has_visual_position`, `has_uvw`, `has_depth`, `has_display_rgba`, and `value_kind`. `DvzQueryResult.scale` is a borrowed scene-owned scale; it remains valid only while that scale and its source scene remain alive.

## Target Scopes

`DvzQueryRequest.target` declares the semantic scope requested by the caller. Data-oriented scopes such as `DVZ_SCENE_TARGET_ITEM`, `DVZ_SCENE_TARGET_PIXEL`, and `DVZ_SCENE_TARGET_SAMPLE` are routed to visual-family query implementations when the visual advertises the matching capability.

`DVZ_SCENE_TARGET_GUIDE` and `DVZ_SCENE_TARGET_ALL_RENDERED` are explicit public scopes for guide adapters and whole-rendered-scene requests. They are intentionally deferred in v0.4 RC: Datoviz returns `DVZ_QUERY_STATUS_UNSUPPORTED_TARGET` and echoes the requested target in `raw_target` and `resolved_target`. It does not silently degrade `ALL_RENDERED` into data-only picking when guide picking is absent.

| Scope | Current status | Result behavior |
| --- | --- | --- |
| `DVZ_SCENE_TARGET_ITEM` | Supported for promoted visual families with item capability. | Hit results identify visual family, visual id, item id, link key when present, coordinates, and displayed RGBA when available. |
| `DVZ_SCENE_TARGET_FACE` | Supported for eligible ordinary triangle meshes; native requests can compose multiple meshes. | Hit results identify the winning visual, zero-based base-geometry face and target-specific link key. Combined face-plus-instance identity and sampled/masked mesh queries remain deferred. |
| `DVZ_SCENE_TARGET_PIXEL` | Supported for promoted image-like paths with pixel capability. | Hit results identify the image visual and carry texel/sample value fields when available. |
| `DVZ_SCENE_TARGET_SAMPLE` | Supported for promoted image/field/volume sample paths. | Hit results carry scalar/vector/category payloads and UVW/data coordinates when available. |
| `DVZ_SCENE_TARGET_GUIDE` | Deferred. | `DVZ_QUERY_STATUS_UNSUPPORTED_TARGET`; no visual id or hit payload. |
| `DVZ_SCENE_TARGET_ALL_RENDERED` | Deferred while guide picking is absent. | `DVZ_QUERY_STATUS_UNSUPPORTED_TARGET`; no data-only fallback. |

## Ordered Paint Queries

**Published RC3 (`v0.4.0rc3`).** Rendered paint queries are unsupported. A panel containing visible drawable paint returns `DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY` for supported query targets, including item, object, and face requests. This covers polygon fill/stroke roles and images opted into paint with `dvz_visual_set_paint()`. The diagnostic identifies a paint visual and reports no hit; it does not return an internal triangle ID or fall through to a background visual. It applies to the whole panel, even outside a polygon or inside its holes, and even when the paint role has no query capabilities or uses a fixed controller. Hidden or empty paint, paint with no enabled draw spans, and paint with provably zero effective material alpha do not block a query; for material-shaded geometry, zero opacity or zero base-color alpha removes the whole contribution.

**Development candidate (RC4 work, unreleased).** The current development source composes polygon paint queries on the GPU, natively and in WebGPU. Paint is queried before world content and uses the same order, viewport, clipping and coverage as the visible frame. A hit is the topmost covered region with positive alpha. It reports `DVZ_SCENE_TARGET_ITEM`, the polygon's semantic ID (64-bit) in `resolved_id`, and the fill or stroke role in `visual_id`; internal triangle IDs are never returned. Give the `"fill"` and `"stroke"` roles `DVZ_QUERY_CAPABILITY_ITEM` to make them pickable. If the topmost covering role lacks that capability, the request returns `DVZ_QUERY_STATUS_UNSUPPORTED_TARGET` instead of exposing what lies underneath. A request that no paint covers, such as a hole or empty space, continues to world visuals and returns `DVZ_QUERY_STATUS_MISS` when none answers. The RC3 exceptions for hidden, empty, span-disabled and zero-alpha paint still apply.

The development candidate still returns an explicit unsupported status for the whole panel in these cases:

- an image opted into paint is visible: `DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY`;
- paint uses a fixed controller, or the request needs navigation depth: `DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY`;
- a target other than none, object or item: `DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY`;
- a hit policy other than frontmost: `DVZ_QUERY_STATUS_UNSUPPORTED_TARGET`.

Browser evidence for paint picking currently covers Chrome on Linux only. See [polygon paint and ordering](../how-to/choose-a-visual-family.md#planar-polygons-and-maps).

## GPU Authority

Rendered visual queries are GPU-authoritative. CPU code may queue requests, track freshness, decode GPU payloads, map ids to scene objects, format readouts, and mutate hover/selection state. CPU code must not decide rendered hits or sample retained visual data as a fallback for unsupported GPU queries.

Queries use the visual’s transforms, depth, clipping, visibility and viewport rules. Scientific identity queries use authored base geometry and effective vertex/material alpha, including transparent scalar NaNs. Zero effective alpha writes neither identity nor depth. Hover and selection ALPHA/SCALE/tint decorations do not alter base identity regions, so identity queries do not promise exact decorated-pixel coverage. Style-enabled or depth-cued points, sampled or MASK meshes, and view-dependent LIMB material alpha are explicitly unsupported by this identity profile.

Native frontmost identity requests compose mesh FACE draws and mesh/point/sphere ITEM draws in one shared GPU depth pass. The winning token maps back to its visual and full 64-bit link key. This depth rule does not weight transparent contributions. In RC3, browser identity queries use a single-candidate route and return `DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY` for multiple eligible candidates. The development candidate runs the same shared depth pass in WebGPU.

## Freshness And Delivery

| Use case | Delivery rule |
| --- | --- |
| Hover | Latest request wins; stale results are discarded. |
| Click selection | Result must map to the issuing request or report miss/error. |
| Tool/query helper | Synchronous helper may be used for tests and tools when a runtime is available. |
| Browser/WebGPU | Only the promoted subset is live; unsupported cases must produce explicit diagnostics. |

Queued panel queries are asynchronous: a successful queue call means the request was accepted, not that a hit is already available. Advance rendering and poll `dvz_scene_poll_query()`; use `request_id` and `freshness_serial` to reject superseded hover/readout results.

## Current Support Shape

Support is visual-family and backend specific. The native query implementation is GPU-backed for the active rendered-query families and exposes unsupported status for gaps. WebGPU live routes cover a promoted subset such as point/marker picking, point hover/selection, sphere and mesh selection, and image probing; the development candidate adds polygon paint picking.

Do not assume every visual family supports every target kind, value kind, or result payload.

## See Also

- [Pick items](../how-to/pick-items.md)
- [Probe fields](../how-to/probe-fields.md)
- [WebGPU subset](webgpu-subset.md)
- [C scene API](c-api/scene.md)
