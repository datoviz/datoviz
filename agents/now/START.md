# Datoviz v0.4 Dispatch

The [18 December RC4 scope](../../spec/release/RC_PROCESS.md#rc4-tutorial-and-installed-developer-experience-candidate) supersedes earlier milestone assignments below. Deferred checks remain open for final v0.4.0.

The active branch is `main`. RC4 is published on GitHub and PyPI as of 19 December 2026; tag `v0.4.0rc4` selects `1c4a4d93adc7341fb6d9421bcda0d672d8d8a413`. Published artifacts remain tied to that source. Earlier RC4 assignments below are historical where superseded by the 18 December scope. Final v0.4.0 follows, with RC5 only if substantial remaining work requires another candidate. Start with [the RC4 plan](RC4_PLAN.md) for open work and [STATUS.md](STATUS.md) for exact publication and validation evidence.

All required RC3 attended Linux, macOS and Windows gates passed, the six PyPI wheels are published, Android issue #166 is closed after exact-release success, and the website is deployed. Old candidate failures, freeze reminders and platform-unavailability statements are historical. Preserve their source identities without reopening completed gates.

Use [../../AGENTS.md](../../AGENTS.md) for ordinary implementation routing, [RELEASE.md](RELEASE.md) for release sequencing and the matching lane below for contracts and focused validation. RC3 evidence does not establish acceptance of changed RC4 source, packages or provider artifacts.

## Task Routes

| Lane | Context |
| --- | --- |
| Agent instructions | [Follow-up status and recommended order](AGENT_INSTRUCTIONS_FOLLOWUP.md); not a release gate |
| Autonomous Linux code hardening | [Fractal campaign evidence and follow-ups](FRACTAL_CODE_HARDENING.md); completed transactional buffer growth, constructor/import/readback failure coverage, vendor and NVIDIA diagnosis, and bounded prose passes |
| Documentation and media | [Documentation gates](DOCUMENTATION.md), [current 69-image reference review](GALLERY_REFERENCE_REVIEW.md), [accepted visual pilot and optional rollout](HANDOFF_VISUAL_DOCUMENTATION_PASS.md) |
| Vulkan course | [Execution queue](VKLITE_GRAPHICS_TUTORIAL.md), [durable contract](../../spec/docs/VKLITE_GRAPHICS_TUTORIAL.md) |
| Packaging | [C/C++ distribution](C_DISTRIBUTION.md), [exact-artifact checklist](DISTRIBUTION_RELEASE_CHECKLIST.md) |
| Qt/PyQt | [Provider sequence and local proof](QT_MACOS_VULKAN_HANDOFF.md); source hosting captures now pass on all three physical platforms; official provider-package acceptance follows RC4, with historical package/dependency limitations retained in the lane record |
| Physical platforms | [GPU selection](HANDOFF_GPU_SELECTION.md), [Windows baseline and remaining matrix](HANDOFF_WINDOWS_VALIDATION.md) |
| Frame pacing | [Interaction latency contract and benchmarks](../../spec/testing/INTERACTION_LATENCY.md) |
| Render products | [Graph techniques](../../spec/scene/implementation/GRAPH_TECHNIQUES.md), [occlusion](../../spec/scene/implementation/OCCLUSION_EFFECTS.md), [transparency/MSAA](../../spec/scene/implementation/TRANSPARENCY_MSAA.md); [landing evidence](RC3_RENDER_PRODUCTS_LANDING.md) and [affected QA](RC3_RENDER_PRODUCTS_AFFECTED_QA.md) |
| Scientific 3D profile | [Required v0.4 native profile](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md), [release handoff](SCIENTIFIC_3D_PROFILE_HANDOFF.md); RC3 is published; RC4 delivers non-volume scientific 3D composition and integration acceptance; RC5 is contingency only |
| Canonical input routing | [RC3 correction and validation](INPUT_ROUTING_HANDOFF.md); gesture ownership and committed-buffer-growth fixes are integrated in main; downstream application-baseline promotion and next-candidate acceptance remain separate gates |
| Input and mesh updates | [Integrated issues #139/#140](ISSUES_139_140_HANDOFF.md) |
| Rolling fields and surfaces | [Issue #138 benchmarks and RC4/post-v0.4 boundary](ISSUE_138_PERFORMANCE_HANDOFF.md) |
| Atlas and sampled fields | [Current capability, gaps, benchmark gates, and RC3/RC4/final/v0.5 allocation](ATLAS_SAMPLED_FIELDS_HANDOFF.md) |
| GSP and VisPy2 future integration | [Durable post-RC3 roadmap](../../spec/api/GSP_VISPY2_FUTURE_WORK.md); panel titles and exact image texel identity are not RC3 gates, while mesh-face picking is currently downstream GSP work |
| Matplotlib compatibility (VisPy2) | [Findings and audited execution plan](HANDOFF_MATPLOTLIB_COMPAT_RC4.md#rc4-execution-plan): data-hiding path bugs (U22 spike truncation, U11 NaN gaps), buffer placement/upload investigation (PERF1) and CPU-expanded segment/path geometry (PERF2), silent-failure checks, opaque-only capture (U10), 3D matrices, explicit update hints, dense-line modes and [native large-image limits (U26)](HANDOFF_MATPLOTLIB_COMPAT_RC4_ADDENDUM.md); local implementation approved on `rc4/renderer-correctness-performance`; optional scope and publication remain separate |
| Interactive mesh performance | [Atlas-scale query, mesh-part, and GUI viewport evidence and implementation sequence](INTERACTIVE_MESH_PERFORMANCE_HANDOFF.md) |
| Polygon paint (RC3 rendering / RC4 queries) | [Rendering contract](../../spec/scene/semantics/POLYGON_PAINT.md), [current evidence and documentation handoff](GALLERY_REFERENCE_REVIEW.md#polygon-paint-implementation-2026-11-17), [RC4 query/device slice and issue drafts](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md); preserve published RC3 query limitations; RC4 query/device acceptance and canonical-media approval remain separate |
| Lighting | [Completed RC3 foundation](../../spec/scene/slices/RC3_LIGHTING_FOUNDATION_SLICE.md); preserve panel-light ownership and direct/indirect contracts; broader PBR and the optional multi-light showcase remain deferred |
| ImPlot and docking | [Deferred integration](GUI_IMPLOT_DOCKING_HANDOFF.md); keep the experimental example default-off until a complete integration is approved |
| Windows CUDA/Vulkan interop | [Status](../../docs/tasks/2026-08-02-windows-cuda-vulkan-interop/STATUS.md), [next steps](../../docs/tasks/2026-08-02-windows-cuda-vulkan-interop/NEXT_STEPS.md); non-blocking RC4 work unless explicitly promoted |
| Asset catalog and submodule migration | [Asset architecture](../../spec/data/ASSET_ARCHITECTURE.md); preserve protected `datoviz/data:v0.4-dev`, never repoint it to unrelated historical `data:main` |

## Release Evidence

For candidate validation, use [source-audit evidence](QA_SOURCE_AUDIT.md), [differential-QA evidence](QA_DIFFERENTIAL_CAMPAIGN.md), and the lane-specific records above. Evidence applies to its recorded commit and environment; unavailable physical or browser validation is not a pass.

For branch-policy work, read the completed [branch cutover](BRANCH_CUTOVER.md). Do not replay the cutover or rewrite RC history.

Release work prioritizes blockers and exact-candidate proof. Completed local checks do not replace artifact, hosted-platform, physical-platform, or maintainer-review gates in `STATUS.md` and `RELEASE.md`.
