# Datoviz v0.4 Dispatch

The active branch is `main`. RC2 is closed; RC3 is the next release milestone, followed by RC4 and final v0.4.0. Current preparation is recorded in [STATUS.md](STATUS.md) and the [2026-09-08 candidate preparation](RELEASE.md#rc3-preparation-before-maintainer-review-2026-09-08); published artifacts retain their recorded evidence.

Start with [final freeze validation](STATUS.md#final-freeze-validation-2026-12-04). Wheels, hosted conformance, general CI and current physical package controls pass. Documentation and all 92 expected WebGPU live routes pass the fresh sweep. Current-source base conda checks pass on Linux, Windows and Mac. The vcpkg manifest-discovery correction is published as `2fbe1bc8b`; its targeted run reached dependency builds, then failed on a removed MSYS2 tool archive. Published follow-up `402525c33` supplies pkg-config and passes the removed-archive stage. Published CMake correction `2399d9ad1` gets through dependency builds; run `47432832234` fails during Datoviz configuration. GitHub rejects the cross-drive log upload, so a local follow-up stages logs inside the checkout and prints the configure tail. The actual configure error remains pending retained diagnostics. Modified Microsoft runtime bytes, Graphite2 source availability, human acceptance and final candidate selection still prevent freeze. Preserve accepted course, documentation, media and RC4 scope decisions.

Use [../../AGENTS.md](../../AGENTS.md) for ordinary implementation routing. For current Linux hardware evidence and the macOS/Windows return sequence, use [the current development queue](STATUS.md#next-development-checks). For historical Windows/Linux stack/build validation, desktop review and the initial video-fallback finding, use [the next-session handoff](HANDOFF_WINDOWS_VALIDATION.md#next-session-handoff-2026-11-25). RC3 freeze waits for the maintainer’s review of the readiness package. Read [STATUS.md](STATUS.md) when work affects release scope or readiness and [RELEASE.md](RELEASE.md) for release planning or packaging. Read only the matching lanes below.

## Task Routes

| Lane | Context |
| --- | --- |
| Agent instructions | [Follow-up status and recommended order](AGENT_INSTRUCTIONS_FOLLOWUP.md); not a release gate |
| Autonomous Linux code hardening | [Fractal campaign evidence and follow-ups](FRACTAL_CODE_HARDENING.md); completed transactional buffer growth, constructor/import/readback failure coverage, vendor and NVIDIA diagnosis, and bounded prose passes |
| Documentation and media | [Documentation gates](DOCUMENTATION.md), [current 69-image reference review](GALLERY_REFERENCE_REVIEW.md), [visual pilot and required rollout review](HANDOFF_VISUAL_DOCUMENTATION_PASS.md) |
| Vulkan course | [Execution queue](VKLITE_GRAPHICS_TUTORIAL.md), [durable contract](../../spec/docs/VKLITE_GRAPHICS_TUTORIAL.md) |
| Packaging | [C/C++ distribution](C_DISTRIBUTION.md), [exact-artifact checklist](DISTRIBUTION_RELEASE_CHECKLIST.md) |
| Qt/PyQt | [Provider sequence and local proof](QT_MACOS_VULKAN_HANDOFF.md); source hosting captures now pass on all three physical platforms; default provider publication remains RC4, with historical package/dependency limitations retained in the lane record |
| Physical platforms | [GPU selection](HANDOFF_GPU_SELECTION.md), [Windows baseline and remaining matrix](HANDOFF_WINDOWS_VALIDATION.md) |
| Frame pacing | [Interaction latency contract and benchmarks](../../spec/testing/INTERACTION_LATENCY.md) |
| Render products | [Graph techniques](../../spec/scene/implementation/GRAPH_TECHNIQUES.md), [occlusion](../../spec/scene/implementation/OCCLUSION_EFFECTS.md), [transparency/MSAA](../../spec/scene/implementation/TRANSPARENCY_MSAA.md); [landing evidence](RC3_RENDER_PRODUCTS_LANDING.md) and [affected QA](RC3_RENDER_PRODUCTS_AFFECTED_QA.md) |
| Scientific 3D profile | [Required v0.4 native profile](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md), [release handoff](SCIENTIFIC_3D_PROFILE_HANDOFF.md); narrow RC3 guards, effective-alpha corrections, and local validation are complete at `d0e904705`; exact-candidate proof remains; RC4 delivers non-volume scientific 3D composition and integration acceptance; RC5 is contingency only for substantial remaining gaps or feedback |
| Canonical input routing | [RC3 correction and validation](INPUT_ROUTING_HANDOFF.md); gesture ownership and committed-buffer-growth fixes are integrated in main; application-baseline promotion and exact-candidate evidence remain separate gates |
| Input and mesh updates | [Integrated issues #139/#140](ISSUES_139_140_HANDOFF.md) |
| Rolling fields and surfaces | [Issue #138 benchmarks and RC4/post-v0.4 boundary](ISSUE_138_PERFORMANCE_HANDOFF.md) |
| Atlas and sampled fields | [Current capability, gaps, benchmark gates, and RC3/RC4/final/v0.5 allocation](ATLAS_SAMPLED_FIELDS_HANDOFF.md) |
| GSP and VisPy2 future integration | [Durable post-RC3 roadmap](../../spec/api/GSP_VISPY2_FUTURE_WORK.md); panel titles and exact image texel identity are not RC3 gates, while mesh-face picking is currently downstream GSP work |
| Interactive mesh performance | [Atlas-scale query, mesh-part, and GUI viewport evidence and implementation sequence](INTERACTIVE_MESH_PERFORMANCE_HANDOFF.md) |
| Polygon paint (RC3 rendering / RC4 queries) | [Rendering contract](../../spec/scene/semantics/POLYGON_PAINT.md), [current evidence and documentation handoff](GALLERY_REFERENCE_REVIEW.md#polygon-paint-implementation-2026-11-17), [RC4 query/device slice and issue drafts](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md); retain unsupported RC3 paint queries, bounded browser diagnosis, exact-candidate and canonical-media approval |
| Lighting | [Completed RC3 foundation](../../spec/scene/slices/RC3_LIGHTING_FOUNDATION_SLICE.md); preserve panel-light ownership and direct/indirect contracts; broader PBR and the optional multi-light showcase remain deferred |
| ImPlot and docking | [Deferred integration](GUI_IMPLOT_DOCKING_HANDOFF.md); keep the experimental example default-off and partial integration out of RC3 |
| Windows CUDA/Vulkan interop | [Status](../../docs/tasks/2026-08-02-windows-cuda-vulkan-interop/STATUS.md), [next steps](../../docs/tasks/2026-08-02-windows-cuda-vulkan-interop/NEXT_STEPS.md); non-blocking RC4 work unless explicitly promoted |
| Asset catalog and submodule migration | [Asset architecture](../../spec/data/ASSET_ARCHITECTURE.md); preserve protected `datoviz/data:v0.4-dev`, never repoint it to unrelated historical `data:main` |

## Release Evidence

For candidate validation, use [source-audit evidence](QA_SOURCE_AUDIT.md), [differential-QA evidence](QA_DIFFERENTIAL_CAMPAIGN.md), and the lane-specific records above. Evidence applies to its recorded commit and environment; unavailable physical or browser validation is not a pass.

For branch-policy work, read the completed [branch cutover](BRANCH_CUTOVER.md). Do not replay the cutover or rewrite RC history.

Release work prioritizes blockers and exact-candidate proof. Completed local checks do not replace artifact, hosted-platform, physical-platform, or maintainer-review gates in `STATUS.md` and `RELEASE.md`.
