# RC4 Development And Final v0.4 Inventory

The [18 December RC4 scope](../../spec/release/RC_PROCESS.md#rc4-tutorial-and-installed-developer-experience-candidate) supersedes earlier milestone assignments below. Deferred checks remain open for final v0.4.0.

Status: RC3 is published. `main` is open for RC4 at `0.4.0rc4`, an unpublished candidate. Published installation instructions stay on RC3. Do not tag or publish development builds, move the RC3 tag, or reuse RC3 passing evidence for changed source/artifacts without an explicit valid reuse contract.

This inventory reconciles active handoffs and durable specs as of 2026-12-06. The original inventory contains 63 open items: 31 required, 20 optional and 12 conditional. The Matplotlib-compatibility/performance execution queue below adds planning items MC01–MC13; these are not silently counted as new release gates. A required acceptance row may cover existing implementation that still needs new-candidate proof; it does not necessarily mean a feature is missing. Optional work does not become a release gate merely because it appears here. A conditional row applies only when its stated scope or consumer need is admitted.

[Current release status](STATUS.md#published-rc4-2026-12-19) records RC4 publication on 19 December 2026. The inventory below preserves historical milestone assignments; the 18 December candidate scope governs RC4, and deferred checks remain open for final v0.4.0. [Release sequencing](RELEASE.md), [candidate policy](../../spec/release/RC_PROCESS.md) and [final readiness](../../spec/release/READINESS.md) define the gates. The 16-program course, RC3 wheel/native interaction acceptance, release publication, website/blog update and Android #166 tag request are complete. RC3 has no remaining publication gate.

Scientific 3D work is consolidated locally on `rc4/reconciliation-followups`, including current main fixes, browser identity observations and bounded query-scope lifecycle handling. Rows R09–R14 remain open for integration, real-data, platform and exact-artifact acceptance; see [the scientific handoff](SCIENTIFIC_3D_PROFILE_HANDOFF.md#local-rc4-consolidation-2026-12-07).

## RC4 rendering acceptance (17 December 2026)

The Linux rehearsal passed the two targeted checks below after 985fbf1da. Keep them as release gates on the final packaged artifacts. This supplements the historical inventory.

The local RC4 wheel emitted no GLSL in either replay. The one-million-point plot retained its camera and pixel checksums across three zoom and four pan steps. A staging trace saw two identical initial atlas transfers and none thereafter. Sharing the initial texture across visuals remains an optimization opportunity. The tests cover presentation copy and encode, weighted transparency, and tick relabeling. Additional atlas lifetime and recovery scenarios remain to be qualified.

- **Runtime compilation of built-in Vulkan shaders.** The desktop scatter path emitted presentation vertex and copy fragment shaders as GLSL. The Scientific 3D Mix example also emitted both weighted blended transparency resolve stages and an accumulation fragment shader as GLSL. Check the complete first-frame stream, including presentation copy and encode paths. Require precompiled SPIR-V for stock Vulkan rendering and zero source compiler calls in a fresh process. Exercise packaged artifacts. Keep explicit user shaders and WebGPU WGSL separate.
- **Repeated uploads of unchanged glyph textures.** With two labeled axes, three wheel steps and four drag moves each staged two identical 214 × 214 RGBA textures (366,368 bytes per move). Text preparation rebound the same sampled field and marked it dirty. After initial residency require zero unchanged atlas and point-buffer uploads on navigation. Verify real atlas growth, changed pixels, failed submission retries and resource recreation still upload when required. Check emitted commands and actual staging, with correct labels and view limits.

Reproduce with a 900 × 600 desktop scatter, one million points, one color and size, labeled axes, and wheel and drag input. Capture the full DRP2 stream and count source compiler calls and per-resource transfers. Include a hidden-axes control. Validate both direct Datoviz and the VisPy2/GSP integration.

## Start Here

1. Select one bounded implementation lane below, with an owner and focused acceptance checks. Keep measurement/process follow-ups separate from required runtime features.
2. Deliver the required scientific 3D profile, Qt provider packages, GPU paint queries, owned WebGPU device recovery and scoped WebGPU GTAO parity. Preserve advanced-volume and full-backend-parity deferrals.
3. Implement the existing release-tooling editorial approval contract; measure CI costs before choosing caching/concurrency changes. The editorial gate is required; CI optimization is a non-blocking follow-up.
4. Resolve tutorial API/reader feedback and run exact RC4 candidate gates. Use RC5 only if substantial remaining work or feedback justifies it; it is not an automatic milestone.
5. Before final v0.4, close final acceptance, metadata, citation, documentation and publication decisions. JOSS needs a submission/deferral disposition; acceptance by the journal is not a software-release gate.

Development identity is consistent across the native version header, Python metadata and citation metadata. `CITATION.cff` intentionally has no release date for this development version. Before freezing RC4, select the actual candidate version and fill publication metadata through the normal release process. The source-version setup does not build, freeze, tag or publish RC4 artifacts.

## Required RC4 And Final Work

| ID | Target | Work and admission condition | Main contract |
| --- | --- | --- | --- |
| R01 | RC4 | Freeze tutorial-facing public APIs and ownership. | [RC_PROCESS.md](../../spec/release/RC_PROCESS.md) — RC4: Tutorial And Installed Developer Experience Candidate; line 60 |
| R02 | RC4 | Prove all 16 chapters and epilogue against exact installed RC4 packages. | [VKLITE_GRAPHICS_TUTORIAL.md](../../spec/docs/VKLITE_GRAPHICS_TUTORIAL.md) — Validation; line 112 |
| R03 | RC4 | Complete supported-platform tutorial interactive acceptance. | [RC_PROCESS.md](../../spec/release/RC_PROCESS.md) — RC4: Tutorial And Installed Developer Experience Candidate; line 60 |
| R04 | RC4 | Complete independent-reader and exact-candidate tutorial documentation acceptance. | [VKLITE_GRAPHICS_TUTORIAL.md](../../spec/docs/VKLITE_GRAPHICS_TUTORIAL.md) — Validation; line 112 |
| R05 | RC4 | Publish and validate split managed Qt/PyQt/qtbridge provider artifacts. | [RC_PROCESS.md](../../spec/release/RC_PROCESS.md) — RC4: Tutorial And Installed Developer Experience Candidate; line 60 |
| R06 | RC4 | Deliver full WebGPU GTAO semantic parity. | [RC3_LIGHTING_FOUNDATION_SLICE.md](../../spec/scene/slices/RC3_LIGHTING_FOUNDATION_SLICE.md) — Required Tests; line 65 |
| R07 | RC4 | Compose GPU paint picking with semantic region IDs. | [RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md) — Issue Draft 1: Composed GPU Paint Picking; line 15 |
| R08 | RC4 | Own WebGPU device generations and replace lost devices. | [RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md) — Issue Draft 2: WebGPU Device Ownership And Loss Replacement; line 35 |
| R09 | RC4; before final v0.4 | Deliver shared scientific mesh/point/sampled-plane WBOIT. | [V04_SCIENTIFIC_3D_PROFILE.md](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md) — Required native behavior; line 5 |
| R10 | RC4; before final v0.4 | Validate opaque analytic spheres and scientific trajectories in mixed profile. | [V04_SCIENTIFIC_3D_PROFILE.md](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md) — Required native behavior; line 5 |
| R11 | RC4; before final v0.4 | Validate scientific queries, stable identities and retained updates. | [V04_SCIENTIFIC_3D_PROFILE.md](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md) — Required native behavior; line 16 |
| R12 | RC4; before final v0.4 | Deliver linked scientific 2D views and interaction/output acceptance. | [V04_SCIENTIFIC_3D_PROFILE.md](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md) — Required native behavior; line 17 |
| R13 | RC4; before final v0.4 | Prove IBL package port and volume-free navigator with real data. | [V04_SCIENTIFIC_3D_PROFILE.md](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md) — Engine and package ownership; line 24 |
| R14 | before final v0.4 | Close scientific profile matrix on frozen artifacts and resolve feedback. | [V04_SCIENTIFIC_3D_PROFILE.md](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md) — Release sequence; line 32 |
| R16 | RC4 | Implement release communication approval in existing release tooling. | [RELEASE_AUTOMATION.md](../../spec/release/RELEASE_AUTOMATION.md) — Release Communication Approval (RC4); line 47 |
| R17 | RC4; before final v0.4 | Resolve RC4 feedback and publish targeted final notes. | [RC_PROCESS.md](../../spec/release/RC_PROCESS.md) — Required RC Notes; line 98 |
| R18 | before final v0.4 | Close feature and public API freeze inventories. | [READINESS.md](../../spec/release/READINESS.md) — Freeze Policy; line 8 |
| R19 | RC4; before final v0.4 | Refresh bounded release quality and safety audits. | [READINESS.md](../../spec/release/READINESS.md) — Release Readiness Audits; line 34 |
| R20 | RC4; before final v0.4 | Run exact-candidate source, graphics, bindings and documentation gates. | [READINESS.md](../../spec/release/READINESS.md) — Validation Matrix; line 53 |
| R21 | RC4; before final v0.4 | Build and verify final source archive/wheels and installed consumers. | [READINESS.md](../../spec/release/READINESS.md) — Release-Blocking Checklists; line 104 |
| R22 | before final v0.4 | Finalize citation metadata, Zenodo archive and DOI/date values. | [READINESS.md](../../spec/release/READINESS.md) — Release-Blocking Checklists; line 100 |
| R23 | before final v0.4 | Record JOSS submission disposition. | [READINESS.md](../../spec/release/READINESS.md) — Release-Blocking Checklists; line 118 |
| R24 | before final v0.4 | Generate and approve current final launch media and communication. | [COMMUNICATION.md](../../spec/release/COMMUNICATION.md) — Blog And Announcement Assets; line 46 |
| R25 | before final v0.4 | Review final gallery candidate table, licenses and scientist outreach. | [GALLERY_OUTREACH.md](../../spec/release/GALLERY_OUTREACH.md) — Outreach Policy; line 60 |
| R26 | final v0.4 | Publish reproducible final v0.4 artifacts, pinned docs and release notes. | [RC_PROCESS.md](../../spec/release/RC_PROCESS.md) — Final v0.4.0; line 84 |
| R45 | before v0.4 API freeze | Resolve font dependent-lifetime policy and reusable capacity before freeze. | [FONT_ARCHITECTURE.md](../../spec/data/FONT_ARCHITECTURE.md) — Public Contract; line 60 |
| R52 | before final v0.4 | Classify final public feature/example coverage and legacy pages. | [EXAMPLE_COVERAGE.md](../../spec/docs/EXAMPLE_COVERAGE.md) — Legacy Gallery Handling; line 384 |
| R53 | before final v0.4 | Run exact final raster color conformance. | [COLOR_MANAGEMENT.md](../../spec/scene/semantics/COLOR_MANAGEMENT.md) — Conformance Requirements; line 80 |
| R54 | before final v0.4 | Verify retained-object destroy/detach/reuse semantics at API freeze. | [OBJECT_LIFECYCLE.md](../../spec/scene/api/OBJECT_LIFECYCLE.md) — Summary; line 10 |
| R55 | before final v0.4 | Final font-role, atlas, custom-source, DPI and license acceptance. | [FONT_ARCHITECTURE.md](../../spec/data/FONT_ARCHITECTURE.md) — Acceptance; line 153 |
| R63 | Final v0.4.0 | Final physical validation or approved exceptions. Record exact candidate/platform evidence or explicit maintainer-approved exceptions. | [RELEASE.md](../../agents/now/RELEASE.md) — 4. Final `v0.4.0`; line 102 |

## Local Implementation Status, 2026-12-09

R06, R07, R08 and R16 have local implementations on `rc4/renderer-correctness-performance`, with Linux evidence only. A local implementation is not approval or acceptance: each row stays open until its exact combined candidate, platform and maintainer gates pass.

| Row | Local implementation | Open acceptance |
| --- | --- | --- |
| R06 | WGSL GTAO with indirect-only semantics; the protein live route uses it. See [lighting slice status](../../spec/scene/slices/RC3_LIGHTING_FOUNDATION_SLICE.md). | WebGPU MSAA and alpha-to-coverage GTAO stay unsupported; other platforms and browsers; frozen candidate. |
| R07 | Native and WebGPU polygon paint picking with semantic region IDs. See [slice status](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md#implementation-status). | Admitted image paint is unsupported; other platforms and browsers; frozen candidate. |
| R08 | Owned WebGPU device generations with bounded loss replacement. See [slice status](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md#implementation-status). | Maintainer review of the session contract; other platforms and browsers; frozen candidate. |
| R16 | Release-communication approval gate in `tools/release_automation.py`. See [contract status](../../spec/release/RELEASE_AUTOMATION.md#release-communication-approval-rc4). | Use on the real RC4 candidate with an exact approval manifest and maintainer approval. |

## Optional Planned Work

| ID | Target | Work and admission condition | Main contract |
| --- | --- | --- | --- |
| R27 | RC4 | Complete optional RC4 sampler-addressing foundation. | [SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md](../../spec/scene/proposals/future/SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md) — Milestone 2: Optional RC4 Sampler Completion; line 73 |
| R28 | RC4 | Complete optional RC4 sparse region tracking foundation. | [SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md](../../spec/scene/proposals/future/SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md) — Milestone 3: Optional RC4 Sparse Region Tracking; line 97 |
| R31 | RC4 | Port experimental CUDA/Vulkan interoperability to Windows/NVIDIA. | [NEXT_STEPS.md](../../docs/tasks/2026-08-02-windows-cuda-vulkan-interop/NEXT_STEPS.md) — Recommended Implementation Sequence; line 9 |
| R32 | RC4 | Assess coherent Vulkan toolchain refresh. | [EXTERNAL_DEPENDENCIES.md](../../spec/architecture/EXTERNAL_DEPENDENCIES.md) — RC4 refresh assessment (2026-11-17); line 18 |
| R33 | RC4 candidate work | Admit coherent ImPlot/cimplot family and paired context lifecycle. | [GUI_EXTENSIONS_AND_DOCKING.md](../../spec/architecture/GUI_EXTENSIONS_AND_DOCKING.md) — Migration; line 235 |
| R34 | RC4 candidate work | Implement declarative GUI docking independently of ImPlot slice. | [GUI_EXTENSIONS_AND_DOCKING.md](../../spec/architecture/GUI_EXTENSIONS_AND_DOCKING.md) — Docking Layout Model; line 130 |
| R35 | RC4 | Assess independently justified GLFW refresh. | [EXTERNAL_DEPENDENCIES.md](../../spec/architecture/EXTERNAL_DEPENDENCIES.md) — RC4 refresh assessment (2026-11-17); line 26 |
| R36 | RC4 | Assess independently justified cglm refresh. | [EXTERNAL_DEPENDENCIES.md](../../spec/architecture/EXTERNAL_DEPENDENCIES.md) — RC4 refresh assessment (2026-11-17); line 27 |
| R37 | RC4 | Assess independently justified MSDF tools refresh. | [EXTERNAL_DEPENDENCIES.md](../../spec/architecture/EXTERNAL_DEPENDENCIES.md) — RC4 refresh assessment (2026-11-17); line 28 |
| R38 | before final v0.4 | Measure mesh query performance and retain reproducible benchmark. | [GPU_QUERY_SYSTEM.md](../../spec/scene/interaction/GPU_QUERY_SYSTEM.md) — v0.4.0 Final: Measurement And Low-Risk Corrections; line 527 |
| R39 | before final v0.4 | Investigate low-risk indexed exact-face query optimization. | [GPU_QUERY_SYSTEM.md](../../spec/scene/interaction/GPU_QUERY_SYSTEM.md) — v0.4.0 Final: Measurement And Low-Risk Corrections; line 527 |
| R43 | post-RC3; non-blocking RC4 | Promote optional GSP Texture2D sampling integration. | [GSP_TEXTURE2D_MESH_PLAN.md](../../spec/scene/integration/GSP_TEXTURE2D_MESH_PLAN.md) — Boundary; line 8 |
| R46 | before v0.4 freeze only if admitted | Add public immutable memory-source font API. | [FONT_ARCHITECTURE.md](../../spec/data/FONT_ARCHITECTURE.md) — Ownership Model; line 31 |
| R47 | desirable before final v0.4 | Migrate documentation deployment to scoped hosted workflow. | [WEBSITE_DEPLOYMENT.md](../../spec/docs/WEBSITE_DEPLOYMENT.md) — Post-RC1 Migration; line 171 |
| R48 | RC4 when stable; otherwise post-v0.4 | Incrementally migrate optional bundles/gallery away from data/LFS. | [ASSET_ARCHITECTURE.md](../../spec/data/ASSET_ARCHITECTURE.md) — Phase 5: remove the active submodule; line 346 |
| R50 | v0.4+ optional | Optional point-light, PBR and multi-light showcase expansion. Broader PBR, material maps, HDR, tone mapping and image-based lighting may remain post-v0.4. | [MULTI_LIGHT_KLEIN_BOTTLE_SLICE.md](../../spec/scene/slices/MULTI_LIGHT_KLEIN_BOTTLE_SLICE.md) — Multi-Light Klein Bottle Slice; line 3 |
| R51 | v0.4 optional | Polish example polygon/glyph/gizmo/reference-grid presentation. | [V04_INTERACTION_AND_SHOWCASE_PLAN.md](../../spec/scene/examples/V04_INTERACTION_AND_SHOWCASE_PLAN.md) — Optional Remaining Polish; line 26 |
| R56 | RC4 candidate work | Migrate bars/bands to reusable paint ordering policy. | [POLYGON_PAINT.md](../../spec/scene/semantics/POLYGON_PAINT.md) — Related Composite Audit; line 67 |
| R58 | RC4 start | CI performance measurement and bounded optimization. Measure Windows then Linux/macOS; preserve exact-source and cold-release checks, coverage and audits. | [STATUS.md](../../agents/now/STATUS.md) — RC4 Gate; line 25 |
| R62 | RC4 | Video fallback redesign. Keep explicit backend, imported-memory ownership, CPU/readback and validation controls; required only for claimed automatic fallback. | [DISTRIBUTION_RELEASE_CHECKLIST.md](../../agents/now/DISTRIBUTION_RELEASE_CHECKLIST.md) — Change-Triggered Checks; line 26 |

## Conditional Work

| ID | Target | Work and admission condition | Main contract |
| --- | --- | --- | --- |
| R15 | after RC4 feedback | Decide whether substantial RC4 gaps require RC5. Substantial scientific-profile gaps or RC4 feedback require another implementation/conformance cycle. | [RC_PROCESS.md](../../spec/release/RC_PROCESS.md) — Final v0.4.0; line 95 |
| R29 | RC4 | Add deterministic scrolling-field demonstration. Both sampler and sparse-update foundations land before RC4 API freeze. | [SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md](../../spec/scene/proposals/future/SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md) — Milestone 4: RC4 Demonstration And v0.4 Final Freeze; line 123 |
| R30 | before final v0.4 | Validate/document/profile admitted sampler work at final freeze. One or both optional RC4 foundations are integrated. | [SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md](../../spec/scene/proposals/future/SAMPLED_FIELD_VIEWS_AND_INCREMENTAL_UPDATES.md) — Milestone 4: RC4 Demonstration And v0.4 Final Freeze; line 123 |
| R40 | RC4 candidate work | Requalify downstream GSP mesh-face and mixed-panel interaction. Downstream harness/consumer qualification is scheduled or reveals a concrete engine blocker. | [GSP_VISPY2_FUTURE_WORK.md](../../spec/api/GSP_VISPY2_FUTURE_WORK.md) — Recommended sequence; line 142 |
| R41 | RC4 only if promoted | Implement retained panel-title integration slice. Maintainer explicitly approves release-scope expansion. | [GSP_VISPY2_FUTURE_WORK.md](../../spec/api/GSP_VISPY2_FUTURE_WORK.md) — Panel title slice; line 19 |
| R42 | post-RC3; RC4 only if promoted | Specify and implement canonical exact image texel identity. Maintainer promotes contract and target/query choices into active release scope. | [GSP_VISPY2_FUTURE_WORK.md](../../spec/api/GSP_VISPY2_FUTURE_WORK.md) — Image sample and texel contracts; line 66 |
| R44 | RC4 only if consumer needs it | Add alpha-preserving PNG byte capture convenience. A concrete GSP integration requires PNG bytes before release. | [GSP_BACKEND_READINESS.md](../../spec/api/GSP_BACKEND_READINESS.md) — 0.3 Remaining RC/post-RC follow-up; line 121 |
| R49 | RC4/RC5 only if promoted | Keep point/sphere translucency and path OIT expansions optional. Concrete translucent use case is explicitly promoted. | [V04_SCIENTIFIC_3D_PROFILE.md](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md) — Required native behavior; line 5 |
| R57 | RC4/profile acceptance | Marker/pixel WBOIT expansion. Only required when used by an accepted scientific scenario. | [SCIENTIFIC_3D_PROFILE_HANDOFF.md](../../agents/now/SCIENTIFIC_3D_PROFILE_HANDOFF.md) — Historical source baseline and gaps; line 17 |
| R59 | RC4 | GPU-native scalar image sampling and colormap application. Promote only if representative AP/ML/DV benchmarks isolate renderer bottleneck and demonstrate gain; GLSL/WGSL/probes agree. | [ATLAS_SAMPLED_FIELDS_HANDOFF.md](../../agents/now/ATLAS_SAMPLED_FIELDS_HANDOFF.md) — Release allocation; line 23 |
| R60 | RC4 | Scalable 2D labels lookup. Promote only from measurements; reuse scalable volume storage-buffer design and prove large catalogs. | [ATLAS_SAMPLED_FIELDS_HANDOFF.md](../../agents/now/ATLAS_SAMPLED_FIELDS_HANDOFF.md) — Release allocation; line 23 |
| R61 | RC4 | Settle selected/all label boundary semantics. If optional sampled-field work proceeds, explicitly choose selected-only or all/selected mode. | [ATLAS_SAMPLED_FIELDS_HANDOFF.md](../../agents/now/ATLAS_SAMPLED_FIELDS_HANDOFF.md) — Release allocation; line 23 |

## Matplotlib Compatibility And Large-Data Performance

The local Linux renderer candidate is ready for maintainer review on `rc4/renderer-correctness-performance`. It includes the bounded path fixes, segment storage windows, sphere corrections, GPU envelope producer, measured AUTO rows and native/browser ownership checks. Final Linux source, installed-wheel and read-only consumer evidence is summarized in the [lane handoff](HANDOFF_MATPLOTLIB_COMPAT_RC4.md#local-linux-candidate-for-maintainer-review). Physical macOS/Windows and optional Qt-provider acceptance remain open; no release or consumer promotion is implied.

The maintainer requested a tracked plan for the updated Matplotlib-compatibility handoff on 2026-12-07. [The execution queue](HANDOFF_MATPLOTLIB_COMPAT_RC4.md#rc4-execution-plan) records MC01–MC13, acceptance checks, dependencies, intended commits, agent assignments and stopping conditions. The maintainer approved bounded local implementation on `rc4/renderer-correctness-performance`; changes to required release scope and publication remain separate decisions.

Prioritize current-main reproduction and silent path data loss, then actual buffer-placement inspection and coordinated allocation/upload repair. The queue also covers explicit public update hints before R01, segment/path representation, opt-in dense-line modes and extrema-preserving reduction, transparent RGBA capture, depth-aware composition, API diagnostics and exact-source consumer/performance qualification. The [later addendum](HANDOFF_MATPLOTLIB_COMPAT_RC4_ADDENDUM.md) adds native capability/large-image validation (U26/MC13) and huge-workload memory budgets; automatic image tiling remains a separate scope decision. U25's precompiled legacy blend fix is already integrated; preserve regression coverage. Earlier RC3 measurements are baselines, not current-main acceptance.

The transparent-capture consumer informs R44, but RGBA correctness and PNG-byte convenience are separate deliverables. Keep marker-edge attributes, clipping expansion and persistent pipeline caching optional unless explicitly included. Existing R05–R08 and scientific/platform/package gates remain independent. Do not promote consumer baselines, publish artifacts or infer physical-platform success from this plan.

## Completed And Deferred Boundaries

- RC3 course writing/previews, packaged-course checks and three-machine acceptance are complete. Reader feedback, advanced API freeze and future exact-candidate proof remain distinct.
- Base packaging, systematic wheel/native dependency audits, Graphite2 source access, Microsoft runtime disposition and release publication passed for RC3. Repeat affected checks for RC4/final; do not reopen RC3 because an earlier dated handoff says pending.
- Android #166 is closed after contributor testing of the exact RC3 source. Upstream python-for-android recipe integration and broader Android coverage are separate experimental work, not new Datoviz release blockers.
- RC3 lighting foundations, public color types, batched text APIs and core retained-object destroy functions exist. Final acceptance must test their contracts; historical proposal text is not a missing-feature checklist.
- Full native/WebGPU parity, advanced-volume composition, full PBR, logical field views, zero-copy/displaced-surface expansion, broad compute interop, v0.3 compatibility and long-term backend rewrites are not automatically required before final. The explicit RC4 GTAO parity row is narrower than full backend parity.
- High-level plotting, vector export, ontology boundary preparation and most consumer mesh-part tooling belong to GSP/VisPy2 or the application. Conditional downstream qualification does not silently expand the C engine.
- The owner left the repository changelog unchanged for RC3. The RC4 editorial gate must show its next exact changelog decision, notes and GitHub body before approval.
- RC3 is currently pinned first on News; update that choice when a later announcement should become primary.

## Audit And Maintenance

The inventory merges 56 spec entries and 34 handoff entries without losing the conditions of duplicate rows. Machine-readable provenance and explicit exclusions are in the local `build/rc4-transition/rc4-inventory.json`; this tracked plan is the durable review list. Historical release records remain dated and source-bound. When a row is completed, record the implementation and acceptance source/evidence, then update the linked lane and this list. Do not mark an entire family complete from one narrow pass.

Humanizer review covers this new inventory and transition prose. Unchanged historical source documents retain their previous review scope.
