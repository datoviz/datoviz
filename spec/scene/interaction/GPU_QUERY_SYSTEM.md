# GPU Query System

> **Execution Status**
> - **Status:** `ACTIVE IMPLEMENTATION - PUBLIC PICK/PROBE REMOVED`
> - **Updated on:** `2026-09-15`
> - **Purpose:** define the long-term v0.4 scene query architecture: one GPU-only panel query
>   system replacing the separate public pick/probe request model.

This document is the durable design record for the pick/probe overhaul. Current pickup order belongs
in [`../../../agents/now/STATUS.md`](../../../agents/now/STATUS.md).

The v0.4 branch may break API and ABI to get this right. Do not preserve the current pick/probe
surface if it keeps the architecture ambiguous.


## Implementation Status

Updated on 2026-05-30 after the native query executor replacement, public pick/probe removal,
rendered labels-query, first volume slice sample-query slices, and query naming cleanup landed.

Foundation now present in the tree:

1. `DvzQueryRequest`, `DvzQueryResult`, query profiles, query statuses, and value kinds live in the
   public scene headers.
2. `dvz_panel_query_px()`, `dvz_scene_poll_query()`, `dvz_figure_process_queries()`, and
   `dvz_panel_query_now_px()` now use native query pending/result queues. `dvz_panel_query_data()`
   converts data-coordinate query points through the public panel transform helper before queuing.
3. `DvzCapabilitySnapshot` carries query/readback capability fields, and the app layer populates the
   Vulkan-facing readback and integer-format facts available today.
4. `DvzFramePlanCopyDesc` and `dvz_frame_plan_copy_ex()` carry source attachment, origin, extent,
   format, row pitch, rows-per-image, destination offset, and request correlation metadata.
5. `src/scene/query/registry.c` and `src/scene/query/internal.h` define the visual-family registry.
6. Per-family query files now exist under `src/scene/visuals/<family>/query.c` for point, pixel,
   marker, sphere, segment, path, primitive, mesh, image, labels, volume, text, and glyph families.
7. Selection and pinned readout helpers consume `DvzQueryResult` directly.
8. `testing/test_scene_query_source_guard.py` checks that generic query files do not pull in
   visual-family internals or reintroduce pick/probe terminology.
9. Native query processing executes current GPU-backed point-like, pixel, image, and labels query
   paths through visual-family operation tables, with generic orchestration in `src/scene/query/`.
10. DRP2 texture layout validation now accepts `rg32uint` byte sizing.

Current implementation state:

1. `src/scene/query/queue.c` owns native query queues, while `src/scene/query/execute.c`,
   `executor.c`, `readback.c`, and `result.c` own execution/readback/result helpers.
2. `dvz_figure_process_queries()` no longer delegates to `dvz_figure_process_requests()`.
3. `src/scene/request_execute.c` and `src/scene/request_queue.c` have been removed.
4. The visual-family `query.c` files own eligibility, plan build, decode, and readout for current
   native GPU-backed families.
5. Native query does not use the old CPU volume slice probe path. Scalar volume slice sample query
   now renders GPU payloads: `r32uint` returns the scalar baseline, while requested `rg32uint`
   returns scalar plus GPU-computed UVW and derives the voxel/sample id from that GPU coordinate.
   MIP/composite, integer, and RGBA volume samples still return explicit unsupported until exact GPU
   policies land.
6. Labels query is family-owned and now renders through labels query shaders into an `r32uint`
   payload. CPU category lookup and text formatting remain post-GPU readout work.
7. Old public pick/probe APIs and public pick/probe request/result structs have been removed from
   the v0.4 scene API. `examples/c` now uses the query API directly.
8. Scientific query eligibility is capability-driven; the old private compatibility flag has been removed. Private navigation-depth requests use a separate family-owned eligibility hook so visible mesh context can define a control plane without becoming scientifically selectable. They use the same GPU execution path and are consumed internally before public polling.
9. Visual query capability APIs now use query terminology (`dvz_visual_set_query_capabilities()`
   and `DVZ_QUERY_CAPABILITY_*`).
10. The unused CPU point-pick fallback and `DVZ_PICK_TRACE` hook have been removed from scene
    internals.
11. Query hit-policy API now uses query terminology (`DvzQueryHitPolicy`,
   `DVZ_QUERY_HIT_*`, and `dvz_interaction_set_query_hit_policy()`).
12. `scene/query` is the canonical focused test group; the old `pick-probe` test alias has been
   removed.
13. DRP2 and WebGPU parity are not finished: C runtime copy helpers still need full origin/depth and
   multi-output query support. `rg32uint` now has DRP2 fixture and vklite runtime readback coverage;
   two-attachment `2xr32` query execution remains deferred and is not auto-selected.


## Summary

The scene should expose one authoritative question:

> What rendered scene contribution is under this panel coordinate?

The answer is a query result. It may contain identity, visual-family payload, sampled value,
formatted readout, and selection/link metadata, but the hit itself must be determined by the GPU path
that matches rendering. Public `pick` and `probe` entry points have been removed; those words remain
useful only for user-visible semantics such as identity picking or sampled-value probing.

The query system must:

1. force GPU-backed picking/probing for rendered visuals,
2. forbid CPU-side visual hit testing and CPU-side sampled visual fallbacks,
3. keep visual-specific policy in visual-specific files,
4. keep generic query orchestration free of visual-family internals,
5. stay compatible with a future WebGPU backend where practical,
6. expose unsupported capability as an explicit result, never as a silent fallback.


## Non-Negotiable Invariants

1. Rendered visual queries are GPU-authoritative.
2. CPU code may queue requests, track freshness, map GPU-returned opaque IDs to scene handles or
   labels, format readout text, and mutate selection/link state after a valid result.
3. CPU code must not decide rendered hits, reconstruct visual geometry for query-time hit tests, or
   sample retained visual data as a fallback for a failed or unsupported GPU query.
4. Unsupported query precision returns an explicit unsupported/failure status.
5. A frontmost unsupported visual must not silently fall through to a background visual as if the
   background were the semantic hit.
6. Query capability is a visual-family contract, not a caller-side example convention.
7. Visual-specific query code lives under `src/scene/visuals/<family>/query.c` or a sibling
   family-specific file.
8. Generic query code under `src/scene/query/` must not contain visual type switches, direct
   `_attr_index()` calls, or direct access to `visual->field`, `visual->texture`, `visual->volume`,
   `visual->path`, `visual->mesh`, `visual->attrs`, or `visual->buffer`.


## Public API Direction

Replace the public pick/probe split with one panel query API. The exact C signatures may change
during implementation, but the intended shape is:

```c
int dvz_panel_query_px(DvzPanel* panel, double x, double y, const DvzQueryRequest* request);
int dvz_panel_query_data(DvzPanel* panel, double x, double y, const DvzQueryRequest* request);
bool dvz_scene_poll_query(DvzScene* scene, DvzQueryResult* out_result);
uint32_t dvz_figure_process_queries(
    DvzFigure* figure, DvzDrp2Runtime* runtime, const DvzCapabilitySnapshot* caps);
```

An optional blocking helper may exist for tests/tools:

```c
int dvz_panel_query_now_px(
    DvzPanel* panel, DvzDrp2Runtime* runtime, double x, double y,
    const DvzQueryRequest* request, DvzQueryResult* out_result);
```

`dvz_panel_query_px()` uses outer-panel-local logical pixels, the `DVZ_PANEL_COORD_PANEL_PX` frame in
`DvzPanelCoordSpace`. Callers that start from figure pixels, plot pixels, view coordinates, or data
coordinates should convert with `dvz_panel_transform_point()`, `dvz_panel_position_to_data()`, or
`dvz_panel_data_to_position()` instead of duplicating panel geometry math.

The old APIs:

```c
dvz_panel_pick(...)
dvz_panel_probe(...)
dvz_scene_poll_pick(...)
dvz_scene_poll_probe(...)
dvz_figure_process_requests(...)
```

have been removed from the public contract. They should not return as a parallel public model.


## Result Shape

`DvzQueryResult` subsumes the former `DvzPickResult` and `DvzProbeResult` fields. Reserve space for:

1. request id and freshness serial,
2. status and hit/miss flag,
3. panel id and outer-panel-local logical coordinate,
4. framebuffer pixel coordinate,
5. visual id and visual family,
6. raw GPU query profile and payload version,
7. raw target kind and raw id,
8. resolved target kind and resolved id,
9. item, group, auxiliary, instance, face, primitive, vertex, voxel, or texel ids as applicable,
10. link key and link channel when applicable,
11. visual-local coordinate,
12. data coordinate or UVW coordinate,
13. depth or front-to-back order metadata,
14. displayed RGBA when available,
15. value kind: none, scalar, vector, category, text, or opaque family payload,
16. scalar/vector/category fields,
17. label/unit/scale/readout metadata.

For direct color sample queries, `vector[]` is the sampled value in the query shader's working
space. For image and direct-RGBA volume samples this means linear RGBA after any required texture
color-role decode. `display_rgba[]`, when `has_display_rgba` is true, is normalized presentation
sRGB RGBA suitable for UI swatches or readout decoration. Callers must not treat `display_rgba[]` as
scientific linear data.

Statuses should distinguish at least:

1. hit,
2. miss,
3. outside panel,
4. stale or dropped request,
5. no capable visual,
6. unsupported target,
7. unsupported visual family,
8. unsupported query profile or GPU format,
9. GPU execution failure,
10. readback failure,
11. decode failure.

A miss is not a capability failure. A capability failure is not a background hit.


## Query Profiles And Formats

The query format ladder should be explicit and backend-neutral. Preferred profiles:

1. `DVZ_QUERY_PROFILE_U32_R32`: one `r32uint` identity attachment; required baseline if possible.
2. `DVZ_QUERY_PROFILE_U64_RG32`: one `rg32uint` identity attachment; preferred when supported.
3. `DVZ_QUERY_PROFILE_U64_2XR32`: two `r32uint` attachments; future fallback when `rg32uint` is
   absent. It must not be auto-selected until true two-attachment query execution/readback exists.
4. `DVZ_QUERY_PROFILE_UNSUPPORTED`: explicit failure when no acceptable GPU path exists.

Do not use `rgb*` render-target formats for query payloads. Three-component render-target support is
not reliable enough and is awkward for WebGPU parity.

Identity and values should stay separate:

1. identity target: object/visual/item/family ids,
2. auxiliary target: face/primitive/voxel/texel/group ids,
3. value target: scalar/vector/category payload,
4. coordinate target: visual/data/UVW position when needed.

The scene should prefer one query pass per family when possible, but it is acceptable to use an
identity pass followed by a GPU value/readout pass for complex families.


## WebGPU Compatibility Constraints

The query design should avoid Vulkan-only assumptions:

1. use logical Datoviz/DRP2 texture formats, not raw `VkFormat` as the architectural contract,
2. prefer render attachments plus copy/readback over fragment shader storage-buffer writes,
3. avoid native 64-bit integer render-target assumptions,
4. avoid relying on backend primitive-id builtins as the only source of semantic ids,
5. keep WGSL shader variants in the validation path for query fixtures,
6. validate copy row-pitch and format constraints through DRP2 capability data.

Vulkan may still map the logical formats to `VkFormat` internally. The public DRP2/scene contract
should not require callers or scene plans to think in Vulkan enum values.


## Capability Model

`DvzCapabilitySnapshot` needs query-relevant facts, not only coarse render booleans. Add fields or a
nested query capability record for:

1. `supports_readback`,
2. `min_texture_copy_bytes_per_row_alignment`,
3. supported texture formats,
4. supported render-target formats,
5. supported query profiles,
6. max color attachments,
7. max readback size,
8. shader language support for GLSL and WGSL query variants,
9. storage texture support if any later query profile uses it,
10. capability diagnostics naming the missing requirement.

Scene planning should derive visual-family query support from these facts. For example, a 64-bit
item-id request on a runtime that only supports `r32uint` must either choose an explicitly valid
fallback profile or return unsupported.


## FramePlan And DRP2 Needs

The current scene readback path is too narrow. Query readback needs FramePlan nodes that describe:

1. source texture/resource id,
2. source attachment index where relevant,
3. source origin,
4. copy width, height, and depth,
5. logical format,
6. bytes per texel or block,
7. bytes per row,
8. rows per image,
9. destination buffer id,
10. destination offset,
11. total byte size,
12. request id/readback correlation id.

DRP2 already has texture-to-buffer copy and readback submission primitives. The missing work is mostly
scene planning, capability exposure, logical format cleanup, and tests for integer render targets and
multi-output query payloads.


## Source Layout

Target layout:

```text
src/scene/query/
  queue.c
  execute.c
  readback.c
  registry.c
  result.c
  internal.h

src/scene/visuals/point/query.c
src/scene/visuals/pixel/query.c
src/scene/visuals/marker/query.c
src/scene/visuals/sphere/query.c
src/scene/visuals/segment/query.c
src/scene/visuals/path/query.c
src/scene/visuals/primitive/query.c
src/scene/visuals/image/query.c
src/scene/visuals/labels/query.c
src/scene/visuals/mesh/query.c
src/scene/visuals/volume/query.c
src/scene/visuals/text/query.c
src/scene/visuals/glyph/query.c
```

Since the directory already carries the visual family, file names should be short: `query.c`,
`upload.c`, `pipeline.c`, `shader.c`, etc. Avoid redundant names such as `query_point.c` inside
`visuals/point/`.

Generic query files may traverse panel attachments and call registered family ops. They must not know
how image UVs, labels ids, mesh faces, path joins, or volume rays work.


## Internal Operations Contract

A visual-family query operation table should be the boundary between generic query orchestration and
family policy:

```c
typedef struct DvzSceneQueryFamilyOps
{
    DvzVisualType visual_type;
    DvzSceneVisualFamily family;
    uint32_t capabilities;
    bool (*eligible)(const DvzPanelAttach* attach, const DvzQueryRequest* request);
    bool (*build_plan)(DvzQueryBuildContext* ctx, DvzQueryPlan* out_plan);
    bool (*decode)(const DvzQueryDecodeContext* ctx, DvzQueryHit* out_hit);
    bool (*readout)(const DvzQueryReadoutContext* ctx, DvzQueryResult* result);
} DvzSceneQueryFamilyOps;
```

The exact names can change, but the separation must remain:

1. generic queue/freshness lives in query core,
2. generic readback/capability/profile selection lives in query core,
3. family-specific eligibility and payload construction lives in visual-family files,
4. family-specific decode/readout lives in visual-family files,
5. result finalization and public status mapping lives in query core.


## Visual Family Policies

### Points, Pixels, Markers, And Spheres

Initial payload:

1. visual id,
2. item id,
3. optional instance id,
4. optional link key,
5. displayed RGBA.

Markers should eventually use the marker shader's shape/discard semantics rather than broad proxy
bounds. If exact marker query is not implemented, report the exactness limitation explicitly in the
family operation.

### Segments And Paths

Initial payload:

1. item or segment id,
2. group/subpath id when available,
3. optional path distance,
4. displayed RGBA.

Do not build query-time CPU tessellation as the long-term strategy. Stroke/path query should reuse the
same GPU cache or GPU-side generated buffers used by rendering.

### Primitive And Mesh

Initial payload:

1. visual id,
2. instance id when available,
3. primitive or face id,
4. semantic region/group id when available,
5. optional barycentric coordinate,
6. optional visual/world hit position.

Mesh FACE queries may explicitly request `DVZ_QUERY_PROFILE_U64_RG32`. The GPU writes the opaque face token in the first word and the IEEE-754 bits of device-normalized fragment depth in the second; single-visual and composed frontmost queries preserve the winning pair through the shared depth test. Successful results set `has_depth` and `depth` in `[0, 1]`. Existing R32 queries are unchanged. This is a schema payload, not a 64-bit face identity. For the current common transform, camera-projection NDC Z is `2 * depth - 1`; consumers must use the matching projection snapshot for unprojection. No CPU geometry hit reconstruction or sampled-data fallback supplies this depth.
Do not rely solely on backend primitive-id builtins. WebGPU parity and semantic stability are better
served by explicit GPU query metadata buffers or flat attributes that carry face, region, source, and
instance ids.

### Images

Initial payload:

1. visual id,
2. image item id for multi-image visuals,
3. texel or pixel coordinate,
4. UV/data coordinate,
5. displayed RGBA,
6. source value when available through a GPU readout path.

Image query must use the GPU texture or equivalent GPU query pass. Example code should not flip
coordinates or combine separate point-pick/image-probe results.

### Labels

Initial payload:

1. visual id,
2. integer label id,
3. texel coordinate,
4. UV/data coordinate,
5. category label after CPU maps the GPU-returned id.

The GPU must return the raw integer label id. CPU category lookup and text formatting are allowed
after a valid GPU result. CPU sampling of retained labels data is not allowed.

### Volumes

Implementation order:

1. slice query first,
2. MIP query later,
3. DVR/composite query later.

Slice query payload:

1. visual id,
2. UVW coordinate,
3. voxel coordinate,
4. sample id,
5. scalar/vector/category value read by the GPU,
6. displayed RGBA when useful.

Recommended deferred policies:

1. MIP returns the sample that won the maximum-intensity comparison.
2. DVR/composite returns the first opacity-threshold crossing.
3. The default opacity threshold should be configurable; `0.5` is a reasonable first policy.
4. A max-contribution composite policy can be added later as a separate query mode.

Until these semantics are implemented, DVR/composite volume query should return unsupported rather
than a CPU ray or proxy-geometry approximation.

Initial implementation note: scalar slice-mode volume sample query is GPU-backed through rendered
one-pixel integer payloads. The default `r32uint` payload carries the sampled scalar quantized
through the volume value range. Requested `rg32uint` carries the same scalar plus packed
GPU-computed UVW and derives voxel/sample ids from that coordinate after readback. Displayed RGBA,
integer texture formats, RGBA volumes, MIP winner samples, and DVR first-hit policy remain pending.

### Text, Glyphs, And Annotations

Initial payload:

1. object/string/annotation id,
2. optional glyph id later,
3. optional character cluster later.

Glyph-level precision can be deferred. Object-level GPU identity should be the first target.


## Transparency And Compositing

| Rule | Behavior |
| --- | --- |
| Identity pass | When two or more visuals in a world panel can answer, one depth-tested pass draws them all with shared depth. Each visual gets a token range that stays fixed for the request; token 0 is a miss and every query fragment stage discards it. CPU metadata maps the winning token back to its visual, local target and full 64-bit link key; signed scientific IDs keep their unsigned 64-bit bit pattern. If an eligible family has no identity contribution (image, volume, labels, text, glyph), the whole request uses the per-family route. |
| Payload | `DVZ_QUERY_PROFILE_U32` FACE, ITEM and TRIANGLE requests read one token. `DVZ_QUERY_PROFILE_U64_RG32` FACE requests read the token and the winning depth. Every participant and blocker must support the selected payload, or the request returns `DVZ_QUERY_STATUS_UNSUPPORTED_QUERY_PROFILE`. Only `DVZ_QUERY_HIT_FRONTMOST` is supported; other hit policies return `DVZ_QUERY_STATUS_UNSUPPORTED_TARGET`. |
| Blockers | A visible opaque or masked depth-writing visual that cannot answer the requested target draws a reserved blocker token. If it wins, the result is `DVZ_QUERY_STATUS_UNSUPPORTED_TARGET` with `hit = false` and the blocker's `visual_id`. WBOIT content never blocks. Navigation-depth requests take no blockers. A path attachment drawn as `ENVELOPE` has no item identity: it draws a blocker over every pixel its envelope can cover near the request, and a win returns `DVZ_QUERY_STATUS_UNSUPPORTED_REPRESENTATION`. Content in front keeps its own identity. |
| Unsupported coverage | An eligible visual whose current coverage its family cannot evaluate (for example a stroke-styled point) fails the request with the family status and its `visual_id` instead of letting deeper content answer. |
| Textured coverage | Textured-mesh queries sample the texture and apply the shared alpha rule, so cutout holes reach content behind them. They support `r32uint` only, without fragment clips. If the query cannot evaluate that coverage (field stored in a scene buffer, no CPU pixels, instancing, or missing texcoords or normals), a hit on the mesh returns `DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY` with `hit = false`, the mesh's `visual_id` and a warning naming the missing input. It never reports a geometry-only hit. |
| Overflow | Token ranges that exceed the u32 profile (or 24-bit draw-index offsets) return `DVZ_QUERY_STATUS_DECODE_FAILED`. |
| Browser | Browser query packets run the same identity selection, plan and decode, with the readback resolved asynchronously. Requests the identity pass declines keep single-family execution and fail closed on multiple identity candidates. |

Queries on WBOIT, masked and blended visuals return the frontmost covered fragment, as for opaque visuals. A fragment can be selected when it passes family coverage and the shared alpha rule (see [transparency](../semantics/TRANSPARENCY.md)) and is not hidden. No contribution weighting or second pick threshold applies. Hidden, zero-alpha and zero-opacity items add neither identity nor depth.

Scientific identity queries use authored base geometry, vertex alpha and the material alpha factor actually evaluated by the visual family. Flat identity tokens remain independent of interpolated mesh alpha; zero effective alpha produces no identity or depth. Retained scalar colors share visual-upload colorization, including transparent NaNs. Hover and selection display decoration (item-state SCALE/tint) does not alter these base identity regions, so the query contract does not promise exact decorated-pixel coverage. Point and sphere items whose dense item-state alpha is zero render nothing and answer no query. Authored item-state bits survive generated hover/selection synchronization. Style-enabled or depth-cued point profiles and view-dependent LIMB material alpha on untextured meshes remain explicitly unsupported by this identity profile in native and browser queries.

Authored `dvz_mesh_set_fragment_clip()` distances and triangle-constant include-zero flags are identity coverage inputs. FACE/ITEM query geometry expands the same original vertex pairs as color rendering; positive distance survives and exact zero survives only for an inclusive triangle. Clip replacement/clearing changes the static query key, while camera or bank decoration changes retain those authored uploads. Sampled (textured), instanced, dense-state, MASK, peeling, and scene-occlusion clip profiles are explicitly unsupported.

Indexed mesh state-bank words, shared styles, and per-vertex presentation-slot indices are decoration resources and never enter identity query geometry or alpha inputs. The freshness stamp includes which bank is bound and its lifecycle version, so binding, unbinding or destroying a bank invalidates in-flight results, but word updates do not. Render-only OPAQUE/BLENDED/WBOIT transitions on bank-bound meshes preserve these base query inputs; authored material/color/geometry changes still invalidate queries. See [Item State System](ITEM_STATE_SYSTEM.md#indexed-mesh-state-bank).

Retained item interaction refreshes stationary hover after geometry, link mapping, visibility, camera or layout changes. One latest hover request per panel survives mutation bursts; hover styling and plain redraws do not count as query-input changes. Gestures suppress hover and preserve committed selection. Releasing inside the panel queues a fresh hover query without requiring motion; outside release stays suspended. Pointer coordinates remain anchored in figure space across panel-layout changes. Each queued result carries a content/view/identity stamp captured before execution together with the figure query-input revision. A result whose stamp or revision moved polls as `DVZ_QUERY_STATUS_STALE_DROPPED` and never styles hover or selection; stationary hover then queries again once. Item-state styling does not change the stamp. Navigation anchors keep their own pan-anchor validity check, so a navigation-depth result is never dropped by hover freshness. Delayed browser readbacks from older input snapshots are discarded.

Freshness scopes are keyed by panel and request ID. Distinct lifetime IDs do not consume permanent slots: a scope may be reclaimed once no pending or taken request can complete into it. Hosts that remove a request to await GPU readback retain that scope until completion or abandonment, including while a superseded readback remains outstanding. When every slot is live, admission fails without changing existing queues. Navigation-depth requests remain outside these latest-wins scopes.

Do not let WBOIT, depth peeling, alpha blending, SSAO, EDL, bloom, or other postprocess effects
silently redefine query semantics. Each technique must either:

1. declare that ordinary depth/frontmost query semantics still apply,
2. provide a technique-specific query path,
3. return unsupported for the requested query mode.

For blended visuals, a future query mode may support full hit stack or contribution-weighted results.
That should be explicit API behavior, not accidental fallthrough.


## Enforcement

Add a source check that fails if generic query files contain visual-family internals. At minimum,
forbid these patterns in `src/scene/query/`:

1. `DVZ_VISUAL_TYPE_`,
2. `_attr_index(`,
3. `visual->attrs`,
4. `visual->field`,
5. `visual->texture`,
6. `visual->volume`,
7. `visual->path`,
8. `visual->mesh`,
9. `visual->buffer`,
10. `visual->scale` except in result formatting helpers explicitly owned by visual-family code.

Tests should also cover:

1. no CPU fallback when GPU readback fails,
2. unsupported result when the runtime lacks the required query profile,
3. frontmost unsupported visual does not fall through silently,
4. stale request rejection,
5. labels/volume do not read retained CPU data for query hits,
6. WebGPU/WGSL query fixture preflight where possible.


## Existing Code Audit Notes

Current code implications recorded on 2026-05-27:

1. `src/scene/request_execute.c` and `src/scene/request_queue.c` have been removed; public
   pick/probe queue consumption no longer exists.
2. FramePlan copy nodes now carry query readback metadata, but multi-output query attachments and
   broader copy-origin/depth coverage remain incomplete.
3. Current simple-family identity encoding uses the `r32uint` baseline.
4. Labels query still computes UV readout coordinates from retained attrs, but the hit/value payload
   comes from the rendered GPU labels query pass rather than retained-field sampling.
5. Scalar volume slice sample query now uses a rendered GPU query shader. Older CPU ray/box and CPU
   sampled-field query behavior must not return as a fallback.
6. DRP2 already has explicit texture formats, color attachments, texture-to-buffer copies, and
   readback submissions.
7. The scene capability snapshot now has query/readback fields, but scene query planning does not
   yet use them to select profiles or reject unsupported visuals.
8. `r32uint` and `rg32uint` already exist in DRP2 schema/serialization. `rg32uint` readback now has
   fixture and vklite runtime coverage; WebGPU preflight still needs to be hardened before it can be
   treated as a portable path.
9. `DVZ_QUERY_PROFILE_U64_2XR32` is a named future fallback, but no visual family currently builds a
   two-attachment query plan and FramePlan/DRP2 emission does not consume two query readbacks for one
   result. Default profile selection therefore stops after `r32uint` and `rg32uint`.


## Performance Milestones

The reference pressure case is a large indexed mesh with approximately 500,000 vertices, 1,000,000 triangles, and 1,000 semantic parts. Timings are benchmark evidence rather than API promises, and ordinary CI should assert deterministic command, upload, allocation, and freshness invariants instead of wall-clock thresholds. The cross-subsystem schedule is indexed in [`../ROADMAP.md`](../ROADMAP.md#interactive-mesh-performance-milestones).

### v0.4.0 Final: Measurement And Low-Risk Corrections

This work is useful but non-blocking for the release:

1. Split query timing into plan construction, DRP2 emission and validation, backend submission, GPU completion, buffer download, and decode.
2. Retain a reproducible benchmark for repeated mesh ITEM and FACE queries, including first-query static setup separately from steady-state requests.
3. Record derived query vertex count, retained query-resource bytes, geometry upload bytes, submission count, and completed/dropped/coalesced request counts.
4. Investigate an indexed exact-face query path that reuses original vertex and index resources. A primitive-index shader path may be measured as one lowering, but it must not become the sole semantic source of identity where a supported backend cannot provide equivalent behavior.
5. Merge an optimization before v0.4.0 only when it is localized, preserves query results and capability diagnostics, passes native and WebGPU validation appropriate to the path, and has representative before/after evidence.

Do not introduce a temporary mesh-region API, atlas-specific query mode, or second item-state model during this milestone.

### Early v0.5: Asynchronous Interaction Queries

Queued scene queries should cease to synchronously complete GPU work inside the rendering frame. The target behavior is:

1. submission and readback use a bounded ring of retained resources;
2. completion is polled in later frames and may carry one or more frames of latency;
3. freshness remains latest-wins per panel and request scope;
4. obsolete results never mutate hover or selection state;
5. in-flight and per-frame processing limits prevent pointer motion or several request scopes from creating unbounded query work;
6. the explicit synchronous helper remains available for tests and tools rather than defining interactive behavior.

The lifecycle, bounded-capacity, scheduling, generation, teardown, and backend-completion contract is defined in [`../proposals/future/ASYNC_QUERY_EXECUTION.md`](../proposals/future/ASYNC_QUERY_EXECUTION.md).

Mesh-part ITEM queries should reuse the original indexed geometry, part transforms, visibility, and compact part identity defined by [`../proposals/future/MESH_PART_STATE.md`](../proposals/future/MESH_PART_STATE.md). This removes expanded face geometry from ordinary semantic-part interaction, but does not by itself remove submission or readback latency.

### Later v0.5: Exact Composite Identity

Combined part-plus-face identity should be a separate evidence-gated extension. It must preserve the part transform and stable part identity while returning the exact face, define the required query payload/profile and fallback behavior, and avoid making portable ITEM queries depend on exact-face machinery. Indexed primitive identity, query-only expanded metadata, or another lowering may be selected after native and WebGPU measurements; the public result semantics must not expose that choice.


## Remaining Open Work

1. Honor full copy origin, depth, attachment index, row pitch, destination offset, and
   request/readback id in runtime query copies.
2. Support multiple query output attachments/readbacks in one query pass.
3. Implement true `DVZ_QUERY_PROFILE_U64_2XR32` end to end before enabling automatic selection.
4. Add displayed RGBA for volume slice queries only after choosing a wider payload, multi-output
   query, or separate readout pass.
5. Keep MIP and DVR/composite volume sample queries explicitly unsupported until exact GPU
   semantics are specified.
6. Keep fixed-controller eligibility explicit as query policy, not incidental traversal behavior.


## Relationship To Other Specs

1. [`PANEL_QUERY.md`](PANEL_QUERY.md) records the high-level public interaction direction.
2. [`PICKING.md`](PICKING.md) records scene identity requirements that query results must preserve.
3. [`../integration/napari/NAPARI.md`](../integration/napari/NAPARI.md) records downstream payload
   pressure from points, image, labels, mesh/surface, and volume layers.
4. [`../../../spec/drp2/CAPABILITIES.md`](../../../spec/drp2/CAPABILITIES.md) records the DRP2
   capability model that query planning should extend.
