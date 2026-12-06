# Scene Roadmap

Status: informative roadmap distilled from the former `agents/soon` and `agents/later` queues.

This file keeps backlog direction visible without recreating agent queues. Durable contracts remain
in the specialized spec files linked below. If a roadmap item becomes active, update the owning spec
and [../../agents/now/STATUS.md](../../agents/now/STATUS.md), not this file alone.


## Release Proof First

RC1–RC3 are published. RC3 includes the complete 16-chapter course and its recorded package/platform acceptance. `main` is open for RC4 development; no RC4 candidate is frozen. Use [the RC4/final inventory](../../agents/now/RC4_PLAN.md) and [release status](../../agents/now/STATUS.md) for active work. RC4 owns tutorial API freeze and renewed candidate acceptance, the managed Qt provider, scientific 3D composition, scoped WebGPU GTAO parity, composed paint picking and device lifecycle. Final v0.4.0 owns final acceptance, media, reproducible artifacts, citation metadata and publication.

The backlog below is informative pressure, not an active release queue. Optional scene features, showcase polish, GSP Texture2D integration, multi-light support, and broader WebGPU parity must not delay the gates in [`../../agents/now/STATUS.md`](../../agents/now/STATUS.md).


## Visual And Example Backlog

| Topic | Owning spec | Preserved direction |
| --- | --- | --- |
| Point, pixel, marker, symbols | [visuals/POINT.md](visuals/POINT.md), [visuals/PIXEL.md](visuals/PIXEL.md), [visuals/MARKER.md](visuals/MARKER.md), [semantics/SYMBOLS.md](semantics/SYMBOLS.md) | Native target/crosshair marker, reusable `DvzSymbolSet`, built-in/bitmap/SDF/MSDF/SVG symbol sources, exact SDF marker picking, shared symbol/glyph atlas substrate, remaining scalar/grouped/constant attributes, `shift`, data-space sizes, backend-aware point-like lowering. |
| Segment, path, vector | [visuals/SEGMENT.md](visuals/SEGMENT.md), [visuals/PATH.md](visuals/PATH.md), [visuals/VECTOR.md](visuals/VECTOR.md) | Stroke-width-aware picking, path/subpath identity, WGSL stroke lowering, closed paths, dashing, vector heads, SVG import as authoring layer, 3D tubes/ribbons as later families. |
| Bezier and curves | [semantics/GEOMETRY_UTILITIES.md](semantics/GEOMETRY_UTILITIES.md), [visuals/PATH.md](visuals/PATH.md) | CPU tessellation helpers may feed ordinary `dvz_path()` data. Do not add a separate curve visual for the v0.4 baseline. |
| Image and labels | [visuals/IMAGE.md](visuals/IMAGE.md), [visuals/LABELS.md](visuals/LABELS.md), [integration/napari/NAPARI.md](integration/napari/NAPARI.md) | Shader-side scalar lookup, contrast/gamma/opacity, raw label-id probing under panzoom/keep-aspect and large fields, nearest integer labels, napari blend policy, N-D slicing adapter-owned first. |
| Volume | [visuals/VOLUME.md](visuals/VOLUME.md) | Napari-style volume clipping example, MIP validation, opacity/transfer/sample/clipping controls, DVR/MIP picking only after GPU payload semantics are explicit, MPR/isosurfaces/bricking/out-of-core deferred. |
| Sphere | [visuals/SPHERE.md](visuals/SPHERE.md) | Screen-radius support through shared `radius_space`, textured/equirectangular variants, analytic picking payloads, material expansion through shared material layer. |
| Splat | [visuals/SPLAT.md](visuals/SPLAT.md), [proposals/future/SPLATTING_FRAME_PLAN_REQUIREMENTS.md](proposals/future/SPLATTING_FRAME_PLAN_REQUIREMENTS.md) | v0.4 screen-space anisotropic Gaussian splats; v0.5 compute-generated inputs, projected covariance, scalable transparent splatting, and 3DGS compatibility. |
| Orientation gizmo | [proposals/active/CONTROLLER_INSPECTORS_AND_GIZMOS.md](proposals/active/CONTROLLER_INSPECTORS_AND_GIZMOS.md) | Passive axis triad attached to a panel, not transform handles; ordinary mesh geometry in an inset/overlay viewport; controller orientation only. |


## Query And Interaction Backlog

The durable query architecture is [interaction/GPU_QUERY_SYSTEM.md](interaction/GPU_QUERY_SYSTEM.md).
Preserved follow-up direction:

1. keep public interaction centered on `dvz_panel_query_px()` and `DvzQueryResult`;
2. keep rendered visual query authority GPU-only;
3. keep generic query code under `src/scene/query/` and visual policy in family query files;
4. use `r32uint` as the baseline query profile and `rg32uint` as the preferred 64-bit profile;
5. implement two-attachment `r32uint` fallback only end to end before selecting it automatically;
6. defer MIP and DVR/composite volume sample queries until exact GPU semantics are specified;
7. preserve no-CPU-visual-picking tests for readback failure paths;
8. add exact marker, mesh grouped-region and combined face-plus-instance, image alpha/texel, text/glyph/labels, volume ray-hit, and
   hit-policy extensions as separate focused changes.

### Interactive Mesh Performance Milestones

Large semantically partitioned meshes provide the reference pressure test: approximately 500,000 vertices, 1,000,000 triangles, and 1,000 independently interactive parts. These milestones are performance direction, not v0.4 release gates. Query semantics remain owned by [interaction/GPU_QUERY_SYSTEM.md](interaction/GPU_QUERY_SYSTEM.md), asynchronous completion by [proposals/future/ASYNC_QUERY_EXECUTION.md](proposals/future/ASYNC_QUERY_EXECUTION.md), per-part transforms, styling, visibility, and identity by [proposals/future/MESH_PART_STATE.md](proposals/future/MESH_PART_STATE.md), and embedded GUI synchronization by [../architecture/GUI_VIEWPORT_PRESENTATION.md](../architecture/GUI_VIEWPORT_PRESENTATION.md).

| Milestone | Scope | Exit evidence |
| --- | --- | --- |
| v0.4.0 final, non-blocking | Split query and GUI preparation timing into actionable phases; retain reproducible synthetic mesh-query and GUI/tree benchmark scenarios; investigate an indexed exact-face query path without committing to a backend-specific identity contract. | Measurements distinguish query build/emission/submission/readback and GUI callback/widget/viewport costs; deterministic counters cover query geometry and upload shape; any merged optimization has representative before/after evidence and preserves native/WebGPU capability behavior. |
| Early v0.5 | Implement indexed mesh parts with GPU-resident per-part state; use mesh-part ITEM identity for region-style interaction; make query completion asynchronous with latest-wins freshness, bounded in-flight work, and bounded per-frame processing; optimize GUI/tree work only after the split timings identify its owner. | Part-only transform, tint, opacity, visibility, hover, and selection updates do not dirty vertex/index geometry; ordinary part queries do not require face-expanded query geometry; pointer interaction does not synchronously stall the rendering frame; GUI improvements have isolated benchmark evidence. |
| Later v0.5, evidence-gated | Add exact combined part-plus-face identity; consider faster subdraw lowering, part culling, and more advanced visibility handling only when direct multipart measurements cross their documented triggers. | Correctness holds across opaque, transparency, query, surface-capture, native, and WebGPU paths; retained optimizations beat the direct reference path on representative workloads without changing public mesh-part semantics. |

Application-side caching, pointer-rate policy, ontology lookup, and domain-specific face-to-region mapping remain outside Datoviz. Consumers may use them as temporary adaptations, but Datoviz should not add atlas-specific APIs or a second per-region styling mechanism that the mesh-part state model would supersede.


## Techniques, Effects, And Materials

Durable contracts live in:

1. [implementation/GRAPH_TECHNIQUES.md](implementation/GRAPH_TECHNIQUES.md)
2. [implementation/TRANSPARENCY_MSAA.md](implementation/TRANSPARENCY_MSAA.md)
3. [implementation/OCCLUSION_EFFECTS.md](implementation/OCCLUSION_EFFECTS.md)
4. [proposals/active/DEPTH_OF_FIELD_POSTPROCESS.md](proposals/active/DEPTH_OF_FIELD_POSTPROCESS.md)
5. [proposals/promoted/SCREEN_SPACE_EFFECTS_DESIGN.md](proposals/promoted/SCREEN_SPACE_EFFECTS_DESIGN.md)
6. [proposals/active/MATERIAL_LIGHTING_API.md](proposals/active/MATERIAL_LIGHTING_API.md)

Preserved direction:

1. all techniques remain panel-local, default-off retained state expanded into FramePlan graph
   resources and passes;
2. DoF is showcase-oriented postprocess, not a scientific default;
3. outline, edge enhancement, and bloom need explicit identity, composition, export, and scissor
   policy before public API;
4. preserve the implemented material-aware GTAO path, edge-aware denoising, ambient-only consumption, and deterministic resize/panel behavior; further estimator or tuning work requires measured regressions rather than a return to black-overlay SSAO;
5. MSAA hardening should cover sample-count serialization, vklite resolve lowering, sphere
   alpha-to-coverage, and comparison examples;
6. non-volume consumers of volume occlusion should start with primitive or unlit mesh and verify
   graph reads, bind layout, shader variant, and disabled/enabled pixel behavior;
7. material polish should use explicit retained fields and capability resolution, not one-off
   visual-family switches.
8. post-RC1 arbitrary panel and attachment clipping should follow
   [proposals/active/ARBITRARY_CLIP_MASKS.md](proposals/active/ARBITRARY_CLIP_MASKS.md): retain a
   backend-neutral `DvzClip`, start with polygons and holes lowered through stencil, and require
   rendering/query agreement across native and WebGPU paths.


## Runtime, WebGPU, WASM, And Packaging

Durable browser/runtime direction lives in [integration/WEBGPU_WASM.md](integration/WEBGPU_WASM.md) and [../drp2/roadmap/WEBGPU.md](../drp2/roadmap/WEBGPU.md). The implemented experimental compute-to-render slice and its remaining non-portable boundaries are recorded in [proposals/promoted/COMPUTE_GRAPHICS_INTEROP.md](proposals/promoted/COMPUTE_GRAPHICS_INTEROP.md).

Preserved direction:

1. pure WebGPU fixture runner stays in RC validation;
2. WASM work starts from a portable scene/DRP2/WGSL target with native runtime pieces excluded;
3. browser input must become scene/controller calls that emit DRP2 updates;
4. JSON is a debug transport, not the final hot path;
5. component packaging work should add CI profiles, out-of-tree consumer smokes, and component-owned
   header install sets before tightening package boundaries;
6. minimal DRP2 synchronization should cover compute-written resources consumed by render passes
   before the particle-advection gallery proof is treated as release evidence.


## Text And Layout Backlog

Durable contracts live in [semantics/TEXT.md](semantics/TEXT.md) and
[implementation/TEXT_SHAPING_ATLAS.md](implementation/TEXT_SHAPING_ATLAS.md).

Preserved direction:

1. keep `DvzText*` as the semantic public text surface and `dvz_glyph()` as lower-level rendering;
2. wire axes, colorbars, legends, and readouts to semantic text;
3. finish data/world placement, depth policy, DPI and scissor validation;
4. keep deterministic bitmap text available for tests and diagnostics;
5. make FreeType/HarfBuzz optional but preferred for production quality;
6. move atlas requests from codepoints to `(font face, glyph id)`;
7. add diagnostics for missing glyphs, fallback renderer, atlas capacity, and malformed UTF-8;
8. keep Slug-style vector text and equation/MicroTeX support optional.


## Post-v0.4 Structural Work

Do not let these delay `v0.4.0` unless they fix a release blocker:

1. split remaining large scene emission, JSON export, constructor/allocation, dirty-state, and
   teardown helpers;
2. keep request/query execution generic and move visual-family policy behind operations tables;
3. move DRP2 trace fingerprint normalization into DRP2 diagnostics;
4. add out-of-tree package-consumer tests before tightening installed headers;
5. migrate only low-risk single-frame graphics tests into shared fixtures;
6. add resource-capacity accounting, in-process thread workers, and reporting polish only after
   process sharding remains stable;
7. avoid mixing broad mechanical refactors with new visual families or API expansion.


## Post-v0.4 Interoperability

The future interoperability architecture is [proposals/future/INTEROPERABILITY_ARCHITECTURE.md](proposals/future/INTEROPERABILITY_ARCHITECTURE.md). It preserves external-frame and external-data inputs, transparent output targets, hosted applications, remote and timed sources, semantic scene interchange, integrated queries, provider transports, application ecosystems, and mobile/XR/console/TV pressure without making them v0.4 requirements.

Use this priority order after v0.4.0 unless a concrete user task changes it:

1. Audit the implemented camera, viewport, render-thread handoff, request-frame, image-update, resize-generation, transparent-capture, visibility, lifecycle, and diagnostic primitives.
2. Prove a deterministic asynchronous copied-CPU frame presenter, one copied-array processing recipe, and one transparent CPU compositor without a new public ABI.
3. Stabilize only the camera, request, frame, ownership, scheduling, color, identity, and lifecycle concepts shared by multiple proofs.
4. Add depth, IDs, provider-assisted queries, GPU transports, media, remote operation, and semantic export only through separately promoted evidence gates.
5. Define provider discovery, packaging conventions, and conformance only after independently maintained providers exist.


## Long-Horizon Rendering

Future unified ray rendering should remain compatible with the active scene -> FramePlan -> DRP2
boundary. The first practical path should be compute raymarching, not hardware ray tracing.

Low-regret preparation:

1. keep `DvzSampledField` common across images, slices, labels, and volumes;
2. make scale/colormap realization a shared transfer resource rather than visual-private CPU-expanded
   texture data;
   this also covers the current point/pixel scalar-color fallback, where retained scalar color is
   CPU-expanded to RGBA until shader-side scalar lookup lands;
3. keep query results spatial and typed, including world/data coordinates and sampled values;
4. leave room for panel-level renderer or technique selection;
5. keep frame-plan outputs explicit: color, depth or hit distance, ids, values, and auxiliary
   request products;
6. keep hardware ray tracing APIs out of public scene contracts until compute raymarching validates
   the abstraction.
