# Matplotlib-Compatibility Findings For RC4

Status: local implementation approved and started, 2026-12-07. The refined plan and addendum are recorded below. Optional scope and release publication remain separate decisions. See [the execution plan](#rc4-execution-plan) and [the RC4 inventory](RC4_PLAN.md#matplotlib-compatibility-and-large-data-performance).

Source: the VisPy2 Matplotlib-compatibility study (branch `research/matplotlib-compat` of vispy2, worktree `vispy2-mpl-compat`, directory `experiments/matplotlib_compat/`). It renders existing Matplotlib figures through Datoviz rc3 (`v0.4.0rc3` wheel) and compares them with Matplotlib's Agg output, using:

- per-column data-extent checks;
- ink-masked pixel diffs before and after pan, zoom and 3D rotation;
- RTX 5090 and Intel iGPU benchmarks.

The issue IDs (U9–U25) match `experiments/matplotlib_compat/UPSTREAM_ISSUES.md` in that worktree.

The study findings below were observed on **rc3**. Its original performance expectations and acceptance suggestions are proposals; the audited execution section qualifies or supersedes them. `main` was **not** re-tested unless stated. Before fixing, first reproduce each issue on `main`: some stroke-path work landed after rc3 and may affect U22 (`0840010b8` "Bound round path joins and skip duplicate derived edges", `b5401cfd1` "exclude endpoint disks from stroked paths").

## Why it matters

VisPy2 will route Matplotlib data artists (lines, scatters, images, meshes, 3D) to Datoviz. Matplotlib then draws only axes, text and legends. That works today, with no silent errors on the 32-figure corpus, but only because the bridge works around the issues below. Some workarounds cost correctness margins or performance:

- On an RTX 5090, measurements suggest that large visuals are limited by host-memory vertex fetch (PERF1); actual allocation properties still need to confirm that explanation. A 1e7-point scatter costs 23 ms per frame and a 1e7-sample line drawn as segments costs 143 ms, both at about 9–11 GB/s of vertex data read per frame.
- Segments and paths are expanded on the CPU to 4 vertices per item with every attribute duplicated (PERF2). That multiplies memory, upload time and per-frame bandwidth by about 4.75 for segments.
- Images, small scatters and 3D point clouds are fast: 1.0–5 ms per frame up to 1e6 elements.

Priority order:
- **P1** hides or corrupts data silently.
- **PERF** is performance or memory with large measured impact.
- **P2** is wrong output that should at least fail loudly.
- **P3** is a missing capability that blocks acceleration of whole artist classes.
- **P4** is documentation or API.

## P1: data silently hidden

### U22: stroked `dvz_path` truncates single-sample spikes at high vertex density

- **Symptom.** A 1e6-sample line with one sample at −25 (baseline noise of about ±1) draws the spike only down to −10. At 1e5 samples it reaches −14; at 1e3 it is exact.
- **Scope.** All join styles (round, miter, bevel) and stroke widths up to 3 px are affected.
- **Exact alternatives.** `dvz_segment` and the unstroked line strip draw the full extent.
- **Detection.** A per-column check of the lowest and highest ink pixel per column against Agg caught it; whole-image pixel means did not (the mean difference was 0.6/255).
- **Why it matters.** This is the worst class of bug for scientific use: an outlier, artifact or event spike disappears without any warning.
- **Bridge workaround.** Polylines with more than 2 × (figure width in px) vertices are drawn as `dvz_segment` visuals. This is exact but slow: on an RTX 5090 a 1e6-sample line costs 17 ms per frame and 1e7 costs 143 ms. The cost comes mostly from PERF1 and PERF2, not from the segment shader.
- **Acceptance test.** Draw a polyline of N samples in a panel 800 px wide:
  - flat noise of ±0.01, one sample at index N/2 set to −0.8;
  - N in {1e3, 1e5, 1e6}; join in {round, miter, bevel}; width in {1, 2, 3} px.
  - Pass if the lowest ink pixel in the spike's column reaches the spike's ideal pixel row within 1 px, the same as for `dvz_segment`.
- **Performance follow-up, after the fix.** Measure stroked-path frame time at 1e6–1e8 vertices against segments. If the stroked path is much cheaper, that makes dense lines viable without CPU decimation.
- **Not checked.** The cause. A plausible hypothesis, unverified: join or miter geometry computed from sub-pixel segment directions collapses at sub-pixel vertex spacing.

### U11: one NaN vertex in a `dvz_path` erases the neighbouring segments

- **Symptom.** In the polyline x = 0..10 (11 points) with a NaN at x = 5, the gap spans x ∈ [3, 7] instead of [4, 6].
- **Why it matters.** Matplotlib uses NaN and masked values as the gap convention, so valid data next to a gap disappears.
- **Bridge workaround.** Split at NaN on the CPU and use `dvz_path_set_subpaths`, which is exact.
- **Fix.** Either drop only the segments that touch the NaN vertex, or reject NaN loudly and document subpaths as the gap mechanism. Both are acceptable; the silent widening is not.
- **Acceptance test.** 1 NaN in 11 points gives a gap of exactly [4, 6]. Also test a NaN at the first and last vertex, and two consecutive NaNs.

## PERF: performance and memory (measured on an RTX 5090)

### Measurements

The measurements come from `results/bench_full_r2_le1e7.json` and `results/bench_full_r3_le1e7.json` (rc3) and `results/bench_full_fix8f8e_r1_le1e7.json` (`8f8e172a6`), all in the vispy2 worktree:

- **Device.** RTX 5090, driver 595.112.07, Linux. The GPU also drives the desktop.
- **Frame time.** Offscreen, waited with `dvz_device_wait`.
- **Memory.** GPU memory from `nvidia-smi`; process RSS before the visual is built and after the first frame.
- **Repeatability.** Runs r2 and r3 agree within 3 %.

| Workload | Frame (ms) | Estimated bytes read per frame | Implied rate | GPU memory growth | RSS growth per element |
| --- | --- | --- | --- | --- | --- |
| Scatter 1e6 | 4.9 | 20 MB | 4.1 GB/s | +103 MB | 242 B |
| Scatter 1e7 | 23.2 | 200 MB | 8.6 GB/s | +86 MB | 96 B |
| Line 1e6 (segments) | 16.8 | 152 MB | 9.0 GB/s | +103 MB | 710 B |
| Line 1e7 (segments) | 143.8 | 1520 MB | 10.6 GB/s | +103 MB | 532 B |
| Recording 64×30k (segments) | 33.4 | 292 MB | 8.7 GB/s | +77 MB | 518 B |
| Recording 384×30k (segments) | 164.0 | 1751 MB | 10.7 GB/s | +76 MB | 541 B |

- **Bytes per frame.** Points: the uploaded attribute bytes (20 B per point). Segments: the CPU stroke-quad cache size, 152 B per segment (see PERF2).
- **GPU memory growth** is about 80–100 MB across these workloads. That supports the host-placement hypothesis, but the counters alone do not identify each allocation’s memory type.
- **Same anomaly on the iGPU.** In an earlier run, the Intel iGPU drew the 1e6-sample line faster (9.4 ms) than the RTX 5090 (16.8 ms). That fits PERF1: the iGPU reads system RAM natively, while the discrete GPU reads it over PCIe.

### PERF1: visual vertex and storage buffers are allocated in host-visible system memory

- **Source evidence** (rc3, unchanged on `main`):
  - Visual vertex and storage buffers are created with `DVZ_DRP2_BUFFER_USAGE_COPY_DST` (`src/scene/runtime/upload.c:257` and `:405`).
  - `_vklite_buffer_alloc_flags` (`src/drp2/backend.c:62`) maps any `COPY_DST` usage to `DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE`.
  - `dvz_allocator_buffer` (`src/vk/memory.c:372`) turns that into `VMA_MEMORY_USAGE_AUTO_PREFER_HOST` with `VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT` required.
  - This policy favours host memory. Actual placement must be queried: discrete GPUs can also expose memory that is both HOST_VISIBLE and DEVICE_LOCAL, for example through ReBAR.
- **Measured evidence.**
  - GPU memory does not grow with data size.
  - Large workloads read a constant 9–11 GB/s whatever the visual type, consistent with PCIe reads of host memory.
  - Device-local VRAM bandwidth is about 1.8 TB/s on this GPU.
- **Expected gain** (hypothesis, not measured). Vertex-fetch-bound frames at 1e7 elements should become many times faster: 23 ms (points) and 143 ms (segments) are dominated by PCIe reads. Mapped memory also counts in process RSS, so the RSS figures above should drop too.
- **Fix.**
  - Allocate visual buffers device-local and upload through the existing staging path (`src/drp2/transfer.c:292` already creates a host-visible staging buffer).
  - Request host access only for buffers that are actually mapped (`MAP_WRITE` and `MAP_READ`), not for `COPY_DST`.
  - Keep host-visible placement for small or very frequently updated buffers (uniforms, per-frame data), or use device-local host-visible (ReBAR) memory when available.
  - Integrated GPUs (UMA) must stay as fast as today.
- **Acceptance tests.**
  - Inspect destination allocation properties directly; use GPU heap growth only as supporting evidence with tolerances and staging accounted for.
  - Waited frame time for a static 1e7-point scatter, and for 1e7 segments, drops substantially. Use `dvz_device_wait` timing and record before and after.
  - Upload and update APIs (`dvz_visual_set_data`, partial updates, `dvz_sampled_field_update_from_array`) keep their semantics. Measure the time of a 1 % range update before and after, because staging adds a copy.
- **To confirm on the GPU before fixing.** Query the memory type actually chosen for a visual's vertex buffer (VMA allocation info, or a debug log), on NVIDIA and on an iGPU. The VisPy2 study will run this check and record the result here.
- **Root cause** (source reading):
  - The DRP2 vklite `WRITE_BUFFER` command outside a frame (`_vklite_write_buffer`, `src/drp2/transfer.c:412`) calls `dvz_buffer_upload` → `dvz_allocator_copy_to`. That is a direct map-and-memcpy into the destination buffer, which only works if the destination is host-visible.
  - To keep that path valid, `_vklite_buffer_alloc_flags` makes every `COPY_DST` buffer host-accessible, and `dvz_allocator_buffer` then forces `AUTO_PREFER_HOST` with `HOST_VISIBLE` required.
  - Texture writes and in-frame buffer writes already use staging (`_vklite_create_staging_buffer`; `_vklite_record_buffer_write` uses `vkCmdUpdateBuffer` up to 64 KiB, staging above). So staging exists, but the main buffer upload path bypasses it.
  - In WebGPU, whose model DRP2 follows, `COPY_DST` only means "can be the destination of a write or copy". It implies nothing about memory placement, and `writeBuffer` is implemented with staging.
  - v0.3.5 did this correctly: vertex and storage buffers defaulted to `VMA_MEMORY_USAGE_GPU_ONLY` and were uploaded through a CPU-only staging buffer, with only explicitly mappable buffers in `CPU_TO_GPU` memory (`src/resources_utils.h:141` at `v0.3.5`). v0.4 rc3 is a regression on this point.
- **Design notes for the fix.**
  - Separate *usage* (what operations a buffer supports) from *placement* (where its memory lives). Placement should default to device-local for every GPU-read buffer. It becomes host-visible only for buffers that are explicitly mapped, or for small buffers rewritten every frame.
  - VMA already provides the right policy: `VMA_MEMORY_USAGE_AUTO` with `HOST_ACCESS_SEQUENTIAL_WRITE | HOST_ACCESS_ALLOW_TRANSFER_INSTEAD`. It uses device-local host-visible memory (ReBAR) when available, and otherwise tells the caller to stage. `DVZ_ALLOC_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD` already exists in `src/vk/memory.c` but is unused on this path.
  - Use a reusable staging ring or pool, not one staging buffer per write. Batch the copies of one upload pass into one command buffer, and chunk writes larger than the staging capacity.
  - **The placement fix needs no DRP2 protocol change.** DRP2 `CreateBuffer` carries only `{id, size, usage}`, and `spec/drp2/COMMANDS.md` defines `usage` as allowed usages, as in WebGPU. The vklite backend can stop deriving placement from `COPY_DST` on its own.
  - **Public update-frequency intent is already available.** Source inspection found `dvz_visual_set_attr_mutability`, with `DYNAMIC` as the existing default, plus `STATIC` and `STREAMING`. Reuse it instead of the study's earlier second-enum/STATIC-default sketch.
    - These are advisory frequency declarations; allowed updates, ownership and frame contents stay unchanged. Backend placement remains an internal policy. Explicit mapping requirements take precedence.
    - Dense attributes own their declaration. A shared scene buffer must not inherit whichever consuming visual happens to emit first. Sampled-field and shared-buffer declarations need a separate bounded design if measurements require them.
    - Placement repair does not require a DRP2 wire revision. If a wire hint is later justified, use the existing values and DYNAMIC default, explicit versioning/capability handling, and old/new reader tests. Do not append fields to fixed binary command bodies silently.
    - Preserve UMA and frequent-update performance through measurement. Persistent mapping, rotating backing and asynchronous standalone transfers are separate implementation choices, not promises implied by the hint.
- **Regression tests** (required: this hit every visual and is invisible to pixel tests and to UMA or llvmpipe CI):
  1. **Policy unit test**, which runs anywhere. Table-test the backend usage → allocation-flag mapping:
     - `COPY_DST|VERTEX`, `COPY_DST|STORAGE` and `COPY_DST|INDEX` must not request host access, or must request it only with transfer-instead allowed;
     - `MAP_WRITE` gets sequential-write host access;
     - `MAP_READ` gets random host access.
  2. **Placement test**, which runs on every Vulkan device in the test matrix. Build a scene with a point, a segment, a path and a mesh visual, upload, render one frame, then read each visual buffer's `VkMemoryPropertyFlags` through a test-only DRP2/vklite query. Assert `DEVICE_LOCAL` on discrete and integrated GPUs. On CPU devices such as llvmpipe, record the result and skip the assertion. This original blanket assertion is superseded by the hint- and device-specific matrix below.
  3. **Budget test**, which runs where `VK_EXT_memory_budget` is available. Upload a known amount of point data and record destination and staging allocations, peak/settled heap counters and reclamation. Exact heap deltas and zero host growth are not valid hard gates; see the audited tests below.
  4. **Upload semantics tests for the new staging path:**
     - initial upload;
     - partial range update;
     - a write while frames are in flight (borrowed command buffer);
     - a write larger than the staging capacity, which must be chunked;
     - many small writes in one frame;
     - readback equal to the input for each case.
  5. **Physical-GPU performance gate**, run on the NVIDIA lane before each RC rather than in hosted CI. A static 1e7-point scatter and 1e7 segments must not read vertex data at PCIe rates (about 10 GB/s here). Record the waited frame time and bytes per frame in the interaction-latency benchmarks (`spec/testing/INTERACTION_LATENCY.md`), with a threshold set from the post-fix baseline.

### PERF2: segment and path visuals expand every item on the CPU into 4 vertices with duplicated attributes

- **Source evidence.**
  - `_stroke_quad_segment_cache_rebuild` (`src/scene/visuals/stroke/quad.c:165`) allocates 4 vertices and 6 indices per segment.
  - Each vertex copies `position_start` (12 B), `position_end` (12 B), `color` (4 B) and `line_width` (4 B).
  - That is 152 B per segment against 32 B of input, about 4.75×. `DvzStrokeQuadGpuCache` is in `src/scene/core/_scene.h:1668`.
  - Paths use a larger per-vertex cache (`DvzPathStrokeGpuCache`: prev, start, end, next, colour, width, flags and distance per vertex).
- **Measured.**
  - Process RSS grows by about 530 B per segment at 1e7 segments: source arrays, the CPU cache, and the host-visible GPU copy (PERF1).
  - With the U25 fix, the first frame of 1e7 segments still takes 2.4 s, against 0.28 s for 1e7 points.
- **Fix.**
  - Draw segments as instanced quads: one instance per segment, with the 4 corners generated in the vertex shader from `gl_VertexIndex`.
  - Read the original per-segment attributes directly, with no CPU cache and no index buffer.
  - Consider the same for path strokes, with neighbour points read from a storage buffer.
- **Expected gain** (hypothesis). About 4.75× less memory and per-frame bandwidth for segments, and no CPU rebuild on first frame or update.
- **Acceptance tests.**
  - Preserve cap geometry, coverage, depth and query IDs with justified backend/AA tolerances; use pixel identity only for deterministic same-configuration comparisons.
  - RSS growth per segment close to the input size (plus one device copy once PERF1 is fixed).
  - First-frame time for 1e7 segments well under 1 s.

### PERF2b: dense-line policy (proposal, discussed with the maintainer 2026-12-07)

- **Problem.** High-quality stroked lines get expensive at high vertex density. On rc3 a 1e8-sample line costs 1.38 s per frame and 24 s for its first frame (RTX 5090). Most of that is PERF1 and PERF2, not the stroke shader.
- **Principle: no silent cap.**
  - Never drop or skip vertices to bound cost. That is the U22 failure mode: data disappears without notice.
  - Never switch rendering mode implicitly. Cost should be visible, and the caller decides. This matches the explicit update-hint decision.
- **Default.** Keep the stroked, antialiased line as the default mode.
- **Density warning.**
  - Log one warning per visual when vertex density is high.
  - Measure density as vertices per pixel along the panel's dominant axis, not raw vertex count: 1e6 vertices over 4000 px is fine, over 400 px it is wasteful.
  - The warning states the measured density and names the cheaper modes below.
  - Set the threshold only after PERF1 and PERF2 are fixed, from measurements on discrete and integrated GPUs. Today's costs are inflated by host-memory vertex fetch and 4.75× CPU expansion, so a threshold set now would bake that in.
- **Explicit cheaper modes**, chosen by the caller:
  1. **Thin raw line** (1 px unstroked line strip).
     - The cheapest proposed mode. In the reported U22 fixture the unstroked strip drew the full spike; portable raster coverage still needs native/WebGPU tests.
     - It is aliased, which barely shows above about one vertex per pixel.
     - Limitations: width is fixed at 1 px, against about 2 px for Matplotlib's default line. Wide raw lines need Vulkan `wideLines` and do not exist in WebGPU, so they are not portable.
  2. **Min/max envelope per pixel column** (M4-style reduction).
     - Retains selected per-column extrema for an explicitly supported series subset. It changes the representation and does not preserve every local extremum or exact stroked appearance. Output can be O(pixel columns + retained gap boundaries); reduction/query cost depends on the algorithm below.
     - The reduction must be recomputed when the view changes in x. That is a natural GPU compute pass over the device-local samples, which PERF1 makes viable.
     - This is the recommended high-density mode for scientific data. The VisPy2 study's CPU prototype computes it from a precomputed pyramid in 1–3 ms per view, at up to 1e8 samples (`experiments/matplotlib_compat/strategies/adaptive/` in the vispy2 worktree).
  3. **Opt-in automatic mode.** Switches between stroked, thin and envelope from the current density, and reports the active mode through a query or log. It is opt-in only, never the default.
- **Responsibilities.** Datoviz provides the modes, the density measurement and the warning. Clients such as the VisPy2 Matplotlib bridge, which know the figure's pixel size and the Matplotlib line width, choose a mode per line and disclose it.
- **Acceptance tests.**
  - The warning fires once above the threshold and not below it.
  - Each mode must retain the U22 spike extents under its declared raster coverage and AA convention; calibrate the one-pixel comparison for that convention.
  - Envelope mode is checked against independent projected column extrema after pan and zoom, separately from image similarity to stroked lines.
  - Frame time per mode at 1e6–1e8 samples is recorded in the interaction-latency benchmarks.

### PERF3: smaller first-frame items (measured, low priority)

- **Cold pipeline creation.** With `8f8e172a6`, a cold first frame (new process, empty driver shader cache) still costs about 100 ms more than a warm one: 1e6 scatter 118 vs 21 ms, image 4096² 151 vs 101 ms. A persistent `VkPipelineCache` may reduce repeat-launch cost; the gain and remaining startup costs need measurement.
- **App and device creation** take about 160 ms per process.

### No problem found (measured)

- **Full-figure RGBA texture update.** 0.25–0.5 ms per view change for two textures (`dvz_sampled_field_update_from_array`).
- **`dvz_view_resize`** followed by one frame costs one normal frame.
- **No systematic memory growth** across repeated build/destroy cycles (RSS and GPU memory change by 0–53 MB, not monotonic).
- **Windowed presentation.** FIFO holds 60 FPS whenever the GPU frame is under 16 ms. IMMEDIATE reaches 436–2546 FPS on small and medium workloads.

## P2: wrong output that should fail loudly

### U9: float64 or (N, 2) `position` arrays are accepted (rc 0) and render garbage

- **Fix.** Reject them with a non-zero rc and a message, or convert them explicitly. Python users pass float64 by default, so this is easy to hit.
- **Acceptance test.** `dvz_visual_set_data(v, "position", float64 array)` and an (N, 2) float32 array both fail clearly, or both render the same picture as the equivalent (N, 3) float32 array.

### U17: `DVZ_CONTROLLER_FIXED` visuals silently get no depth test and no depth writes

- **Evidence.** The behaviour is asserted in rc3's own tests (`runtime.c`), but it is still accepted on 3D panels. With an exact projective transform, a `plot_surface` rendered in upload order, so the far surface patches covered the near ones, with no diagnostic.
- **Bridge workaround.** Attach in `DVZ_VISUAL_COORD_VIEW` with `DVZ_CONTROLLER_APPLY`, keep a known panel camera, and cancel it with `inv(proj @ view)` from `dvz_camera_mvp`.
- **Fix.** Either honour the depth state requested by the visual or material for FIXED visuals, or warn or fail when depth is requested on a FIXED visual.

### U18: `dvz_visual_set_depth_cue` rejects `DVZ_DEPTH_CUE_NONE`

- "invalid depth cue mode 0". Point visuals enable depth cueing by default, which shifts colours away from Matplotlib's.
- **Still present on `main`:** `src/scene/visuals/material.c:567` rejects `desc->mode <= DVZ_DEPTH_CUE_NONE`. This was found by reading the source, not by running it.
- **Bridge workaround.** `strength = 0`.
- **Fix.** Accept NONE as "disable".
- **Acceptance test.** Set the mode to NONE on a point visual; it returns 0 and colours equal the input colours.

### U13: `DVZ_ALPHA_BLENDED` disables depth writes (document or warn)

Opaque 3D surfaces drawn with blended alpha show back faces through front ones. This is defensible semantics, but it is an easy trap. Document it at the alpha-mode API, and consider warning when a mesh with all alphas equal to 1 uses BLENDED.

## P3: missing capabilities that block acceleration

### U10: offscreen capture is always opaque (no alpha-preserving render target or readback)

- **Symptom.** Both `dvz_panel_set_background_color(..., alpha = 0)` and `dvz_panel_clear_background` read back as the default clear colour (63, 63, 80, 255).
- **Why it matters.** GPU layers cannot be alpha-composited into a Matplotlib canvas. That blocks the notebook, inline and `savefig` path, where GPU-drawn data is placed inside Matplotlib's own output. The only alternative is a two-pass black/white render to recover alpha.
- **Relation to the RC4 plan.** This is the concrete consumer that R44 (alpha-preserving PNG capture, conditional) asks for. The need is a transparent clear plus RGBA readback with alpha preserved; PNG encoding is secondary.
- **Acceptance test.** A panel with a transparent background and one opaque disc reads back with alpha = 0 outside the disc, alpha = 255 inside it, and antialiased alpha on the rim.

### U16: no explicit panel view/projection matrix or off-centre frustum

- Matplotlib's mplot3d projection is an off-centre frustum, so no Datoviz camera reproduces it.
- **Bridge workaround.** A projective 4×4 `dvz_visual_set_transform`, exact to 0.13 px across 7 views × 3 figures. The docs call that transform "affine", but nothing enforces it.
- **Fix.** Either officially support projective local transforms (document them and test them, including depth), or add explicit panel view and projection matrices. A view change then costs one mat4 per panel instead of one per visual.

### U19: marker edge colour and width are per visual, not per item

Matplotlib has per-point edge colours: scalar-mapped edges, 3D depth shading, and seaborn hue plots with white edges. These can only be approximated today. Proposed fix: optional per-item `edge_color` and `edge_width_px` attributes on point and marker visuals.

### U20: panel viewport origin rounded to whole pixels

A panel at a fractional pixel position draws everything up to 0.5 px off. The bridge snaps panels to whole pixels and builds its mapping on the snapped rectangle. Proposed fix: sub-pixel panel placement, or document the snapping and expose the snapped rectangle.

### U15: no per-visual clipping control

Clipping is per panel only. Matplotlib artists with `clip_on=False`, such as annotations and colorbar extend triangles, are cut at the panel edge, so the bridge keeps them on the CPU. Proposed fix: an unclipped or figure-clipped option per visual.

## P4: API, documentation and measurement

- **U23.** `dvz_view_render_once` returns after the frame is *submitted*.
  - `dvz_device_wait` on `dvz_view_canvas → dvz_canvas_stream → dvz_stream_device` is a valid completion point.
  - Document this as the way to time frames, or add a `render_once_sync` helper.
  - The `DvzCanvasFrameTimings` present and GPU-completion timestamps were always 0 in rc3.
- **U24.** There is no public high-level way to ask which physical device was opened. The benchmarks use `dvz_device_physical_device` plus `vkGetPhysicalDeviceProperties`. Add a `dvz_app` or `dvz_view` device-info query, which the GPU-selection lane may already cover.
- **U14.** `dvz_view_turntable(view, panel, NULL)` replaces the panel camera with its default pose, and `dvz_turntable_orbit` had no effect on offscreen frames (`dvz_turntable_apply_camera` returned −1).
- **U12.** Blending is in linear light by default; `DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND` matches Matplotlib. 50 % red over grey 128 gives 205 by default and 191 in Matplotlib. Document this in the colour-management spec (relates to R53, raster colour conformance).
- **No present-mode getter.** The effective swapchain present mode can only be inferred from the absence of a warning.

## Already fixed on main

- **U25.** `LEGACY_SRGB_BLEND` forced runtime shader compilation on the first frame. On rc3, a frame with 4 visual types took 3.44 s, against 40 ms in the default mode.
- **Fixed by** `8f8e172a6` / `6001260b9` "Precompile legacy blend shaders".
- **Verified** with a local build of `8f8e172a6`: the same frame now takes 23 ms.
- **Benchmark effect** (iGPU): the first frame drops from 0.54–1.02 s to 0.06–0.51 s.
- **Keep** a regression test so that every colour pipeline × visual type combination stays precompiled.

## Observations not yet diagnosed

- With 1–2 M-vertex paths, the second frame took 115–340 ms (iGPU, rc3) while later frames took about 2 ms. This looks like deferred path preparation, possibly the PERF2 cache rebuild.

## Workarounds the bridge relies on (for compatibility while fixing)

1. Dense polylines are drawn as segments (U22).
2. NaN is split on the CPU into subpaths (U11).
3. Positions are cast to (N, 3) float32 (U9).
4. 3D uses `COORD_VIEW` with `APPLY`, a camera-cancelling projective transform, and depth-cue strength 0 (U16, U17, U18).
5. Panels are snapped to whole pixels (U20).
6. `LEGACY_SRGB_BLEND` is used for Matplotlib colour fidelity (U12, U25).

Fixes must not break these paths without a deprecation note, because VisPy2 targets the published wheels.


## RC4 Execution Plan

Planning source: `main` at `4ba28d35985cbd5253eaa2a4537a6fd23c92845f`. The findings above are the study handoff, including the later public update-hint and dense-line proposals. This section defines the proposed implementation sequence and acceptance checks. Where an earlier hypothesis or suggested test is stronger than its evidence, the qualifications below govern implementation. The [later addendum](HANDOFF_MATPLOTLIB_COMPAT_RC4_ADDENDUM.md) adds huge-workload baselines and U26; its integration is recorded below.

### Ownership And Boundaries

Datoviz owns rendering correctness, resource placement and uploads, portable line modes, capture and documented public contracts. VisPy2 owns Matplotlib artist translation, fallback selection and disclosure. IBL remains a downstream regression consumer. Do not modify either consumer repository or promote its baseline under this plan; prepare adoption findings and patch proposals separately.

One integration owner works in this repository. Implementation branch: `rc4/renderer-correctness-performance`, created from local main at `87baf5f55` after preserving the existing review candidate. Keep the study author's findings and unrelated working changes. Create any needed temporary worktree only through the repository lifecycle tool, within its cap and with an owner, purpose and removal condition. If no slot is available, use one checkout sequentially; do not bypass the cap. No pushes, CI dispatches, tags, uploads, package publication, protected data changes or generated binary commits are authorized by the plan itself.

The wider RC4 inventory remains authoritative for WebGPU device recovery (R08), paint queries (R07), GTAO (R06), Qt artifacts (R05), scientific acceptance (R09–R14), course/API freeze (R01–R04), editorial tooling (R16) and final release gates. This lane does not claim to finish those independent tasks. Update their status only from exact evidence, and finish public API decisions in this lane before R01.

### Work Queue And Acceptance

| ID | Work | Acceptance and scope |
| --- | --- | --- |
| MC01 | Reproduce and establish baselines | Run the study's U9–U24 and U26 cases against exact current-main C and Python builds. Record reproduced, already fixed, intended contract or unavailable for each. Preserve RC3 comparison separately. Record source, bindings, backend, device/driver, resolution, data, completion point and raw results. Keep U25's precompiled-shader coverage; do not redo its fix. The study did not run current-main U22/U11, actual memory-type inspection, the slow-second-frame diagnosis or the 1e7 3D cloud: all remain pending. A harness misclassification aborted the queue at the large-image failure; record this as an initialization/emit error, not evidence that the GPU was non-NVIDIA. Request a study-side harness correction separately; do not edit the consumer repository under this plan. |
| MC02 | Correct path data loss: U22 and U11 | Test isolated positive/negative spikes, joins, widths, duplicates, degenerate edges, subpaths and first/last/consecutive NaNs. Use analytic projected extrema and explicit expected gaps, not just Agg or current screenshots. Preserve adjacent valid segments or clearly reject unsupported nonfinite inputs. Verify native and WebGPU render/query agreement. Fix reproduced failures before changing geometry representation. |
| MC03 | Reject malformed arrays and accept disabled depth cue: U9/U18 | Validate NumPy dtype, shape, count, contiguity and batch/range entry points through the binding policy/generator where applicable. Choose explicit documented conversion or rejection; raw C pointers carry no dtype/shape metadata and cannot be inspected as NumPy arrays. Accept depth-cue NONE and prove unchanged input colours where no other lighting/colour operation applies. |
| MC04 | Prove buffer placement and upload cost: PERF1 | Inspect actual VMA memory type, heap and properties for point/segment/path/mesh vertex, index, storage and relevant uniform buffers. HOST_VISIBLE does not exclude DEVICE_LOCAL on ReBAR/UMA. Measure static draws, initial uploads, 1% range updates and repeated full updates on discrete and integrated GPUs. Estimated bytes divided by frame time is not measured bus bandwidth. |
| MC05 | Reconcile existing public frequency hints before extending DRP2 | Current source already exposes advisory per-attribute `dvz_visual_set_attr_mutability`, with DYNAMIC as the existing default. Reuse that ownership and preserve its default; the initial proposal for a second public STATIC-default enum is withdrawn. Distinguish frequency intent from backend placement. Shared scene buffers need their own authoritative policy rather than whichever consuming visual is emitted first. Determine sampled-field needs separately. Any wire extension must specify versioned encoding and old/new reader tests before implementation; do not extend fixed binary command bodies silently or claim a placement hint changes allowed updates. A new hint/submission protocol remains at the reviewed contract boundary until its exact proposal is accepted. |
| MC06 | Repair allocation and staged uploads together | Decouple COPY_DST capability from mandatory host placement. Preserve explicit MAP_READ/MAP_WRITE access. Use existing runtime transfer ownership, bounded reusable staging and completion-based retirement, including out-of-frame writes. Fix the allocator's forced HOST_VISIBLE requirement where transfer-instead is permitted. Cover range alignment, zero/overflow/OOB cases, large writes, many small writes, resize/destroy, in-flight writes, ordering, visibility and allocation/submission failures. Never submit/reset/end a borrowed command buffer. Test noncoherent flush/invalidate handling, source-data lifetime, bounded staging under backpressure and defined valid state after partial/chunk/submission failure. Queue a frame reading A, update to B without a device-wide wait, queue B, then verify both completed images separately for every hint and full/range/replacement writes. Include an older retirement owner with no actively recording borrowed buffer. Do not mask synchronization bugs or regressions by waiting for the whole device after each write. |
| MC07 | Reduce segment/path expansion: PERF2 | After MC02/MC06, benchmark instanced segment quads using original attributes and procedural corners. Preserve caps, joins, dashes, colours, width, stable query identity, depth and all supported colour/transparency pipelines in GLSL/WGSL. Extend to path neighbour fetch only if measurements justify it and semantics remain explicit. Compare CPU preparation, upload bytes, destination/staging memory and waited frame time separately. |
| MC08 | Specify dense-line modes and density reporting: PERF2b | Keep stroked AA lines as the default. No silent sample cap or implicit mode switch. Expose a portable thin mode and a once-per-visual density warning with calibrated threshold. Define density under pan/zoom, clipping, resize and multiple panels; general 3D or non-monotone paths must not be treated as sorted time series. Automatic mode is opt-in and reports its active representation. |
| MC09 | Implement an extrema-preserving envelope for supported series | Initial supported subset: finite runs of monotone screen-space-x 2D series with a uniform solid stroke and explicitly supported transforms. Define duplicates, irregular spacing, NaNs, clipping, entering/exiting segments, order of first/min/max/last and partial-update invalidation. Retain source-index provenance for emitted representatives. Initially fail closed for envelope hit queries with a documented unsupported result; do not pretend synthetic connector segments have exact original-segment identities. Dashed/per-item-style/non-monotone/3D inputs retain the original renderer or reject an explicit envelope request clearly. Build an independent CPU reference and compare native/WebGPU results through pan/zoom and boundary spikes. The initial bounded GPU scan is O(samples) per changed view and emits O(pixel columns + retained run boundaries), with independent CPU reference results. Preserve every gap even when gap count exceeds viewport width. Do not claim exact original coverage, every local extremum or O(width) query time. A new GPU hierarchy/range-query subsystem requires a separate design review; it is outside this commit estimate. Do not copy the prototype's performance claims to a different algorithm. Unsupported inputs retain exact rendering or fail an explicit mode request clearly. |
| MC10 | Transparent capture and 3D composition: U10/U16/U17 | Preserve transparent clear and RGBA readback; document straight versus premultiplied alpha, blending, MSAA resolve, colour encoding and compositing over light/dark backgrounds. In addition to an opaque disc, render two overlapping translucent primitives and check captured RGBA plus independent compositing equations in linear and legacy pipelines. Reproduce composition with the existing depth-aware route, including normals, clipping, near/far depth, inverse transforms and queries. Preserve FIXED overlays and the documented affine-transform contract. If that route cannot satisfy the consumer, prepare a bounded panel-camera descriptor proposal for approval; do not silently generalize visual-local affine transforms or implement a new matrix API unattended. Positional agreement alone does not establish lighting/query correctness. PNG convenience remains distinct from RGBA correctness (R44). |
| MC11 | Resolve smaller public contract gaps: U12–U15/U19–U24 | Document linear versus legacy blending and alpha-mode depth-write semantics. Verify turntable offscreen behaviour, frame submission versus completion, timing validity, active-device reporting and effective present mode; reuse existing GPU-selection APIs. Document/expose the effective snapped viewport before promising fractional raster placement. Record per-item marker edges and per-visual clipping as bounded optional feature batches with explicit defaults and render/query/WebGPU checks. |
| MC12 | Requalify consumers and prepare RC4 review | Run the 32-figure compatibility corpus with workarounds individually disabled where the engine now supplies the capability; compare downstream IBL representative scenes read-only. Publish no consumer baseline. Prepare source-bound dark review material with comparative images/videos, correctness results, placement reports, raw benchmark summaries, remaining limits and changed-workaround guidance. Repeat affected platform/package audits on exact candidate artifacts before release claims. |
| MC13 | Propagate effective native capabilities and reject oversized images: U26 | Current source leaves `max_texture_dimension_2d` at 4096 in the default snapshot while the app updates other device limits. Reproduce through app and direct-engine routes, then map actual device capabilities into the effective snapshot. Audit buffer size, bind groups, vertex bindings and attachments using the intersection of physical limits, enabled features and renderer restrictions; do not blindly copy unrelated Vulkan limits. Check image format/usage support as well as dimension. Reject malformed dimensions/byte arithmetic at the setter; reject device-limit violations at the earliest device-aware boundary, with a structured error naming requested size and effective limit. Unattached fields may not know their eventual target device, so attachment/preflight/emit must propagate failure beyond logging. Preserve explicit caller caps and no-device defaults; WebGPU uses negotiated device limits. Use synthetic boundaries for CI and a memory-budgeted 16384² physical image with deterministic pixel/region readback, orientation, row-stride and sampling checks where supported. Test above-limit rejection without allocating the invalid image. Automatic tiling is outside the core plan and requires a reviewed sampling/seam/query contract. |

### Tests And Performance Evidence

Tests must describe observable intent. Use analytic extrema and gap boundaries for lines, byte-for-byte readback for transfers, independently computed IDs/depth for queries, known compositing equations for alpha and colour, and a separate CPU reference for envelope reduction. Envelope fixtures include duplicate/irregular x, both extrema orderings, alternating and bin-boundary spikes, many disconnected runs, viewport-crossing segments and partial updates. Keep extrema accuracy distinct from image equivalence and calibrate pixel thresholds for AA/MSAA coverage. Agg is a useful comparison, not the sole oracle. Keep implementation-specific allocation-policy tests only where they enforce a documented resource contract; do not require private cache layouts or incidental vertex ordering.

Memory-property assertions depend on the hint, resource and device. Static GPU-read data should use an appropriate device-local allocation where supported; explicitly mapped and streaming resources have different valid policies. UMA may expose the same heap for host and device access. Budget counters and RSS are supporting measurements with tolerances, not exact per-buffer accounting. A staging pool may legitimately increase host memory; bound its peak and prove reclamation rather than requiring zero host-heap growth. Skip unsupported counters explicitly.

Record cold construction, first frame, second frame, warmed waited latency, throughput, upload/range-update latency, preparation cost and peak/settled memory separately. Investigate the reported slow second frame with phase instrumentation before changing caches. Repeat representative runs under comparable desktop load; calibrate regression thresholds after the corrected baseline, with tolerances and absolute floors. The addendum supplies 3e7-point, 1e8-line and 384×300k recording baselines; preserve extraction, build, first-frame and steady redraw as separate costs. Its Agg line/recording timings are single samples and scatter Agg cost is extrapolated. Read RSS counters as MiB, report their delta separately from live/peak process or desktop memory, and never describe 1.38 s as slower than 3.9 s. Large 1e8 cases require a memory preflight and bounded execution; do not trigger desktop OOM to complete a table. Preflight source arrays, CPU expansion, serialized/extracted copies, staging, destination, readback and concurrently live scenes/processes against current available RAM/VRAM with explicit headroom. Ramp from small cases and skip an unsafe size with the estimate recorded. A 16384² RGBA8 image alone is 1 GiB before those copies; it is a separate physical stress check, not a default CI allocation. Retain small CI fixtures and use physical hardware for placement and performance claims. Profile cold pipeline/device startup before considering persistent pipeline caching (PERF3); cache persistence is optional, requires device/driver compatibility and atomic/error-safe storage, and is not guaranteed to remove all cold cost.

Use focused C tests and binding checks during each batch. Run `just ctypes` and `just ctypes-check` after public API/binding changes before Python or packaging checks. Run Vulkan validation on transfer/lifetime and graphics changes; use ASan/UBSan for CPU reduction, byte arithmetic and cache lifetime where practical. On the final integrated source, run the affected broad native suite, Python, DRP2 packets/conformance and live WebGPU browser tests, then obtain physical Linux, macOS and Windows evidence and exact-wheel dependency/content audits when those resources and publication approvals are available. An unavailable platform is pending, never passed. Any new portable public scenario ships C, Python direct-engine and live WebGPU routes together.

### Required Evidence Matrix

These configurations overlap and do not require six separate machines. Record source, package identity where applicable, device/driver, backend, chosen memory properties, hint and unavailable checks for every result. No driver/firmware reconfiguration is implied by this plan.

| Configuration | Evidence required |
| --- | --- |
| Discrete GPU without usable host-visible device-local placement | Static destination placement, staged uploads, partial/stream updates, in-flight A/B correctness, bounded staging and waited performance. Pending if no such configuration is available. |
| ReBAR-capable discrete GPU | Actual selected memory properties and the same correctness/update tests; do not equate host visibility with PCIe reads. |
| UMA/integrated GPU | Shared-heap correctness, update latency, settled/peak memory and absence of material regression. |
| Physical macOS | Relevant Metal/Vulkan runtime, transfer, capture and shader checks on final candidate source; installed-artifact checks when prepared. |
| Physical Windows | Relevant native allocation/transfer, capture, shader and runtime-dependency checks on final candidate source; installed-artifact checks when prepared. |
| Live WebGPU | Packet compatibility, supported line modes/reduction, query limitations, update semantics, capture and browser render checks. Software Vulkan does not replace these or physical-GPU allocation evidence. |

Repeat affected package checks after the final API/renderer changes. Linux-only performance proof and source-checkout success do not establish wheel or cross-platform acceptance.

### Intended Commits And Execution Waves

The estimates below are logical checkpoints, not a requirement to create empty or test-only commits. Pair regressions with their fixes where practical, and shrink the sequence for issues already fixed on current main. Commit only after its relevant checks pass.

| Wave | Intended commits | Owner and dependencies |
| --- | --- | --- |
| 0 | This tracked plan; then `test: add current-main compatibility and performance probes` | Integration owner captures MC01/MC04; one worker may add independent diagnostic tooling. No performance conclusions before exact allocation inspection. |
| 1 | `fix: preserve dense-path extrema`; `fix: preserve path gap neighbours`; `fix: validate visual array inputs`; `fix: accept disabled depth cue` | Correctness worker; split only reproduced independent fixes. Integration owner reviews scientific oracles. |
| 1b | `fix: propagate effective native device limits`; `fix: report oversized images at device-aware validation`; `test: qualify large-image limits and readback` | Runtime worker handles MC13 after reproduction and before large-image benchmark reruns; 2–3 coherent commits, combining tests with fixes where practical. GPU measurements remain serialized. |
| 2 | `api: reconcile existing resource update hints`; `drp2: version and encode resource update hints`; `vk: support staged destination uploads`; `scene: apply update hints to retained resources`; `test: cover transfer lifetime and update policies` | One runtime worker owns MC05/MC06 sequentially across API, packets, allocator and upload paths; owner integrates bindings and exact-source checks. API/packet groundwork precedes allocation policy. |
| 3 | `perf: instance segment strokes`; `perf: reduce path expansion` if justified; `test: qualify stroke rendering and query parity` | Graphics worker after waves 1–2. Owner compares placement-only and geometry gains independently. |
| 4 | `api: define explicit dense-line modes`; `render: expose portable thin lines and density`; `render: add extrema-preserving series reduction`; `webgpu: match series reduction semantics`; `test: qualify dense-line updates and view changes` | Same graphics worker; the restricted series contract and reference precede a bounded scan implementation; a new GPU hierarchy is excluded. Calibrate density warning only after wave 3. Shared compute support is reused; a new subsystem or unsupported cross-backend reduction design triggers review. |
| 5 | `render: preserve offscreen capture alpha`; `scene: qualify supported depth-aware composition`; `docs: clarify render and device contracts` | Composition worker can prepare reproductions in parallel with wave 2, but edits shared shaders/API only after their owner releases them. Include U14/U20/U23/U24 fixes if reproduced and bounded. |
| 6 | `test: qualify compatibility and large-data performance`; `docs: record RC4 consumer readiness and remaining gates` | Owner integrates exact-source evidence, independent audit and MC12 review package. |

Allow roughly 24–31 implementation/evidence commits for the full proposed core lane, excluding planning commits. The actual count depends on reproduction and whether related fixes share one coherent commit. This is not an upper bound for a new reduction hierarchy, general projective-transform API or rotating destination-backing system; those require a revised design and estimate. Optional marker-edge attributes, per-visual clipping and persistent pipeline caching add approximately 1–3 commits each only if explicitly included in the approved implementation scope. PNG-byte convenience and a new panel-matrix API are separate decisions unless needed by the accepted contract. Independent R05–R08, course, editorial and release work are outside these estimates.

### Agent Assignments

At most two workers plus the integration owner run at once. There is no manager layer and workers do not delegate. Each receives exact writable paths, its baseline commit, acceptance checks and a stop condition. The owner alone edits shared inventory, integrates commits and handles any later approved publication. Overlapping API, shader, transfer or generated-binding writes are serialized; a worker may research read-only while another owns the files. GPU benchmarks also run sequentially.

| Role | Model and effort | Work |
| --- | --- | --- |
| Integration owner | Current Codex agent, medium ordinarily; high for graphics/lifetime decisions | Contracts, shared API ownership, integration, review, consumer qualification and final evidence. |
| Correctness/graphics worker | Claude Opus 5.5, high, UCL profile | MC02 and instanced/dense-line geometry, including shader/query parity and independent references. |
| Runtime worker | Claude Opus 5.5, high, CR profile; medium for mechanical wiring when assigned | MC04–MC06, MC13 capability/error propagation, and transparent capture after transfer work. |
| Mechanical worker, replacing an idle worker slot | GPT-6 Luna, low | Bounded inventory/link checks, benchmark result normalization and simple documentation edits. No ownership of memory policy, shaders or scientific acceptance. Read/apply the humanizer skill for prose. |
| Independent auditor, replacing a worker slot | GPT-6.1 Sol, high | Audit this plan now; later review resource lifetime, scientific test intent, dense-line semantics and the integrated evidence. Read-only and independent of implementation. |

### Unattended Stopping Point

After approval of the refined plan, continue through routine local implementation, focused failures and coherent local commits. Stop for a material API/architecture change outside these contracts, an algorithm unable to preserve the stated scientific semantics, protected files, a new licensing/dependency requirement or an exact publication boundary. Finish independent authorized tasks when one platform is unavailable, then leave a specific pending gate. Do not repeat unchanged failed probes or poll CI without an approved monitoring task.

The deliverable is an integrated local candidate, exact source and environment manifest, measured before/after results, reviewed tests, consumer workaround/adoption notes and a dark review package. It is not a frozen or published RC4. The maintainer approved local execution after review. Optional features and material design changes retain the boundaries above.

### Independent Plan Audit

Completed by an independent GPT-6.1 Sol agent at high reasoning, read-only, before the planning commit. The auditor judged the sequence suitable for bounded execution after the following refinements and maintainer approval:

1. Restricted envelope semantics to supported monotone 2D series; separated column extrema from exact appearance; added source provenance, fail-closed queries, adversarial fixtures and gap-dependent output complexity. The core plan uses a bounded scan, not an unbudgeted hierarchy.
2. Made hints advisory and backing rotation optional. Added queued A/B frame-snapshot acceptance, no-active-recording retirement, noncoherent memory, bounded staging and failure semantics.
3. Kept existing affine/FIXED contracts. Qualify an existing depth-aware route first; a new panel-camera API requires a separate reviewed proposal.
4. Required an explicit protocol compatibility decision, with unchanged legacy command bodies and old/new reader tests before implementation.
5. Corrected earlier placement, instancing, line-raster and pipeline-cache overclaims without changing reported measurements. Replaced rigid budget/image gates with intent-based checks.
6. Added translucent-overlap capture/compositing checks and an explicit physical/backend evidence matrix.

The auditor considered 22–28 commits a reasonable provisional estimate for this bounded scope, not a ceiling for larger architecture work. Remaining pre-code contract work belongs to MC05 (exact packet extension) and MC08/MC09 (restricted representation and disclosure); owner and independent reviewer must agree before dependent code. Unresolved consumer needs beyond the stated scope return to the maintainer. The audit ran no code tests or benchmarks and certifies no implementation.

### Addendum Integration, 2026-12-07

The later study addendum is now tracked and linked. It adds MC13 and wave 1b for the source-confirmed missing native texture-dimension propagation, effective-capability mapping and structured errors. The source inspection is not a live U26 pass. The core contract rejects sizes above effective limits; automatic image tiling is a separate design decision. Setter checks are device-independent unless a target is known, so early device-aware preflight must remain available.

The raw huge-workload JSON was inspected read-only. Its line redraw is about 1.38 s against one Agg redraw of 3.9 s; first frame is 24 s. The addendum's reversed speed comparison was corrected. RSS units and sampled growth were clarified, including the distinction from whole-desktop pressure; samples are not peak traces. Large cases need a full allocation/copy budget and remain pending on current main. The 1e7 3D cloud and the study's unrun placement/path/second-frame checks remain explicit work, not passing evidence.

U26 adds an estimated 2–3 commits, taking the core range to 24–31. The earlier independent audit covered the 22–28-commit plan before this addition; this update does not claim another independent audit or implementation validation.

Humanizer pass: the execution-plan section and revised dispatch/inventory prose were reviewed for simple, clear wording. This pass includes the addendum-integration changes. The study's historical findings above retain their original scope and are not newly certified as current-main results.

### Local Implementation Progress, 2026-12-07

Execution uses one shared checkout with disjoint worker ownership and serialized builds/GPU runs because the managed worktree inventory is above its creation cap. Claude workers first inspect runtime/upload design and path correctness without editing tracked files. No consumer repository or published artifact is changed.

U18 is reproduced on current source: a valid depth-cue descriptor with mode NONE fails the existing material test after adding the regression. The fix accepts NONE and disables cueing. The CPU regression passes; two physical discrete-GPU offscreen cases pass, including equality of the near/far input colours and identical output for NONE versus the existing NULL disable route. The initial shell lacked validation-layer discovery; repeating through the repository environment passed with the SDK layers available and no validation diagnostics. Evidence is local under `build/rc4-renderer-preparation/`; this narrow result does not complete MC03 or cross-platform acceptance.

U26 capability propagation is reproduced by comparing the native view snapshot with the selected physical device: the new regression fails before the fix. Native snapshots now use the device's 2D image limit and clamp descriptor/vertex/attachment counts to runtime capacities. The capability regression and two offscreen image cases pass with SDK validation. A 4097×1 red/blue texture proves the portable fallback is exceeded with a bounded upload; above-limit uploads return a negative render status, and a restored valid image renders afterward. A CPU fixture checks allocation extent against an explicit small cap, reports requested/effective values, and accepts the boundary after raising the cap. No 16384² allocation was attempted; format-specific and final-artifact qualification remain open.

The runtime worker's initial source report confirms that blindly removing host access would silently lose out-of-frame uploads. Actual allocation inspection is underway before placement changes. Its proposed failure-contract weakening and packet/API choices are not accepted automatically; existing public attribute-mutability hints must be reconciled before adding redundant update APIs.

U9 Python position validation is implemented in the binding generator and policy for full/range uploads and shared batch adaptation. NumPy position/start/end arrays must be `(N, 3)` float32; malformed arrays raise before any native call, while explicit raw-pointer routes remain the caller's responsibility. Existing string/count/noncontiguous tests had used invalid two-component position fixtures; those now use valid vec3 fixtures without changing their original purpose. New parameterized tests cover dtype/shape failures and batch rejection before native mutation. Binding regeneration and freshness/policy/ABI checks pass, and all 83 array-façade tests pass. Other attributes still need their own typed-layout contracts; this does not certify every possible NumPy attribute payload.

MC04 now has physical allocation evidence from a reusable modeled-usage probe. Its representative DRP2 vertex/index/storage COPY_DST buffers select system-RAM heap 1 on the discrete GPU, despite a host-visible device-local type being available. Integrated-GPU allocations use its shared device-local heap; software Vulkan is recorded separately. Default, small and 10-million-item probes pass, and the DRP2 worker reports 156/156 native tests passing with SDK validation. These probes query actual VMA allocations for hand-built usages, not actual scene lowering or frame-time speedups; full emitted-scene and performance qualification remain open. No placement policy has changed.

Independent GPT-6.1 Sol high review found no concrete regression in the three fixes by source inspection. It identified a contract boundary for MC06: a runtime that only learns borrowed-frame completion cannot safely guess whether an older recording has been submitted. New owned asynchronous uploads would also need readback, replacement, destruction and reset lifetime coverage. Public attach-frame callers need a supported protocol; a private app hook alone is insufficient. Preserve native backend poisoning and browser rollback as their existing separate contracts. The bounded proposal was reviewed and approved below; implementation evidence follows at the end of this handoff.

### Approved Borrowed-Frame Contract

The runtime worker prepared an initial one-function submission proposal. Independent GPT-6.1 Sol high review rejected it as incomplete: raw command-buffer handles do not distinguish recording generations; public hosts have no completion hook; replacement/destruction can outlive more than one recording; and a submitted frame is not necessarily complete when a download occurs. The proposal and its uncompiled A/B test remain local drafts, not accepted contracts or passing evidence. Preserving an unsubmitted frame snapshot would tighten an unspecified public guarantee; the submitted host-write hazard is a separate source-confirmed synchronization problem.

The maintainer approved the bounded revision after reviewing the API shape and the distinction between lifecycle safety and later measured allocation gains. The implementation uses additive `attach_frame_target_ex` and target-free `begin_frame_recording` entries plus submitted/completed/discarded token notifications; app/view/data-setter interfaces stay unchanged. The rules below govern MC06:

1. Give each borrowed recording an opaque runtime-generation token when attached. Use an additive attach form or token-returning helper; retain the old attach signature where practical. Tokens identify recordings, not reusable Vulkan handles. Stale, duplicate and foreign-runtime notifications must have no effect.
2. Add explicit host notifications for submitted, completed and discarded recordings. The host retains all Vulkan ownership. Submission is declared only after successful submission on the runtime's main queue, in recording order. Completion is declared only after the owner proves completion. Discard permanently invalidates an unsubmitted recording and requires runtime reset before further work because its uploads and layout transitions never ran. Earlier completion notifications remain accepted. No function begins, ends, resets, submits or destroys a borrowed command buffer.
3. Allow one OPEN recording per runtime and multiple submitted recordings on that same queue. Reattaching the same open recording is permitted. Bound bookkeeping and reject an unsafe or exhausted attach without changing prior state.
4. Initially reject standalone mutations and downloads while relevant borrowed work is open or incomplete, before backend effects and without poisoning. Do not exempt replacement/destruction merely because the current implementation has one retirement-owner handle. Normal attached-frame uploads remain supported while earlier submitted frames are pending. Callers can record an update into the next frame or retry after completion. This intentionally rejects previously unsafe or ambiguous intervals rather than adding hidden device-wide waits.
5. Retire resources against recording generations and a completed/discarded frontier. Discarding newer B must not free resources still referenced by older pending A. Reusing the same command-buffer handle must not let an old completion retire the new recording. Reset/destroy require the host to abandon open recordings and finish submitted work, with explicit device-loss recovery; invalidate all previous tokens. Preserve current native poisoning after partial backend execution and the separate browser rollback contract.
6. Repair allocation and staged writes only after these rules and their tests land. Preserve MAP_WRITE-only destinations, noncoherent memory, immediate downloads at safe boundaries and allocation/submission failures. Initial standalone uploads can use the existing synchronous path only at quiescent boundaries; this is not a claim of non-blocking standalone streaming. A full asynchronous owned-transfer subsystem remains separate scope. No DRP2 wire revision is required for this host-lifecycle contract.

This approved revision changes public hosted-runtime API and accepted ordering, beyond merely adding a frequency hint. The token representation and integration patch received technical review; Linux validation is recorded below, while physical-platform checks remain pending. Lifecycle changes alone claim no speedup; later allocation changes require actual-scene before/after timing and update checks. Expected sequence: lifetime regressions and tokens; host notifications/state guards; in-tree host migration and replay-reset correction; safe staged uploads/placement; generation/reuse/discard/readback/failure qualification. A full asynchronous standalone policy would need a separate estimate.

Acceptance must include two submitted generations, command-buffer reuse with delayed notifications, discard behind an older pending frame, write/write, write/download, replace/destroy/reset, MAP_WRITE without COPY_DST, and old-token rejection. Tests must distinguish existing submitted-frame safety from newly specified unsubmitted-frame behavior. The user-facing scene mutability declaration remains the existing DYNAMIC-default API; shared-buffer hints and any wire extension are separate decisions.

U11 stroked-path lowering now breaks adjacency at any non-finite position coordinate, shares finite-run topology with query lowering and preserves source edge IDs. The three new regressions fail on the original code and pass with the fix. The worker's final scene suite passes 897/897, path tests 23/23 and vector tests 5/5; all 240 native U11 fixtures match the explicit-subpath reference with no oracle or validation failures. The parent moved shared declarations into the existing internal header and added an all-invalid origin-query miss plus a captured-pixel check after oversized-image recovery; all three non-finite integration cases and both image-recovery cases pass on the final integrated source, with no build warnings. Empty paths use inert finite backing with zero-area indexed triangles, which preserves no coverage/hits without a generic empty-draw refactor. Thin strips and live browser qualification remain open. The parent applied the shared humanizer skill to the revised spec/progress prose; the worker's private report did not claim a skill-based pass.

The resource/API specs now name the existing per-attribute mutability function and enum values. The obsolete STATIC-is-immutable/no-copy-streaming claims were removed: these declarations are advisory frequency hints and preserve existing copied-write, ownership and allowed-update semantics. Backend placement and frame-lifecycle safety remain separate. The humanizer pass covered these revised sections only.


The native allocator now enables VMA's memory-budget flag only when that extension is enabled on the logical device. The existing extension check was correct, but allocator construction unconditionally added the flag again. The bundled VMA contract requires both support and enablement. The focused Vulkan memory suite passes 8/8 with SDK validation after removing the unconditional flag. This fixes extension use; it does not change buffer placement or establish a performance gain.

The U22 worker produced a tested draft: 72 native spike cases, 24 live WebGPU captures and 901 scene tests pass. Sharp turns next to very short segments can layer part of the translucent inner overlap to preserve centreline coverage; ordinary joins still apply alpha once. The maintainer approved that bounded overlap limitation. A later source audit found a tapered-neighbour coverage hole and an overly broad near-reversal cutoff; a private follow-up is addressing both before integration. Exact draft sources, patch, library snapshot and captures are preserved in ignored review evidence. The live checkout was restored before independent lifetime integration; these draft results do not qualify that later source.


The frame-token contract is integrated locally. Runtime scopes stay unique across instances, generations remain monotone through reset, and stale or foreign notifications have no effect. A nonempty unarmed batch is rejected before effects while borrowed work is pending. Reusing an incomplete command buffer is rejected. Attach cannot overwrite a live owned texture, including after borrowed storage was replaced by `CreateTexture`; replacing a target does not release the host's outstanding image/view references. Cancel requires reset, and the retirement frontier retains earlier pending resources. The app, replay, live-canvas tool and scene helper now retain tokens and report actual submission/completion. Nonblocking timeline collection prevents a paused view from exhausting the bounded token window.

Final Linux checks pass: 182 affected tests, including all 160 DRP2 cases; 898 scene cases; 23 binding-generator cases with policy/freshness checks and 214 ABI records; 98 Python array/facade/run/async helper cases; and 300 live-canvas offscreen frames. Native tests include a timeline-gated pair of tracked generations, actual old/new byte snapshots, replacement/readback ordering, cancellation behind older work and public token/preflight cases. The new two-view test renders 130 active-view frames while another view stays paused, then resumes it. The broad rebuild reports pre-existing panel-diagnostic qualifier and legend-test prototype warnings; Python async tests report fork deprecation warnings. A three-file Clang analyzer run emits no analyzer finding, with compiler/header warnings suppressed by its configured filters. These results establish Linux source behavior, not macOS, Windows, provider-package or release-wheel acceptance.

An internal diagnostic now inspects actual scene-emitted buffers. Before placement changes, ten-million-point attributes total 200 MB and select host-visible coherent system-RAM storage on the discrete GPU; expanded ten-million-segment buffers total 1.52 GB and select the same heap. Median unchanged waited frames measured about 20.4 ms and 142 ms respectively. The diagnostic records first-frame/update times, allocation types/heaps, images and exact source/library/probe identities; it checks frame serial advancement and host-memory headroom. These are Linux Debug-build wall-clock baselines, not isolated GPU timestamps or release-wheel performance. The placement follow-up now permits device-preferred optional host access through VMA, preserving explicit MAP_READ/MAP_WRITE. On the discrete Linux GPU, vertex/index buffers select host-visible device-local memory. Against the lifecycle baseline, waited frames at ten million items improve from about 21.5 ms to 3 ms for points and 139 ms to 2.5 ms for segments. Twelve recorded policy captures are pixel-identical. Full CPU writes into that memory remain slower than the old system-memory copies; warmed one-million-item query backend time improves by about 30% for points and 36% for segments, while CPU query preparation remains the larger cost. These are local Debug measurements, not release-artifact claims.


The GUI suite passes 29/29 after migrating its gated split-submit test through the same private submission helper as ordinary app rendering. This preserves preparation-before-completion coverage while notifying both runtime and GUI owners of the actual submission. A focused independent review found no concrete issue in that factoring. WASM scene build/smoke checks and the official live WebGPU path-join route also pass; the browser used the harness's Vulkan backend. This is the unchanged path implementation, not acceptance of the separate U22 draft.


The allocation follow-up checks queue/device wait results before releasing submitted resources. An unproven wait retains staging and owned passes; reset keeps the runtime poisoned until a later checked wait succeeds, and destroy deliberately leaks backend resources if completion remains unproven. Independent review found a remaining command-lifecycle gap; begin, end, reset and resubmission now reject commands with unproven completion. A dispatch-counter regression checks that rejected calls never reach Vulkan and that a later completion proof permits reuse. Synchronous standalone staging reuses chunks of at most 16 MiB. Borrowed recordings still retain their full upload payload until the host reports completion: measured peaks are 200 MB for ten million points and 1.52 GB for ten million expanded segments. A reusable borrowed staging pool or a budget policy remains separate; the standalone chunk size is not a global memory bound. Physical noncoherent memory, small-BAR placement and macOS/Windows acceptance remain unvalidated.

The maintainer approved the bounded asymmetric perspective set/get functions and the opt-in transparent-output contract. Private camera CPU checks pass against independently projected near/far corners, rejected-input nonmutation and resize/reset precedence. The camera contract is integrated locally and qualified for the mesh cases below. Transparent output has since completed the Linux source checks recorded under the current correction gates.

The allocation integration checks pass: 187 affected DRP2 cases, 110 vklite-tagged cases, 898 scene cases and 29 GUI cases. The new failed-wait dispatch regression passes separately on all three local Vulkan devices. Binding regeneration and freshness/policy/ABI checks pass, including 23 generator tests and 214 ABI records. The rebuild still reports the previously recorded panel-diagnostic and legend-test warnings. The worker's broader Vulkan, Python, WASM and browser checks apply to its recorded pre-guard source; the final guard changes are covered by the focused native checks above.

Programmatic turntable pose changes now use the same scene propagation path as input: every bound panel camera, view/query revision and frame request is updated. Shared controllers retain no permanent panel-camera pointer, and the C preview no longer installs one as a workaround. Camera attachment and apply-only calls do not republish; input dispatch publishes once, while a later pose mutation from a host callback publishes the new pose instead of being suppressed. The 16 focused tests pass, including shared panels, unbind/destroy/reuse, explicit-camera behavior and a nested-mutation regression. The Python public API probe moves the eye to the independent quarter-turn expectation and advances the view revision; the Python gallery capture and native preview/media checks pass. WASM packet/spec checks pass. The default headless browser reports an instance-loss skip; an explicit Vulkan browser run renders the live turntable route successfully. Physical-platform acceptance remains pending.

The approved `dvz_camera_set_perspective_bounds()` / `dvz_camera_get_perspective_bounds()` API preserves explicit near-plane bounds across resize/view changes and clears them through ordinary projection setters. Invalid parameters, overflowing projections and non-finite computed inverses leave state unchanged. Native/WASM/JS setters and getters are integrated. Final checks pass: 35 controller cases, 905 scene cases, 29 GUI cases, refreshed bindings with 214 ABI records, WASM build/smoke and Python/native/browser mesh fixtures. The rendered oracle checks independently projected landmarks, nearest identity and forward perspective depth, both attachment orders, a depth slab that excludes both surfaces, rejected-input nonmutation and ordinary-setter reset. The focused native query test passes on all three local Vulkan devices; twelve native/browser captures satisfy the image oracle. These fixtures qualify mesh projection and clipping, not new analytic-sphere or lighting image coverage. The older WGSL sphere implementation still needs a focused parity audit before general off-axis sphere support is claimed.


### Current correction gates

The U22 correction separates join-piece availability from ownership of overlapping segment bodies. It fixes missing spikes, taper and coincident-style-row coverage, offscreen miters, and double opacity when clipping removes a joint from one or both frames. The final implementation snapshot passes 917 native scene cases and all 63 WebGPU image oracles; the last three browser cases ran successfully in fresh Chrome after device initialization failed following 60 pages. The old-shader negative control fails the new alpha and item-ownership checks. Final independent source review found no blocking issue. The distinct-depth follow-up now verifies actual depth attachments, comparison and writes, independent near/far interpolation, and a separate-visual occlusion control. It passes with corrected shaders (probe red 255 versus control 110); restoring the previous shaders makes that same depth test fail with red 110, and restoring the correction passes again. Browser results qualify color, not query or depth ownership. The approved short-neighbour overlap and floating-point limits remain documented in the path spec.

The transparent-output core is integrated and qualified on Linux. Independent source review cleared the alpha association, quantization, shader-contract and legacy-encoding corrections, then the final-pass resize fix: replacing its working texture under the same id now recreates the dependent bind group. Native resize and path-hook negative controls fail without their fixes. The final source passes 1,452 native cases with no skips, WASM build/smoke, refreshed binding checks with 214 ABI records, and 32 live-browser checks in visible Chrome on a virtual display with the explicit Vulkan backend. The worker also qualified 138 DRP2 fixtures; eight regenerated fixtures change only WGSL code fields. The earlier headless run passes 30 checks with two page checks skipped; the default backend reports instance loss and is not a pass. Browser alpha-mode, legacy, MSAA and item-query controls remain narrower than native coverage. Public flags are named enums so Python exposes them; a direct Python capture confirms opaque authored alpha, straight edge colors and zero RGB at zero alpha. Effective additive color draws are rejected before emission effects for every visual family because straight source-over export cannot preserve them over an arbitrary backdrop. The independent review confirmed this boundary; a regression fails before the guard and then verifies rejection for points/meshes in both color pipelines, ordinary additive controls and OPAQUE behavior with a retained additive mode. Internal OIT accumulation uses a separate policy. The ordinary source-over and additive volume corrections are qualified separately below. Existing compiler warnings remain recorded; this is source qualification, not wheel or physical-platform acceptance.

The image-query correction preserves raster scale in the one-pixel readback target. The original C regression fails before the correction, and all eight focused image-query cases pass afterwards at the initial test scope. Raw 256-square, 2048-square and memory-budgeted 16384-square RGBA8 upload/capture/texel-centre probes pass with zero Vulkan validation errors; the largest payload is 1 GiB. Additional translated and perspective PIXEL probes pass. The extended eight-case image-query group passes on discrete, integrated and software Vulkan devices, and the combined source passes 919 scene cases with no skips. Independent source review found no blocking issue. Filtered perspective SAMPLE photometry remains numerically limited under strong minification; this result does not claim exact filtered source-centre colors. Explicit device capabilities are required for uploads beyond the conservative query defaults; those defaults are unchanged. No exact texel-ID API is being added.

## Volume blend qualification

Ordinary composite volumes no longer apply opacity twice: source-over uses associated source color, and additive preserves that same integrated contribution. Opaque replacement, unrelated additive visuals, typed OIT and transparent-output rejection of authored additive color remain unchanged. Independent integration review found no blockers. The source-over checkpoint is `5b7efa4b6`; the additive supplement follows it.

The combined source passes 1458 native cases on the primary Linux GPU and 52 focused volume cases on each of the discrete, integrated and software devices. Restoring each old route fails the independent photometric assertions on all three devices; additive controls also cover the legacy color pipeline. Before/after C and Python brain-volume and volume/mesh captures are preserved in the ignored review evidence. MIP and the checked atlas scene remain unchanged. Canonical gallery media has not been updated, and no WebGPU volume support is claimed.

Two broader checks fail on the unchanged checkpoint too: integrated-GPU disc/background photometry infers exact coverage from rounded alpha, and software-backend far-miter queries miss an expected interior hit. The disc oracle is corrected in the follow-up below; the software-backend query retains its hit requirement and is addressed by the raster correction below. Full all-device correctness remains unproven.

## Quantized transparent-background oracle

The integrated GPU exposed an invalid test expectation: a captured alpha byte of 131 permits red values around 55.20–65.36, so the valid captured red 65 failed a nominal 60.54 ±4 check. The replacement tests the joint RGBA source-over equations with independently derived binary16 and UNORM8 bounds. It retains center, corner and rim coverage checks, and includes straight/incorrectly associated control pixels. Independent source review found no blocker. All 29 transparency checks pass on each of the three local devices in the combined working source. This corrects the test, with no rendering change. The raster correction below addresses the software-backend far-miter query.

## Current renderer qualification

Latest package checkpoint, 2026-12-08: all three physical-platform standalone wheels pass static binary audits and two installed conformance runs, including relocation, release configuration, precompiled and runtime-compiled shaders, CMake consumption, rendering, native windows and validation controls. The wheel source baseline is `1a2f81c0a`; later build, test and conda fixes are recorded separately at `0519a9a58`. The maintainer passed all seven exact-wheel interactive windows on Linux, macOS and Windows. The Windows batch did not record its selected adapter, so separate AMD/NVIDIA attended coverage remains pending; see the [adapter-specific procedure](DISTRIBUTION_RELEASE_CHECKLIST.md#interactive-pass-from-the-linux-coordinator). The [Qt package handoff](QT_MACOS_VULKAN_HANDOFF.md) records installed provider checks on all three platforms. Preserve the initial AMD device-loss exception: successful repeats do not establish its cause or clear it.

Physical-platform follow-up, 2026-12-08: source candidate `873fbaf66` passes 1,071 scene and 168 DRP2 cases on macOS arm64 and Windows NVIDIA, with no skips. Windows AMD reports 1,064 passes from 1,070 cases, six skips and no assertion failures, but an `ERROR_DEVICE_LOST` during shared GPU setup prevents a clean acceptance claim. The isolated case, all 40 frame-plan cases and a full 1,070-case repeat then pass without skips or device loss; the initial loss remains unexplained. DRP2 was not repeated on AMD. Two test-local variables named `small` required renaming because a Windows SDK macro expands that identifier to `char`; production code and the prepared Linux wheel are unchanged. The macOS C++ Qt host renders 120 frames; a Fusion-style capture shows the complete controls, while the native Cocoa screenshot omits controls and reports drawing-context warnings. These are source-build checks, not platform-wheel or installed PyQt/provider-package acceptance; Release results do not establish validation-layer coverage.

The earlier MC07 instancing trial remains held: it cut geometry memory and update work but increased the measured NVIDIA tiny-segment draw from about 1.89 to 6.07 ms. The production follow-up uses packed storage rows and portable indexed windows of at most 4,194,304 items. The production storage-window follow-up is committed locally at `d59c7fb71`; subsequent dense-line integration remains uncommitted. The old instancing trial is not the selected implementation.

Production measurements now include Release libraries built from immutable source copies. At ten million tiny segments, NVIDIA GPU draw time changes from 1.896 to 1.575 ms and the update frame from 1981 to 168 ms. Intel GPU draw time changes from 98.508 to 104.225 ms, about 6% slower, while the update frame changes from 2068 to 259 ms. All twelve paired Release captures are pixel-identical. These are source-bound comparison builds with GUI, examples, tests, CUDA and Kvazaar disabled, not final wheel measurements or a universal redraw speedup. The paired benchmark enables the optional full-width index feature for the old expanded control; a separate production validation run disables it and checks the actual three-window route at ten million items with no Vulkan validation errors. Repeat the portable check on the final Release candidate.

Focused native tests cover high query IDs, row styles and window seams on all three Linux backends. Actual C-generated JSON and binary packets pass WebGPU color/width/cap checks; valid wrong-offset controls fail the pixel oracle. The straight-cache allocation regression also passes in the real native scene runner under AddressSanitizer. Independent review exposed scene-driver failures that the earlier cache-level tests had missed. The v4 correction now aborts an attempt on usable-source allocation or required upload failures, retains unconsumed material for cold partial paths/segments, and uses fresh source validity in planning and the paint-query guard. The same allocation/retry correction covers generated image quads. Independent source review found no remaining production blocker in this correction. All six new native transaction tests pass, and four real native controls fail when the old failure or cache behavior is restored. The query control now checks the public result before the private predicate. Final combined-source validation remains required.

The sphere correction at `e6c9aae6a` retains its source-bound silhouette, lighting, surface-depth, near/far and query evidence. Item-state raster qualification now also passes: three native Linux captures and actual WebGPU JSON/binary captures are byte-identical for authored white, hover-scaled red and selection-scaled blue spheres. An independent orthographic-circle oracle checks color and radius, and disabling state words fails it. Exact source, executable, packet and raw-capture identities remain in ignored review evidence. Consumer, physical-platform and final package gates remain separate.

Dense-line integration includes the GPU envelope producer and the AUTO decision, execution-scope, warning and transaction machinery. The current query correction builds and passes all 37 focused envelope checks and ten AUTO checks. A CURRENT query uses the figure's latest successful execution context, including empty frames and hidden attachments, while each attachment retains its own hysteresis. Failed attempts do not advance that context. Request-scoped panel planning is reused across participants, and layout failures terminate with `GPU_EXEC_FAILED` rather than exposing content behind a missing blocker. Independent review and actual old-object controls cover both failure consumers and execution-context selection.

Ten real WASM/WebGPU bridge cases pass family blocker/miss, shared identity blocker/background/foreground/miss, reserved PLOT with four-sample MSAA, and injected layout failure followed by recovery. Setup and actual GPU readback are separated from delayed WASM decoding, with heap churn between them. The failed-scale regression also exposed and fixed a real PLOT mismatch: all representation facts now use one successful context and restore the attempted live scalars after planning. Earlier native-generated browser family packets retain twelve passing cases and four failing old PLOT controls. A separate 11,185,025-row replay crosses the 128 MiB binding boundary: three native GPU readbacks and browser JSON/binary replay produce identical instance bytes, retain both seam extrema and agree with an independent edge oracle. Removing the second window's coordinate-resolution dispatch fails the endpoint oracle. These source-bound results do not establish final-source acceptance. The production table now contains two measured Linux x86_64 Release rows, restricted to exact native borrowed desktop contexts and one path attachment. Other contexts remain uncalibrated. The [calibration record](../../spec/scene/implementation/PATH_AUTO_CALIBRATION.md) gives the measured domains, fitting method and limits; synthetic decision tests remain separate.

The maintainer approved the bounded buffer-backed bind-group retirement contract and its matching RC4 native/browser implementation and tests. The implementation is locally committed as `298019050`. The native DRP2 suite passes 169/169 tests; borrowed completion-order, cancellation and allocation-failure cases pass on discrete, integrated and software Vulkan, including software sanitizer checks. Real Chrome/WebGPU retirement preserves identical pixels through JSON and binary packets and releases retained ownership after completion. Controlled browser tests cover rollback, failed proof, reset and overlapping calls; independent review found no remaining issue within that bounded contract. The persistent producer regression now passes its six-cycle pixel and ownership checks on all three Linux backends at the recorded intermediate source. It exposed generic panel-slot cache growth, fixed locally in `2c4df5323` by reusing destroyed slots with fresh identities. Five CPU regressions cover capacity, initialization failure, queued queries and retained interactions; the combined scene-graph suite passes 378/378. Independent review found no remaining issue in that bounded panel-lifetime correction. Measured AUTO profiles and final-source qualification remain pending. The pre-change reproducer showed that persistent semantic replay accepts the initial envelope frame but rejects its later group destruction. The proposed exception covers buffer-backed groups only, preserves open/unsubmitted capture rejection, and requires completion-safe native/browser retention. The [DRP2 lifetime rules](../../spec/drp2/LIFETIMES.md#submission-and-destruction-safety) now record the approved exception; dense-line integration and final-candidate platform acceptance remain pending. The broad WASM smoke suite passes after correcting composite children to use ordinary attachment creation. Curved graph edges now emit on both shader routes and retain committed public path status; restoring the old attachment implementation fails the emission regression. The existing graph demo also renders on its live WebGPU route. Final-candidate GPU-envelope and calibrated-AUTO acceptance remain subject to the combined checks below.

The recorded graph/query checkpoint, before the current cost-model and lifetime drafts, passes all 373 selected scene-graph cases both normally and under AddressSanitizer, UndefinedBehaviorSanitizer and leak detection with the software Vulkan driver, without skipped cases or an explicit leak suppression. The instrumented build retains the repository ignorelist. Earlier 367-case evidence remains source-bound. The approved lifetime extension, actual submitted-generation/browser cleanup, measured production profiles and final Release qualification remain separate gates.

The v4 checkpoint passes 338 native scene-graph checks. The full 338-case scene-graph suite also passes AddressSanitizer and leak detection with the software Vulkan ICD, without suppressions or skips; the 22-case stroke suite passes separately. Three test-owned command-pointer lifetime mistakes were corrected without weakening the assertions. The native three-device matrix passes 14 GTAO checks, seven owned-raster checks, segment row/style and window-seam checks, high-ID queries and the empty-panel check on each backend, without validation diagnostics. Independent review of the latest raster/GTAO follow-up found a root checker output-width mismatch; the local counter is now correctly 64 bits and the instrumented checks pass. These are intermediate source checkpoints, not final candidate acceptance. Read-only IBL qualification passes all 25 selected native integration tests without skips. The unchanged Matplotlib corpus completes 32 figures with no runner errors; its 64 initial/panned captures and 24 captures from the three in-memory U11/U22 workaround-removal variants match their earlier f38 counterparts byte for byte. Existing extent findings are unchanged. The unsupported-family depth-cue diagnostic comes from the bridge applying cueing to every exact-3D visual and ignoring the return value; it also appears on the earlier baselines. Consumer sources, pins and baselines remain unchanged. No candidate freeze is claimed. Final exact-source integration, consumer workloads, Release wheel contents/dependencies and physical macOS/Windows checks remain pending. Local implementation, review and evidence preparation continue without publication.

NVIDIA leak detection remains a reported limitation. The current trace maps every unresolved allocation frame in the traced case to NVIDIA GL core 595.112.07. A minimal Vulkan instance/device create-destroy program, with no Datoviz library and Vulkan layers disabled, independently reports 11 retained allocations after one lifecycle and 33 after three; the software driver reports none in either run. This reproduces the observed allocation signature independently of Datoviz. It does not turn the NVIDIA sanitizer run into a pass or exclude every possible engine leak. No leak suppression or speculative engine cleanup workaround was added.

## Raster coordinates and path precision

Software Vulkan interpolated path-local pixel coordinates inaccurately across a giant offscreen miter proxy, causing an expected interior query hit to disappear. The correction uses the fragment raster position minus the effective viewport origin in native and WGSL color and identity shaders. Scene now shares snapped pixel edges between viewport/scissor commands and shader uniforms. Logical layout and raw DRP2 commands retain their existing contracts. Tests retain the original geometric hit requirement and cover endpoint disks, offset panels, PLOT/TARGET selection and fractional DPI.

The current combined worktree passes the 14-mode path viewport test and the 12-mode snapped-empty panel test on all three Linux devices. The empty-panel test also fails against the pre-fix emitter. It checks that an empty panel cannot abort a visible panel or suppress the required figure clear. Fourteen C-emitted browser scenes pass through both canonical JSON and binary packets, including borrowed fractional viewports and an adjacent clear sentinel. The owned-product follow-up now preserves the floor allocation origin, includes the forced positive pixel footprint, crops presentation content and uses the effective emission target as the physical grid. Twenty direct/owned opaque/transparent boundary frames pass on each Linux backend. Sampled binding fingerprints track same-ID texture replacement; simultaneous consumers retain distinct mapping uniforms. Final combined-source, consumer and physical-platform acceptance remain pending.

Browser replay also exposed ignored canonical JSON resolve targets. Commits `8c2c5c953` and `d3eb4fdd0` add shared flat/nested target handling, use Vulkan AVERAGE mode 2, and test resolve-texture lifetime guards through open, recorded and submitted work. Actual C-emitted MSAA packets pass browser replay. The first implementation used the wrong nested mode value; the follow-up corrects it, so the first commit alone is not qualified.


GTAO now reconstructs from the actual captured PANEL/PLOT/TARGET viewport and requires coherent view/projection matrices across nonempty captures. Thirty-six native comparisons across the three Linux backends, both projections and raw/denoised visibility match standalone viewport references byte for byte. Restoring the old PANEL-only fact breaks every raw PLOT/TARGET comparison; two denoised controls remain within one byte and are reported as insensitive at that tolerance. The initial sphere covariance fixture is preserved but excluded from this byte-equivalence claim because its edge dither depends on absolute fragment coordinates. Existing sphere GTAO contact and stability gates remain required independently.

The GTAO follow-up also preserves figure emission for supported extreme-range cameras, checks actual bound capture matrices, and covers mixed-cohort refusal/retry and target-only changes. FIXED attachments retain their existing policy of not writing world depth or entering surface capture. An all-clipped plot exposed a contract-checker mismatch: the renderer omitted a draw that the checker still counted. The corrected checker receives the actual emission target and skips only canonically empty work, with negative tests retaining rejection of missing nonempty draws and wrong ordered ranges. Independent source review found no additional blocker after the checker counter correction; final combined-source gates remain required. Commit `9d39d9b36` separately adds both precompiled GTAO denoiser axes in each color pipeline; its regression fails on the previous runtime-compilation fallback.


### Local Linux candidate for maintainer review

The renderer implementation is locally committed in `a67c522c9`, with its required private context header tracked in `8b9cc5d72`. Browser execution ownership and host replacement are in `b43b1b1ab`; `3d9a53221` fixes the live-page callback and checks both entry modules and queued page-hide disposal. Navigation-source cancellation is corrected in `e3c2d8521`: destroying its source cancels a retained drag without activating the fallback plane or changing the controller pose. Independent review and an in-memory reversal verify that regression.

Linux qualification passes 1,070/1,070 scene cases and 168/168 DRP2 cases, without skips. Persistent envelope ownership, envelope queries, spheres and segments pass focused checks on all three Linux backends. Intel and software Vulkan also pass 52 volume and 14 GTAO cases each. Software Vulkan passes AddressSanitizer, UndefinedBehaviorSanitizer and leak detection for 378 scene-graph cases, the persistent producer and three navigation cases, without explicit leak suppressions. The NVIDIA-only leak signature reproduced earlier in a Vulkan-only control remains an external-driver limitation; these results do not claim NVIDIA leak-clean execution.

The calibrated AUTO candidate passes 120 production-table replay runs and twelve captures on the discrete and integrated GPUs; all six image pairs match the explicit effective mode exactly. Warm STROKED entry preserves valid geometry, while THIN switches still invalidate shared resources. Single-attachment rows refuse shared paths because another attachment may need the STROKED rebuild. Conservative choices, timing-bound misses and slower observations remain recorded. The warning threshold stays disabled until a frame-budget target is qualified. The [calibration record](../../spec/scene/implementation/PATH_AUTO_CALIBRATION.md) defines these limits.

The WASM build, bridge smoke, host sequencing tests and WebGPU runner checks pass. Ten actual WebGPU query/readback cases cover delayed decoding, blockers, identity, PLOT/MSAA and failure recovery. The live path, sphere and graph routes pass rendering, interaction, resize and disposal checks; those route checks do not replace the earlier independent semantic image oracles. Actual Chrome retirement preserves pixels through JSON and binary packets, attributes GPU errors to the correct runtime, and passes demo switching, recovery and animation disposal. Documentation build and status checks pass with the SDK environment; no website is deployed.

The local manylinux x86_64 Release wheel is built from `8b9cc5d72`, with SHA-256 `dae177e21a73958e79451a633959bef7bfc3fdfa02170f405abd6a84b6638d08`. Its eleven native binaries pass static dependency, loading-path, GLIBC and license-payload checks. Installed C/Python rendering, precompiled shaders, runtime shader compilation and CMake consumers pass. Runtime checks pass relocation, loaded-library closure, validation off by default, rendering without layers and a validation positive control. The Khronos validation runtime is not bundled. The installed wheel selects ENVELOPE for 100k-point updates through both C and Python; NVIDIA and Intel C probes pass. A ten-million-segment installed-wheel run records three indexed windows in each of twenty frames with `fullDrawIndexUint32` disabled, validation enabled and no VUIDs or timestamp overflow; its capture matches the earlier portable reference exactly. These checks identify the exact wheel; later browser/test-only changes are outside its payload.

Read-only consumer qualification passes all 25 selected IBL integration tests. The unchanged Matplotlib corpus renders 32 figures with no errors; all 64 initial/panned captures match the preceding checkpoint. Its existing extent discrepancies remain observations rather than resolved parity claims. Consumer inputs, workarounds, pins and baselines are unchanged.

The ignored local review under `build/rc4-renderer-preparation/review/` retains comparative screenshots and videos, calibration evidence and a wheel inventory. Physical macOS/Windows qualification and the optional Qt provider remain pending. Earlier performance comparisons and semantic oracles retain their recorded source identities. This local candidate is ready for maintainer review; it is not a freeze, merge, tag, publication or consumer-baseline promotion.
