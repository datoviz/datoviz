# Datoviz v0.4 Status

The [18 December RC4 scope](../../spec/release/RC_PROCESS.md#rc4-tutorial-and-installed-developer-experience-candidate) supersedes earlier milestone assignments below. Deferred checks remain open for final v0.4.0.

Status: `v0.4.0rc4` is published on GitHub and PyPI as of 2026-12-19. Earlier RC4 gate descriptions below retain their original scope where superseded by the 18 December candidate policy. RC4 is followed by final v0.4.0, with RC5 only if substantial scientific-profile gaps or reader feedback require another implementation cycle. Use [the RC4 plan](RC4_PLAN.md) for the consolidated work inventory and [release sequencing](RELEASE.md) for acceptance boundaries.

## Published RC4, 2026-12-19

Tag `v0.4.0rc4` selects source `1c4a4d93adc7341fb6d9421bcda0d672d8d8a413`. [GitHub release 489078622](https://github.com/datoviz/datoviz/releases/tag/v0.4.0rc4) is a published prerelease; all six wheels are on PyPI. Final packaging metadata edits preserved the executable code covered by the earlier three-machine qualification. Fresh production-index install checks ran on Linux; the Intel Mac hosted runner checks installation without GPU rendering. Managed Qt packaging and full optional-video-encoder platform coverage remain outside this candidate. See the [published release notes](../../docs/releases/v0.4.0rc4.md) for migration and the selection-card limitation.

Post-release website promotion remains separate from package publication. Local publication receipts are in `qualification/alpha-20261218/overnight/session-b-prep/release/proposed/` under the parent workspace (`RELEASED.md`, `datoviz-published.json`, `compare.json`, `push-ci.json` and `production-index/PASS.json`).

## Published RC3, 2026-12-06

Tag `v0.4.0rc3` selects source `8508abfe464e808cda7409b7ec27e82cb82eac8e`. [GitHub release 470744214](https://github.com/datoviz/datoviz/releases/tag/v0.4.0rc3) and all six exact PyPI wheels are published. [Install CI 47587108139](https://github.com/datoviz/datoviz/actions/runs/47587108139) passes all eight jobs and six platform profiles. Attended Linux, macOS and Windows gates pass. Contributor testing of the exact RC3 Android release succeeded; [issue #166](https://github.com/datoviz/datoviz/issues/166#issuecomment-7452157322) is closed, with [the maintainer acknowledgment](https://github.com/datoviz/datoviz/issues/166#issuecomment-7454821998) published. Android retains its documented experimental scope.

Published post-release documentation source `1fa793abedf7f2d58b9b87093497c22801fd5a70` has passing source checks. Website source `d9e1df126d3f2ef8f229dcf8a1961f4da454b2eb` is deployed, including the RC2/RC3 blog and revised course opening; all 15 live checks pass. These identities establish their recorded results, not acceptance of future RC4 source or packages.

Detailed local receipts remain in `build/rc3-preparation/2026-12-05-8508abfe4-validation/NEXT-SESSION.md` and `build/blog-review/2026-12-06-rc2-rc3/with-course-opening/publication/execution-summary.json`. Do not replay old freeze, publication, machine-unavailability or website-approval instructions as current blockers.

## Next Development Checks

The release owner coordinates RC4 acceptance. Lane owners should choose one bounded item from [the RC4 plan](RC4_PLAN.md), implement its documented contract, and stop after its focused checks and affected release checks pass. Required lanes are the scientific 3D profile, course/API acceptance, official Qt/PyQt provider packages, composed paint picking, WebGPU device lifecycle and scoped WebGPU GTAO parity. Optional work retains its own measurement or scope conditions.

Preserve accepted course figures, proofreading, the four-page visual pilot, homepage media and the published release. Broader visual rollout and canonical image promotion remain separate decisions. The source-hosted Qt captures and published base wheels do not close exact official provider-package acceptance. Rerun affected checks against the next selected artifact; never transfer RC3 evidence to changed artifacts without the recorded reuse contract.

## Historical RC3 Findings

The December 5 wheel candidate `82631312d` failed attended Linux picking because four Python demos handled both pointer press and logical click. Its correction and regressions preceded selected source `8508abfe4`; the published candidate's attended gates are complete. Preserve the earlier rejection as evidence about that earlier candidate, not an open RC4 picking defect.

Earlier source, provider and physical-platform results remain at their recorded identities in the lane handoffs. In particular, the November Windows source matrices, October Qt package trust limitation and local scientific-profile tests do not establish universal backend, architecture or provider-package coverage. The detailed preparation chronology remains in Git history and the local RC3 receipts.

## RC4 Gate

The complete 16-chapter course ships in RC3; RC4 resolves reader feedback, regenerates previews from the frozen candidate, freezes the tutorial-facing API profile, and proves every chapter from exact installed packages on supported hosted platforms. Generated geometry and a procedural texture are the required path; Suzanne and committed binary tutorial assets are optional polish, not blockers.

RC4 also owns the official conda Qt/PyQt provider: use the published Vulkan-enabled Qt/PyQt runtime, build the exact split `libdatoviz`, `datoviz`, and `datoviz-qtbridge` artifacts against the managed runtime, and complete clean-prefix hosted provider validation. Upstream publication is complete. Exact split-provider package acceptance remains open. RC3 source-hosting and base-wheel success do not establish this package proof.

RC4 owns [composed GPU paint picking and WebGPU device ownership/loss replacement](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md). Reuse existing query composition and shared rendered coverage/order; keep optional bars/bands migration separate. These capabilities were outside the published RC3 scope. Local Linux implementations of both now exist; see [their status](../../spec/scene/slices/RC4_PAINT_QUERY_DEVICE_LIFECYCLE.md#implementation-status). Admitted image paint, other platforms and the exact candidate remain open.

RC4 also delivers non-volume scientific 3D composition and integration acceptance required by the [scientific 3D profile](../../spec/scene/slices/V04_SCIENTIFIC_3D_PROFILE.md), alongside its existing course and provider gates. Preserve the existing bounded volume behavior; advanced volume work remains deferrable. Broader OIT, full native/WebGPU parity, image-based lighting and PBR expansion remain later work. The scoped WebGPU GTAO semantic-parity requirement remains an RC4 gate under the [candidate policy](../../spec/release/RC_PROCESS.md).

RC5 is a contingency only if substantial scientific-profile gaps or RC4 feedback require another implementation cycle; it is not an automatic milestone. Final v0.4.0 accepts the profile from documented capability and validation evidence without rushing major new features into the release.

The RC4 scientific lane also implements bounded indexed mesh item-state banks for sparse GPU hover/selection decoration, with native and live WebGPU proof and real atlas consumer evidence; see [the follow-up](SCIENTIFIC_3D_PROFILE_HANDOFF.md#indexed-item-state-rc4-follow-up-2026-10-14). Full mesh parts and asynchronous picking remain post-v0.4. This source delivery does not freeze a release candidate or close physical-platform, installed-package or canonical-media gates.

The same lane adds generic copied fragment coverage shared by supported mesh rendering and queries, with exact zero inclusion, native/WebGPU proof and original-space atlas boundary integration; see [the coverage record](SCIENTIFIC_3D_PROFILE_HANDOFF.md#original-space-fragment-coverage-follow-up-2026-10-15). The scene suite passes 793/793 and the consumer suite passes 590/590 without skips. These local source results preserve the release, platform and artifact gates above.

The Windows/NVIDIA CUDA/Vulkan external-memory port is a planned non-blocking RC4 engineering lane with a durable task record in [../../docs/tasks/2026-08-02-windows-cuda-vulkan-interop/STATUS.md](../../docs/tasks/2026-08-02-windows-cuda-vulkan-interop/STATUS.md). It does not become an RC4 release gate unless the maintainer explicitly promotes it.

### RC4 CI Performance Follow-up, 2026-12-05

At the start of RC4, the release-tooling lane owns a bounded CI performance pass, starting with Windows and then measuring Linux and macOS. This is a follow-up task, not an additional release gate. Preserve the published RC3 evidence.

Two successful clean Windows vcpkg runs took [14.8 minutes](https://github.com/datoviz/datoviz/actions/runs/47502866887) and [20.3 minutes](https://github.com/datoviz/datoviz/actions/runs/47513585994). In the latter, SPIRV-Tools took about 11 minutes, Datoviz 2.5 minutes, glslang 1.3 minutes and shaderc 35 seconds. The workflow explicitly disables binary caching. Recent Windows conda jobs took 6.7–9.2 minutes. In [Wheels run 47528046124](https://github.com/datoviz/datoviz/actions/runs/47528046124), Windows ARM64 Python smoke jobs spent roughly three minutes installing dependencies and 30 seconds checking the installed wheel.

- Record phase timings, queue time, critical-path duration, runner minutes and cache hits. Separate vcpkg checkout/bootstrap, dependency compilation, Datoviz compilation and consumer checks.
- Evaluate cached third-party dependencies for routine validation, keyed by registry baseline, compiler, triplet and features. Always build Datoviz from the exact selected source; retain cold dependency builds for release candidates and dependency/recipe changes.
- Reduce repeated Windows ARM64 setup while preserving every supported Python-version installation and consumer check. Benchmark build concurrency against the runner's actual CPU and memory.
- Measure Linux and macOS before choosing optimizations; investigate repeated environment setup, dependency downloads/builds and duplicated work where timings justify it.

Complete the pass with before/after timings and unchanged supported-platform coverage, artifact identities, dependency audits, loader/validation controls and evidence integrity. Cache inputs or dependencies; do not transfer passing evidence across changed artifacts. Humanizer review covers this subsection only.

## RC4 Release Editorial Follow-up, 2026-12-06

The release-tooling lane has implemented the three-part editorial approval view locally in `tools/release_automation.py` (`cf6c8046c`): repository changelog disposition/diff, user-facing changes since the previous RC, and exact GitHub release metadata, body and assets. Its tests pass with a fake `gh`. The RC3 local review is complete; using the gate on the real RC4 candidate remains open. Preserve the maintainer's RC3 decision to leave `CHANGELOG.md` unchanged. The local design and patch are under `build/rc3-preparation/2026-12-05-8508abfe4-validation/rc4-editorial-process/`.

## Final Gate

Final v0.4.0 accepts the required scientific 3D profile based on documented capability and validation evidence, resolves or records RC4 feedback, regenerates final media, passes reproducible artifact and documentation gates, records physical-validation proof or exceptions, completes Zenodo/citation metadata, submits or defers JOSS, publishes the release, and resets the active queue. Do not rush major new features into final; if substantial profile gaps or RC4 feedback require another implementation cycle, use an RC5 contingency before final acceptance.

## Optional Candidates

- Official default-on ImPlot/cimplot integration and the declarative docking refactor are deferred intact until after RC3 under [GUI_IMPLOT_DOCKING_HANDOFF.md](GUI_IMPLOT_DOCKING_HANDOFF.md). The experimental example remains default-off and no partial dependency, context, raw surface, or docking implementation enters the RC3 candidate.
- GSP Texture2D mesh integration, point-light evaluation, and the full multi-light Klein-bottle slice remain optional. The required narrower scene-owned ambient/directional lighting foundation is complete.
- A public hosted documentation-preview workflow, wind globe, prompt widget, Pyodide playground, hero composition, and broad visual polish must not delay required release gates. The existing private managed WIP documentation is already available.

## Validation Defaults

Documentation-only work requires `git diff --check`, relevant documentation/status checks, and inspection of `git status --short`. Runtime work normally requires the focused loop followed by `just build`, relevant tests, and `just spec-check`, with Vulkan, GLFW, offscreen, or browser smoke where ownership or presentation changes require it.
