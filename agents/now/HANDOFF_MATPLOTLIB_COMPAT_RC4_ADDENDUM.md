# Matplotlib-Compatibility Handoff: Addendum (2026-12-07)

Additions to [HANDOFF_MATPLOTLIB_COMPAT_RC4.md](HANDOFF_MATPLOTLIB_COMPAT_RC4.md) from results that arrived after its execution-plan commit (`5c286c527`). Same source study, same conventions: rc3 unless stated, RTX 5090 (driver 595.112.07, Linux, GPU also drives the desktop), frame times waited with `dvz_device_wait`. Raw data: `experiments/matplotlib_compat/results/bench_full_huge_r1.json` in the vispy2 worktree `vispy2-mpl-compat` (branch `research/matplotlib-compat`, commit `b0657a6`).

Integration status: incorporated into [the execution plan](HANDOFF_MATPLOTLIB_COMPAT_RC4.md#rc4-execution-plan), including MC13 for U26. The original plan audit predates this addendum. The table below was checked against the raw JSON during integration; process RSS and whole-device GPU counters are distinct, and neither is a peak-memory trace.

## 1. Huge-size results (input for PERF1/PERF2 baselines and the memory preflight)

| Workload | Waited frame | First frame | Time to first view | Matplotlib Agg redraw | GPU memory change | Process RSS change |
| --- | --- | --- | --- | --- | --- | --- |
| Scatter 3e7 points | 58 ms | 1.5 s | 98.5 s (Matplotlib extraction dominates) | not run (estimated about 90 s per draw) | +103 MiB | +2.42 GiB |
| Line 1e8 samples, drawn as segments | 1377 ms | 24.0 s | 41.8 s | 3.9 s | +199 MiB | +48.60 GiB |
| Recording 384 × 300k samples (1.15e8), as segments | 1477 ms | 27.8 s | 50.3 s | 7.9 s | +118 MiB | +56.00 GiB (live RSS 65.40 GiB) |

- Memory changes above use `B_gpu_direct` before-build and after-first-frame samples; `*_mb` fields are recorded in MiB. They do not measure upload peaks. The maintainer separately reported whole-desktop memory use near 75% of 125 GB; that is not process RSS.
- Agg line and recording redraw figures each come from one timed draw, not a repeated distribution. The scatter Agg figure is extrapolated and was not run.
- These sizes extend the PERF1 and PERF2 pattern from the 1e6–1e7 table in the main handoff.
- GPU memory barely grows while process RSS grows by about 500 B per segment.
- Waited frame time scales with the CPU stroke-quad cache size: 152 B per segment × 1e8 = 15.2 GB in 1.38 s.
- This is still a bytes-per-frame *estimate*, not a measured bus bandwidth, as the plan's audit notes. The MC04 placement inspection remains the proof.
- **Implication for the plan.** At 1e8 segments, rc3 redraw is faster than Agg in this run (1.38 s versus 3.9 s), while its first frame is slower (24 s versus about 3.9 s). Time to first view also includes extraction and build work, so it must be reported separately. Large cases need the memory preflight that the plan already requires. The study reported substantial desktop memory pressure during the huge runs; sampled RSS alone does not establish how close the machine came to OOM.

## 2. New issue U26: native scenes cap 2D textures at 4096 regardless of the device

- **Symptom.** Uploading a 16384 × 16384 image (`dvz_image` with a sampled field) fails at frame emit: `app.c: _app_draw emit failed: max_texture_dimension_2d is too small for fixture texture upload`. A 4096 × 4096 image works. The RTX 5090 reports `maxImageDimension2D = 32768`, and the Intel iGPU and llvmpipe report 16384.
- **Cause** (source reading, `main` at the time of writing):
  - `dvz_capability_snapshot()` defaults `max_texture_dimension_2d` to 4096 and `max_buffer_size` to 256 MiB (`src/scene/frame_plan/capabilities.c:66`).
  - The native app's `_app_apply_runtime_caps` (`src/app/app.c`, around line 914) raises `max_buffer_size` from `VkPhysicalDeviceVulkan13Properties.maxBufferSize`, and `max_color_attachments`.
  - It never copies `limits.maxImageDimension2D`, so the 4096 WebGPU-style default stays in force on native Vulkan.
  - Other limits may have the same gap: `max_bind_groups` and `max_vertex_buffers` are not read from `maxBoundDescriptorSets` or `maxVertexInputBindings`. Check them in the same pass.
- **Why it matters.** Scientific images above 4096 px per side (microscopy, atlases, spectrograms, `imshow` of large arrays) fail on native even though the device supports them. The failure also only shows as a log line at emit time, not as an error from the call that set the data.
- **Fix.**
  - Fill `max_texture_dimension_2d`, and audit the other device-backed limits, from the active native device while respecting renderer restrictions. Keep conservative defaults without a device; WebGPU must use its negotiated device limits when available, not the native adapter maximum.
  - Reject an oversized texture at the earliest boundary with known effective device limits. A device-independent sampled-field setter cannot know a later target device; in that case provide structured validation at attachment/preflight/emit and propagate failure beyond a log line.
  - Separately, decide whether images larger than the device limit should be tiled automatically or rejected with a clear message. Automatic tiling changes sampling, seams and query identities; it remains a separate scope decision. The core plan uses explicit rejection above the effective limit.
- **Acceptance tests.**
  - On a device whose effective image/format/usage limits permit it, a 16384 × 16384 RGBA image renders and reads back correctly after memory preflight. Run small synthetic limit-boundary tests in CI; the physical large-image test needs source, staging, destination and readback headroom.
  - Above the effective device limit, validation fails at the earliest device-aware boundary with a message naming that limit. Automatic tiling requires a separately approved contract. Device-independent dimension/byte arithmetic errors must fail at the setter.
  - Native effective caps match the supported intersection of device limits, enabled features and renderer restrictions, with any clamp explained. Test mapping with small synthetic limits and compare applicable fields on a real device; format/usage-specific image limits also apply.

## 3. Notes on the existing plan

- **The plan's audit corrections are accepted.**
  - `HOST_VISIBLE` does not exclude `DEVICE_LOCAL` on ReBAR or UMA, so placement must be proven by inspecting the selected memory type (MC04).
  - Bytes divided by frame time is an estimate. The study's evidence for PERF1 remains `nvidia-smi` memory growth plus the source chain, not proof.
- **The study did not run** its planned runtime memory-type check, U22/U11 on `main`, or the slow-second-frame check. These are covered by MC01, MC02 and MC04.
- **The 1e7 3D point cloud** (`cloud3d:10000000`) was not run. A benchmark-harness bug misreported the U26 failure as a non-NVIDIA device and aborted the queue. This is a study-side bug, not a Datoviz issue.

Humanizer pass: this addendum was reviewed during integration, including the corrected timing comparison, explicit memory units and distinction between reported observations and current-main validation. No huge workload or live U26 reproduction was rerun for this documentation change.
