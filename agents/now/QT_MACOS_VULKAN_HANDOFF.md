# Qt/PyQt macOS Vulkan Handoff

Current allocation, 2026-12-06: RC3 is published. Source-hosted captures pass on Linux, macOS and Windows; official split conda provider-package acceptance remains RC4 work. Upstream Vulkan-enabled Qt/PyQt are published. The dated RC3 promotion proposals and machine-unavailability statements below are historical; they do not block the published release. Complete the [provider matrix](DISTRIBUTION_RELEASE_CHECKLIST.md#rc4-qt-provider-matrix) against exact packages before official provider publication.

Historical checkpoint, 2026-10-10: Linux and native macOS Apple Silicon split-package proof against the published runtime passed. RC3 promotion was under evaluation; native Windows provider runtime proof was blocked by host application control. These package results retain their recorded identities.

This handoff records the verified local Qt, PyQt, and Datoviz provider artifacts; the published feedstock pull requests; the expected dependency-order CI failures; and the remaining maintainer and exact-artifact sequence. Upstream feedstock work remains in sibling repositories, not the Datoviz source tree.

## Previous Release Allocation

Deliver a conda-first `datoviz-qtbridge` provider for RC4 without adding Qt or PyQt to the base Datoviz wheel contract. The provider requires published Vulkan-enabled Qt packages, compatible published PyQt bindings, split Datoviz packages built against that managed runtime, and exact-artifact hosted validation. RC3 retains the source-build bridge with experimental provider wording and does not wait for upstream PyQt publication.

## Repository Rules

Read [../../AGENTS.md](../../AGENTS.md), [START.md](START.md), [STATUS.md](STATUS.md), and [RELEASE.md](RELEASE.md) before acting. Keep all upstream clones and build products outside tracked Datoviz paths, preferably as sibling directories. Do not stage or commit the Datoviz `data` submodule or generated/runtime binaries. Do not push, open a pull request, comment, rerun external CI, or otherwise publish without the maintainer's explicit approval of the exact final content and action.

## Published Runtime Intake, 2026-10-10

[PyQt PR #186](https://github.com/conda-forge/pyqt-feedstock/pull/186) merged on 2026-10-09 at `87ee8c9b67c91e859a7e4b7572bbe5a25f78a031`. PyQt6 6.11.0 build 5 is published on the conda-forge main label for Linux x86-64 and ARM64, macOS x86-64 and ARM64, and Windows x86-64, covering Python 3.11-3.14. Pinned Python 3.11/Qt 6.11.1 build-2/PyQt build-5 dependency solves pass for all five platforms; macOS solves assume macOS 14 and are not runtime proof.

Current Datoviz `main` at `ab8a8fb4a9c2b1396598a4f7b84653f77321ce9c` builds all three split conda outputs and passes their package tests against the published runtime on Linux x86-64. These local Release packages retain `0.4.0rc2` metadata; they are neither published RC2 artifacts nor frozen RC3 artifacts. Binding freshness, policy, facade, and ABI checks pass.

Fresh installed-prefix checks pass: base-only offscreen rendering without Qt, PyQt, or the bridge; packaged bridge ABI 1 and Qt 6.11.1; 347 hosted frames with point-size changes and resize under Xvfb/Mesa llvmpipe; matching adopted Vulkan instance identity; exactly one prefix-owned Vulkan loader; confirmed loaded Vulkan validation layer with no validation messages; and the explicit missing-provider diagnostic. Local package checksums, environment identities, probe scripts, and logs are recorded in `/tmp/datoviz-pyqt-rc3-check/`.

Native macOS arm64 validation on macOS 26.5.1/Apple M1 Pro also passes all three package tests and fresh-prefix base rendering without Qt. The source is the same `main` head plus a portable `<cstdlib>`/`std::qsort` fix in `src/gui/gui_data_widgets.cpp`, discovered by the conda Clang build; the source bundle SHA512 is `8b7a80a14ae67816bb8113de8dc5ac3bcb479ce2c7db329530fe084391c17b84f2e3c3a770520cba12efb98517e0031ac27ac0685e4206df384b4e217ae62a99`. The Cocoa-hosted provider renders 28 frames with point-size changes and resize, creates a non-null native surface, adopts the same Vulkan instance, and loads exactly one conda-owned Vulkan loader plus conda MoltenVK and the validation layer. Missing-provider diagnostics pass. No Vulkan validation errors appear; MoltenVK emits its known primitive-restart capability warning. Hosted teardown reports 26 MB still allocated in MoltenVK; leak behavior and subjective interaction acceptance were not evaluated. Intel macOS and minimum-macOS runtime remain untested. The local build and all three focused GUI data tests pass for the portability fix. Package identities, checksums, and detailed Mac evidence are copied into `/tmp/datoviz-pyqt-rc3-check/macos/`; access details remain outside tracked files.

Windows 11 x64/MSVC 19.44 compiled and packaged all three split outputs after adding the Windows `pthreads-win32` host/runtime dependency and a CMake fallback for its headers/import library. The source bundle SHA512 is `f977b83e449363962409939dd0123df11d9b42a53186faac5eb8bc6050cd683fed059c8480da3a6f30d1c2c7ef9d5cc0751a339d56e197afe3f769218ea4c5c5`. The `libdatoviz` file-layout package tests pass, but the Python package fails to import `datoviz.raw`: Windows application control rejects conda's `glfw3.dll` with `WinError 4551`, confirmed by Code Integrity events 3033/3077. The Python output is retained as a failed package; bridge package tests and fresh-prefix rendering remain unrun. No AMD/NVIDIA provider result is claimed.

The Windows packager used conda-build's built-in Python scanner after application control rejected the optional ripgrep helper; micromamba also stopped starting. No security policy was changed, and the prepared one-shot desktop task was not registered or started. Local build and focused thread tests pass for the dependency/build changes. Package checksums, the rejected GLFW dependency identity, and detailed evidence are in `/tmp/datoviz-pyqt-rc3-check/windows/`; private access details remain outside tracked files.

Read-only Windows investigation confirms Smart App Control is enabled (`VerifiedAndReputablePolicyState=1`). Its enforced `VerifiedAndReputableDesktop` policy ID matches the GLFW rejection events. The rejected GLFW DLL is unsigned, has no `Zone.Identifier` stream, and matches the package-cache DLL byte identity (SHA256 `b4bbb43017e9277224e17fc4c99a64d69835a936c6245a4ffd00525439c8e73b`). This is a dependency trust restriction, not evidence of a Qt or Datoviz rendering failure. [Microsoft's Smart App Control FAQ](https://support.microsoft.com/en-us/windows/security/threat-malware-protection/smart-app-control-frequently-asked-questions) documents no per-app exception and recommends a valid publisher signature; current Windows updates allow re-enabling the control without a clean installation, subject to device availability. Native proof requires a trusted dependency distribution or an explicitly approved host security decision; ordinary CI success does not remove this host-specific blocker.

The maintainer requested evaluation for RC3 now that upstream publication is complete. As of 2026-10-10, the physical macOS and Windows validation machines are unavailable; do not attempt further runs on them or report their pending runtime checks as passes. Continue independent Linux development-package checks; candidate freeze waits for maintainer course proofreading. When a suitable Windows host becomes available, resolve the Windows dependency trust/signing requirement or use another suitable Windows validation host, then repeat package tests and native provider rendering. Finalize RC3 allocation and installation guidance after this provider proof; repeat the affected checks against the frozen RC3 candidate. The RC4 allocation below records the earlier plan and must not be read as a continuing upstream-publication blocker.

## Proposed RC3 Provider Scope, 2026-10-11

Draft recommendation: provisionally include the optional managed conda provider in RC3 after platform proof and scope review, then require exact frozen-artifact acceptance before publication. Keep Qt out of the base wheel and base conda outputs; retain the source bridge and explicit missing-provider diagnostics regardless of promotion. No PyPI bridge wheel or new runtime architecture is proposed. RC4 remains the approved fallback; this draft does not alter the durable release criteria or authorize publication.

| Gate | Required result before promotion |
| --- | --- |
| Windows dependency trust and runtime | A suitable host loads the exact solved GLFW dependency and all split outputs; Python/bridge package tests and clean-prefix base/hosted rendering pass. Record actual AMD/NVIDIA rendering, resize, interaction, close, and reopen. |
| Claimed platform coverage | Exact source/package identities and clean installed-provider proof cover the claimed Linux, macOS, and Windows platforms. Apple Silicon proof must not imply Intel or minimum-macOS proof. Record unsupported or unavailable architectures explicitly and obtain approval for any narrower scope. |
| Runtime ownership and teardown | Matching Qt/PyQt and bridge ABI, one managed Vulkan loader, adopted instance identity, native surface, loaded validation layer, and missing-provider diagnostics are verified. Review the macOS teardown allocation report before accepting it as a known limitation. |
| Frozen candidate and release decision | Finish maintainer course proofreading, select the RC3 candidate, rebuild all promoted split outputs from that identity, and repeat affected installed-provider checks. Approve final platform wording, package channel/version, notes, and publication actions separately. |

[Public installation guidance](../../docs/how-to/embed-in-qt.md#development-conda-provider) now documents an indexed local-channel development install with Python 3.11, Qt 6.11.1 build 2, and PyQt6 6.11.0 build 5. It distinguishes unpublished Datoviz provider packages from published upstream dependencies and retains development `0.4.0rc2` metadata. Replace the local channel and development version with the approved release channel and exact version only after publication readiness is established. The local RC3 notes draft at `build/release/0.4.0rc3/release-notes.md` carries this conditional scope; it is not a published release record.

## Linux HEAD Development Retest, 2026-10-10

The Linux split outputs rebuilt from the source snapshot identified in [the distribution record](C_DISTRIBUTION.md#linux-development-package-validation-2026-10-10), with runtime head `62101912dfde633b4510dfbdbccf7d4a7f0b8ba2` and unchanged development `0.4.0rc2` metadata. All three package tests pass. Separate fresh base/provider environments were solved from the indexed local channel and conda-forge, preserving package runtime constraints; direct local-file installation without dependency resolution is not sufficient validation. The base environment has no Qt, PyQt, or bridge and passes installed-library identity, offscreen rendering, and runtime shaderc GLSL compilation (1,260 bytes of valid SPIR-V).

The provider resolves Qt 6.11.1 build 2 and PyQt6 6.11.0 build 5. Under Xvfb/Mesa llvmpipe, the installed hosted smoke renders 337 frames with point-size changes and resize, adopts the same non-null Vulkan instance, loads exactly one prefix-owned Vulkan loader, and confirms the Khronos validation layer is loaded without validation messages. Bridge ABI 1, Qt version matching, normal close, and missing-provider diagnostics pass. This is unattended Linux source-package proof, not physical interaction acceptance, NVIDIA proof, or frozen RC3 evidence. Logs, probe scripts, packages, and clean prefixes are retained under `/tmp/datoviz-development-conda-20261010*`.

| Package | SHA256 |
| --- | --- |
| `libdatoviz-0.4.0rc2-hec23631_0.conda` | `2a49b2e2b65586394aada9a95be72b9e08b929f77ab83fd5ca3ffb6077fbf097` |
| `datoviz-0.4.0rc2-py311_0.conda` | `e5d5e10536b168b783d3d4e0c37be29e2355581ebeb53c33c7870ec23681c1e4` |
| `datoviz-qtbridge-0.4.0rc2-py311hec23631_0.conda` | `6e49eea180efb94a01ebad8eac350a3649895af49f2aaebbde4a3fbb29021050` |

## Next Available Platform Checks

The [development follow-up queue](STATUS.md#next-development-checks) is authoritative for the next provider candidate. On macOS availability, rebuild the current development packages against published Qt/PyQt and repeat all package tests, clean base rendering without Qt, bridge/version/instance identity, Cocoa surface creation, managed loader/MoltenVK identity, rendering and resize, missing-provider diagnostics, teardown, and human interaction acceptance. Record architecture and OS floor; do not extend Apple Silicon results to Intel or minimum-macOS runtime without running them.

On Windows availability, resolve the recorded GLFW trust restriction through a trusted distribution or suitable host before repeating Python and bridge package tests. Then run clean-prefix base and PyQt rendering, verify loader/instance identity and validation output, and confirm visible rendering, resize, interaction, normal close, and reopen on the intended GPUs. Compilation and dependency solves remain insufficient runtime proof. Keep the unresolved AMD/NVIDIA visible-canvas check in [the Windows handoff](HANDOFF_WINDOWS_VALIDATION.md). Repeat these affected checks against exact candidate packages only after the maintainer finishes proofreading and chooses a freeze.

## Historical Upstream State, 2026-08-30

- [qt-main-feedstock PR #406](https://github.com/conda-forge/qt-main-feedstock/pull/406), head `36d761a20ad74615a5189bc69510be92ec4dc5d8`, was merged on 2026-08-17 at merge commit `671db17c3e462e01980e11b7ffd5efceb0b0e366`. It enables Qt Vulkan on macOS with `libvulkan-headers`, `libvulkan-loader`, and `moltenvk`; bumps Qt 6.11.1 from build 1 to build 2; and adds compile and package guards. All five post-merge platform builds passed, and build 2 is published on the conda-forge `main` label, including `qt6-main-6.11.1-pl5321h64d128d_2.conda` for `osx-64` and `qt6-main-6.11.1-pl5321h7775a44_2.conda` for `osx-arm64`.
- [pyqt-feedstock PR #186](https://github.com/conda-forge/pyqt-feedstock/pull/186), head `7d3e950926e52653ccc4320e137fe7a0355f663c`, builds PyQt6 6.11.0 against Qt 6.11.1, makes `libvulkan-headers` available to native and cross builds, exports the header path for SIP feature probes, removes the cross-build `PyQt_Vulkan` disable, adds a `QVulkanInstance` regression test, and bumps build 2 to build 3. It also resolves the GCC 14.4 activation change from absolute compiler paths to command names by resolving the compiler shims through `command -v` in all four affected build scripts. The PR is ready for review, cleanly mergeable, and awaiting maintainer review.
- The superseded PyQt CI run passed all five Windows jobs. Its five native macOS x86-64 jobs used non-Vulkan Qt build 1 and failed because `QVulkanInstance` was absent; its five cross-built macOS ARM64 jobs generated the Vulkan binding surface but could not find `<qvulkaninstance.h>` in the then-published target package. Those failures established the Qt publication dependency and do not justify weakening the regression test.
- Final PyQt GitHub Actions run [`32184052560`](https://github.com/conda-forge/pyqt-feedstock/actions/runs/32184052560) passed all ten Linux jobs across `linux-64`, `linux-aarch64`, and Python 3.10-3.14. This validates the compiler-shim correction and preserves the Vulkan-enabled recipe on both Linux architectures.
- Final PyQt Azure build [`1569935`](https://dev.azure.com/conda-forge/84710dde-1620-425b-80d0-4cf5baca359d/_build/results?buildId=1569935) passed all fifteen jobs across native macOS x86-64, cross-built macOS ARM64, Windows x86-64, and Python 3.10-3.14. Together with the successful linter, the complete final matrix is green against the published Qt build-2 artifacts.
- Marking the PR ready for review started duplicate Azure build [`1570229`](https://dev.azure.com/conda-forge/84710dde-1620-425b-80d0-4cf5baca359d/_build/results?buildId=1570229) across the same fifteen macOS and Windows jobs. All fifteen passed, restoring a clean live PR merge state and independently confirming the earlier Azure result.
- The historical [qt-main-feedstock PR #170](https://github.com/conda-forge/qt-main-feedstock/pull/170) and [vulkan-headers-feedstock issue #7](https://github.com/conda-forge/vulkan-headers-feedstock/issues/7) explain why macOS Vulkan was previously disabled and why the now-available MoltenVK package removes that packaging limitation.

## Completed Local Proof

- The native Apple M1 Pro Qt build produced `qt6-main-6.11.1-pl5321hd92956d_2.conda`. Qt reports `QT_FEATURE_vulkan 1`; the package contains the public `QVulkan*` headers and Cocoa plugin; the compile/link package test passes; MoltenVK loads through the packaged Vulkan loader; `QVulkanInstance::create()` succeeds; and a Cocoa Vulkan window produces a non-null surface.
- The native PyQt build produced `pyqt6-6.11.0-py310h8bf5152_3.conda`, SHA-256 `932166fcb6bd54a4d4beec9226bd452dc98729cabcdbd2709710dc9377410f0c`. All three PyQt outputs build, the Vulkan import/API assertion passes, and the isolated MoltenVK instance and Cocoa surface probes succeed.
- The Datoviz split recipe builds `libdatoviz`, `datoviz`, and `datoviz-qtbridge`. The packaged bridge loads as `libdatoviz_qtbridge.dylib`, reports ABI 1 and Qt 6.11.1, reads back the adopted Vulkan instance, and completes the hosted PyQt rendering smoke from a fresh prefix.
- Local native proof does not substitute for conda-forge publication, the feedstock cross-build matrix, or supported hosted-platform exact-artifact validation.

## Conda Vulkan Runtime Ownership

Conda environments must use the conda-managed Vulkan loader and MoltenVK installation rather than copying the standalone wheel payload into the split packages. `libdatoviz` dynamically loads `libvulkan-loader`, Qt uses the same environment-owned loader, and Qt adopts the Datoviz-created Vulkan instance through the bridge. A normal solved environment must therefore contain one loader and one MoltenVK implementation.

The base `libdatoviz` output must depend on `moltenvk` on macOS independently of the optional Qt provider. Depending only on `libvulkan-loader` supplies entry points but not a Vulkan driver, while relying on `qt6-main` to bring MoltenVK would make base Datoviz rendering accidentally depend on installing the optional bridge. The current conda-forge MoltenVK package installs its relocatable ICD manifest under `$PREFIX/share/vulkan/icd.d/` and declares a macOS 14 minimum; exact package validation must record that provider floor.

Do not claim support for mixing the standalone macOS Datoviz wheel, which carries a private loader, MoltenVK library, and ICD manifest, with conda-managed Qt/PyQt. The supported provider path uses the mutually pinned conda outputs and verifies the resolved loader and driver from a clean prefix.

## Historical RC4 Sequence

1. Wait for maintainer review, merge, and publication of PyQt PR #186 without weakening the Vulkan regression test or the cross-build contract.
2. Build the Datoviz split packages against the published Qt/PyQt runtime, run a clean-prefix base macOS Vulkan render without Qt, then run exact-artifact bridge, import, loader/driver identity, Vulkan instance, Cocoa surface, hosted rendering, and missing-provider diagnostics.
3. Add Linux, macOS, and Windows hosted proof for the claimed provider platforms.
4. Keep this provider lane separate from the base RC3 artifact campaign; upstream latency must not delay RC3.

## Publication Guardrail

Read-only monitoring is allowed. Do not edit either pull request, post a comment, request or rerun CI, push another commit, mark PyQt ready, or perform any other public action without explicit approval of the exact content and action. Use the authenticated `gh` CLI for approved mutations so they appear under the maintainer's identity.
