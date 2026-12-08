# Distribution Release Checklist

Status: required checklist for every release candidate and final release. RC3 publication and exact installed-platform acceptance are complete; see [STATUS.md](STATUS.md). Apply the tables below to the next selected artifacts and claimed platforms. Official Qt provider-package acceptance remains RC4 work.

Use this checklist against the exact candidate commit before live workflows or publication. Current blocker state belongs in [STATUS.md](STATUS.md); distribution decisions belong in [C_DISTRIBUTION.md](C_DISTRIBUTION.md).

## Required Candidate Checks

Run these checks for each candidate, subject only to the evidence-reuse rule below. The release owner records the command, source commit, environment, artifact hashes, result and log location for each row. A successful command with zero selected tests, an unexpected skip or a different installed package is not a pass.

| Check | Existing entry point | Acceptance |
| --- | --- | --- |
| Source and artifact identity | `just release-source-bundle <version>`; `just release-gates <version> --strict-matrix` | All builders consume the same explicit archive with verified SHA512; record source commit and generated-binding identity. Published artifacts must match the validated bytes. Missing platform evidence keeps the gate open. |
| Native, API and semantics | `just build`; `just test`; `just ctypes`; `just ctypes-check`; `just spec-check` | Expected tests and ABI checks pass; classify every skip. Regenerate bindings before Python-facing checks after API changes. |
| Installed consumers and portability | `just c-integration-smoke`; `just distribution-validate-local all`; `just distribution-validate-local audit`; `just wheel-ci-local <host-platform-tag>` | Clean source/package installs, CMake/pkg-config consumers, runtime shaderc and supported Python/platform matrices pass. Test Linux wheels near their declared manylinux baseline without a development SDK or source-tree import. Audit skipped default prefixes do not validate conda or vcpkg. |
| Final wheel binaries | `just wheel-audit --wheel-dir <final-wheels> --output-dir <audit-report> --require-matrix`; installed checks with `--runtime-audit --render --validation-layer-audit` | All six final repaired wheels match the audit report hashes and current policy. Every native binary has the expected architecture, an explained purpose, and resolved bundled or permitted system dependencies. Reject Debug CRTs, known Debug DLLs, absolute build search paths, missing lazy-loaded providers and invalid deployment targets. Microsoft CRT files must match their original toolchain SHA256 receipts after repair; reject missing, duplicate, unreceipted or modified copies. Physical runtime controls prove Release validation defaults off, rendering without layers and an explicit validation positive control. Record Python-owned VCRuntime paths and hashes before wheel import; only unchanged files from the Python installation root or its DLLs directory may satisfy those runtime names. Run Windows validation controls without elevation, since Vulkan ignores user layer paths in elevated processes. |
| Attended installed wheels | `just release-interactive prepare`; `start`, `collect` and `record` per configured computer | The Linux coordinator prepares exact-wheel batches for physical Linux, Mac and Windows, collects execution logs and stores owner feedback. Passing offscreen checks or closed windows never supplies human acceptance. All eight manual scenarios need actual observations or explicitly accepted exclusions before conformance aggregation. |
| Focused memory safety | `just atest <filter>` with ASan/UBSan and leak detection; select allocation, buffer growth, readback and ownership cases from `build/testing/dvztest --list` | Selected cases run and pass without sanitizer findings. Record compiler, sanitizer options, Vulkan provider and any existing suppressions. Use a software Vulkan provider when needed to distinguish driver findings; retain unresolved hardware findings separately. |
| Lifecycle and resize | `build/testing/dvztest --case-list <regular-file> --repeat 25 --json <report>` | At least 100 successful case executions covering offscreen and window destruction/recreation, offscreen resize and window resize. Inspect reported case identities and totals. No unexpected skip, hang, crash or Vulkan validation error. |
| Sustained rendering | `build/testing/dvz_live_canvas --backend offscreen --draw scene-drp2 --frames 120000 --duration 60 --benchmark` | Complete at least 600 consecutive frames and 30 seconds at fixed workload with Vulkan validation enabled; increase the frame limit on faster hosts. Offscreen rendering is uncapped despite the `--fps` option. Sample process RSS after warmup; investigate continuing growth or a rise above 32 MiB between early and late steady-state windows. This threshold triggers diagnosis, not automatic leak acceptance below it. Record actual completed frames, duration and memory measurements. |
| Documentation and examples | `just check-example-manifests`; `just docs-build-check`; `just docs-status-check`; release documentation validation | Current documentation, snippets and required examples pass. Repeat affected captures/browser routes when rendering, shaders, media or browser code changes. Preserve accepted media and prose reviews unless affected. |
| Notices and release materials | `python3 tools/check_third_party_notices.py`; final wheel audit; `just release-gates <version> --write-artifacts --strict-matrix` | Every bundled native component and the static shader compiler has intact authority texts from `licenses/RUNTIME_LICENSES.json`. Record the release owner's distribution-term and source-availability review, including Graphite2 and the Microsoft runtime. Prepare the matching Graphite2 source packet with `python3 tools/release_wheels/prepare_graphite_source.py --output-dir <source-packet>`; verify the provider source identity and both Linux library build IDs against the selected wheels. Retain the source RPM, patches, build recipe, source-access instructions and packet digest with the release materials. Review archive contents, checksums and signing disposition. Release notes describe tested behavior and unresolved limitations. |

Use regular case-list files retained with the evidence; process-isolated children must be able to reopen the same list. Keep automated window tests separate from human checks of visible rendering and interaction. Missing hardware is pending evidence until the maintainer accepts a specific exclusion.

## Change-Triggered Checks

| Trigger | Required additional coverage |
| --- | --- |
| Video is included in the release | Test each claimed encoder/capture route with explicit backend selection, including CPU readback and NVENC where available. Probe codec, dimensions and frame count, and decode the entire output with `ffmpeg -v error -i <file> -f null -`. Include supported dimensions that require encoder padding. Automatic fallback is tested only when claimed; its RC4 redesign is not an RC3 prerequisite. |
| Allocation, ownership, synchronization or frame-lifecycle changes | Expand sanitizers and Vulkan validation to affected success/failure paths and repeated teardown. Add a focused regression for a confirmed defect. |
| Performance-sensitive changes or a major release | Compare fixed-workload timings with a recorded baseline and hardware identity; investigate regressions. Use longer stress runs when churn, memory or pacing changes warrant them. |
| Packaging, toolchain or dependency changes | Rebuild affected artifacts and repeat baseline/dependency inspection and clean installed consumers. Never carry old artifact hashes forward after a rebuild. |
| Resource embedding or conda runtime activation changes | Run `tools/tests/test_embed_resources.py` and `tools/tests/test_conda_macos_runtime.py`. Verify unchanged generated resource bytes, Windows builds with long prefixes, explicit driver overrides and nested activation/deactivation. Confirm the selected loader and driver from installed packages. |

Broader fuzzing, prolonged stress campaigns and architecture changes require separate scope. A release validation failure warrants diagnosis and a contained correction; it does not authorize an open-ended hardening campaign.

## Evidence Reuse And Stopping Point

Successive RCs may reuse unaffected checks only through a recorded contract identifying both source commits, the exact intervening diff, relevant generated-input hashes, unchanged environment/toolchain identity and why the check cannot observe the changed inputs. Rerun affected checks after every correction. A final version or packaging change affects artifact identity even when native rendering code is unchanged.

After freeze, verify the exact artifacts selected for publication. Earlier development-source results alone do not satisfy installed-artifact or platform acceptance. Record each result as pass, fail, pending/unavailable or not applicable, with a reason; the maintainer must explicitly accept required exclusions. Stop when required checks pass or have an approved disposition and the exact publication materials are ready for review. Freeze, workflow execution and publication retain their separate approval boundaries.

## Artifact Policy

- Use one explicit release source bundle for wheels, conda, and vcpkg; never use GitHub auto-generated archives.
- Include generated ctypes, required external submodules, nested submodules, and required font assets.
- Keep Qt/PyQt outside base wheels. The optional conda provider must use one compatible managed Qt runtime.
- Do not commit generated packages, wheels, source bundles, runtime libraries, or unapproved `data` state.

## Local Source Preflight

```sh
just build
just ctypes
just ctypes-check
just c-integration-smoke
just distribution-validate-local all
just distribution-validate-local audit
just release-source-bundle <version>
```

Record the source bundle filename and SHA512. Confirm installed headers, Datoviz libraries, runtime paths, pkg-config metadata, CMake package metadata, and small CMake/pkg-config consumers.

## Wheel Matrix

Run local CI parity on an available host:

```sh
just wheel-ci-local <host-platform-tag>
```

The exact candidate campaign must prove:

1. Linux `x86_64` and `aarch64` wheels build, repair, inspect, and install.
2. macOS 15 `x86_64` and `arm64` wheels build, repair, inspect, and install without dishonest lower deployment tags.
3. Windows AMD64 and ARM64 wheels build, inspect, and install with `datoviz.dll`, `datoviz.lib`, CMake metadata, and required runtime DLLs.
4. Python 3.10-3.14 clean-install smokes pass on supported hosted platforms. The native Windows ARM64 setup-python manifest currently supplies 3.11-3.14, while 3.10 remains AMD64-only; keep the ARM64 matrix explicit and do not claim a native 3.10 smoke until the provider publishes it.
5. Runtime shaderc compilation and the installed CMake consumer pass from each eligible artifact.
6. The rewritten Vulkan course passes against the exact package version newer than RC2.
7. Native dependency inspection shows no missing or unintended libraries.

## Base conda matrix

The exact RC3 candidate must prove:

1. The base `libdatoviz` and `datoviz` outputs use correct dependency names, install paths, run exports, and Windows DLL layout.
2. Headless base-package tests import `datoviz` and `datoviz.raw` and create/destroy a raw scene without a Vulkan device.
3. A clean macOS base-package prefix without Qt or a system Vulkan SDK resolves the conda-managed loader and MoltenVK ICD, creates a Vulkan instance, and completes an offscreen render.
4. Supported hosted base-package tests are green before publication. Official `datoviz-qtbridge` artifacts belong to RC4 and require the exact provider proof below.

## RC4 Qt provider matrix

Compatible Vulkan-enabled Qt/PyQt are published upstream. Official provider-package acceptance belongs to RC4; source-hosting results and RC3 base-wheel acceptance are separate evidence. The exact provider artifacts must prove:

1. Published Qt exposes the Vulkan-enabled QtGui surface on every claimed target and published PyQt exposes `QVulkanInstance` against that same Qt ABI/runtime.
2. The macOS Qt-provider prefix resolves one conda-managed Vulkan loader and MoltenVK implementation rather than a standalone-wheel runtime payload.
3. The bridge imports, diagnoses a missing provider cleanly, creates a Vulkan instance and host surface where supported, and completes hosted rendering from exact packages.
4. Supported hosted Linux, macOS, and Windows provider tests are green before publication.

## vcpkg Matrix

1. Replace the placeholder source SHA512 only after the exact source asset exists.
2. Validate the overlay on Windows with a clean vcpkg installation and supported triplet.
3. Build and run a consumer using the installed package target and runtime DLL layout.
4. Submit an official registry change only after overlay and hosted proof are clean and exact publication is approved.

## Release Quality And Evidence

Before accepting artifacts:

1. Run relevant unit, integration, rendering, Vulkan-validation, documentation, gallery, example, sanitizer where practical, and long-loop gates.
2. Record exact commit, toolchain, platform, architecture, GPU/driver where relevant, commands, test totals, skips, checksums, and artifact identities.
3. Treat unavailable physical hardware as an exclusion, never a pass.
4. Verify licenses, third-party notices, bundled provider licenses, and checksum/signing policy.
5. Run `git diff --check`, inspect `git status --short`, and inspect `git diff --cached --stat` before any commit or publication action.

## Interactive Pass From The Linux Coordinator

Every release candidate needs an attended pass on the required physical Linux, Mac and Windows computers. The Linux coordinator owns the sessions, collects operator logs over SSH and stores the maintainer’s feedback. Laptop operators launch demos and retain execution receipts; they do not approve the candidate. Keep SSH targets, interpreter paths and machine-specific configuration in the ignored `build/release/operators.local.json` file or another private location.

Complete automated physical conformance first. Select each computer’s exact wheel, passing physical evidence directory and the shared source manifest. The interactive preparer verifies the source archive, matches the wheel against that physical report, creates a fresh virtual environment and stages demo scripts from the matching source archive. Datoviz bindings, native libraries and resources come from the installed wheel. It verifies those installed bytes before each scene and removes development loader overrides.

Configure one fresh operator directory per computer and release, plus a central output directory. Run these commands from the repository root on the coordinator:

```sh
just release-interactive prepare
just release-interactive status
```

Preparation installs the wheels and runs bounded offscreen preflights. It opens no interactive windows and records no human approval. On Windows it installs an owned, manual-only task with an interactive user token and limited privileges. The desktop user must be logged in and the screen unlocked when starting the attended batch. Preparation fails rather than overwriting an existing operator directory or task.

For separate AMD/NVIDIA coverage on Windows, prepare one operator directory, evidence copy and feedback file per adapter. Add `gpu_selection` to each private machine entry with `icd_manifest`, `icd_sha256`, `vendor_id`, `device_id` and the exact Vulkan `name`. IDs are JSON integers; the checksum is lowercase SHA256 of the installed driver manifest. The runner checks that manifest, passes its native Windows path to the loader and queries the app's own Vulkan instance before opening a view. Exactly one physical device must be visible and its name and hardware IDs must match. Every successful scene retains the observed adapter and driver metadata; feedback is bound to the same selection. A default-adapter pass without these receipts does not establish coverage for both GPUs.

GPU-pinned preparation defers the offscreen preflight to the limited desktop task because elevated SSH and desktop sessions can enumerate drivers differently. After preparation, run `just release-interactive start --machine ADAPTER_LABEL --preflight`, wait for completion and collect its receipts. Confirm every selected scene completed on the expected GPU before starting the attended batch without `--preflight`. Use the same wheel for both adapters, preserve the original default-adapter evidence and keep driver paths in private configuration. The preflight supplies no human approval.

The local configuration has this structure; replace the placeholder paths and remote target with the selected release inputs. Configure all three platform entries with their selected wheel and physical evidence; the example shows Linux and Mac. Use `platform: "macos"` or `platform: "windows"`, a private `ssh_target`, a relative `workdir` below that SSH account’s home, and an available Python interpreter. Omit `ssh_target` for the local Linux operator. Paths to source inputs and coordinator outputs are resolved from the coordinator’s working directory.

```json
{
  "source_manifest": "build/release/VERSION/source/source.json",
  "output_dir": "build/release/VERSION/interactive-control",
  "machines": {
    "linux": {
      "platform": "linux",
      "python": "python3",
      "workdir": "build/release/VERSION/interactive-operators/linux",
      "wheel": "build/release/VERSION/wheels/LINUX_WHEEL.whl",
      "evidence_dir": "build/release/VERSION/conformance/linux"
    },
    "mac": {
      "platform": "macos",
      "ssh_target": "PRIVATE_SSH_TARGET",
      "python": "python3",
      "workdir": "release-interactive-VERSION",
      "wheel": "build/release/VERSION/wheels/MAC_WHEEL.whl",
      "evidence_dir": "build/release/VERSION/conformance/mac"
    }
  }
}
```

When the maintainer is ready at a computer, start that operator from the coordinator. Closing a window advances the batch. The six demo scenes cover pan/zoom, arcball, text/resize, image probing, textured mesh and picking; a seventh window reopens the first scene to check close/reopen. The batch also covers the exact-wheel quickstart check. Each window title identifies its release scenario. Process completion remains separate from visual and interaction acceptance.

```sh
just release-interactive start --machine mac
just release-interactive status --machine mac
just release-interactive collect --machine mac
```

Collect after the batch finishes. The coordinator verifies the transferred archive checksum, candidate identity and runner hash, then stores immutable collection snapshots and `feedback.json` under its configured output directory. Later collections preserve existing feedback. Reopen one scene when needed. Use `stop --machine LABEL` to stop an owned batch if it hangs; interruption never counts as a passed scene:

```sh
just release-interactive start --machine mac --scene picking
```

The maintainer can send one summary after all examples on a computer. Record those actual observations in the coordinator’s `feedback.json`: all eight manual scenario IDs need a pass, fail or explicitly justified skip with a nonempty observation. Each feedback file identifies its source, wheel hash and physical machine ID. Import only after receiving the maintainer’s observations and decision:

```sh
just release-interactive record --machine mac --approved-by OBSERVER
```

The importer rejects feedback for another candidate or machine, changed execution logs, offscreen receipts and passed scenarios without successful interactive execution. It delegates the decision to the existing conformance approval gate. Failures reject acceptance. Repeat for Linux and Windows, then regenerate the normal conformance aggregate and register its new hash in the release state before running strict release gates. Preserve the raw reports and initial failures. Remove the owned Windows task once review and any replays are finished:

```sh
just release-interactive cleanup --machine windows
```

The portable validation pack includes the coordinator, operator, source-staging and conformance tools. Interactive tooling can validate an already built candidate without changing its wheel bytes; record the runner hash separately from the artifact source. A new release must select new source/wheel inputs and fresh operator directories. Human observations, freeze, tags and publication remain separate approvals.

## Live Publication Sequence

Live GitHub workflows, source-asset uploads, package-manager submissions, TestPyPI/PyPI uploads, tags, releases, and announcements require the approvals defined in `AGENTS.md`.

After approval:

1. build and checksum the exact source bundle;
2. run and inspect the exact wheel/base-package matrices and any explicitly included provider matrix;
3. validate clean installs and external consumers from downloaded artifacts;
4. attach immutable evidence and checksums;
5. publish only the reviewed artifact set;
6. verify package indexes and release assets independently after publication.

## Final wheel binary audit

Install the cross-platform readers with `python -m pip install -r tools/release_wheels/requirements-audit.txt`. Run `just wheel-audit --wheel-dir <final-wheels> --output-dir <audit-report> --require-matrix` against the repaired files selected for release. The Wheels workflow performs this audit on downloaded artifacts and uploads its JSON inventory and dark HTML report. Missing readers, unsupported tags, unexplained libraries or unresolved dependencies fail the job. Linux symbol-version limits remain subject to auditwheel repair, with an additional GLIBC baseline check in the audit.

Record the JSON report with `tools/release_automation.py candidate <version> --binary-audit <audit-report>/report.json`, alongside the existing candidate inputs. The `wheel_binary_audit` gate checks the report checksum, audit code/policy identity and exact candidate wheel hashes. Changing an audited wheel or the audit policy requires another audit. Existing historical artifacts and passing runtime tests do not automatically satisfy a new policy.

Installed checks accept `--runtime-audit` to compile the policy consumer and execute the package from a relocated directory with spaces, with development search paths removed. Add `--render --validation-layer-audit` on each required physical platform. The normal render disables validation layers; a separate opt-in control uses an explicitly located external Khronos layer and records an intentional write-after-write diagnostic without submitting invalid commands to the GPU. Missing layers or graphics capability fail a requested control. Conformance reports retain the runtime JSON, its checksum, wheel identity and probe-code identity; strict release acceptance requires the new runtime gates to pass.

macOS repair normalizes dylib self-identifiers to `@rpath/<basename>`, renews ad-hoc signatures and verifies them after changing binary bytes. A dylib self-identifier is distinct from its dependency loading paths; the report records both. Corrected wheels have new hashes and require affected installed-artifact checks. Keep original-wheel findings separate from repaired derivatives.

The audit records debug-information presence without treating it as proof of a Debug build. Datoviz's installed version, Release default policy and runtime behaviour are tested directly. Windows Debug CRT imports and known Debug DLLs are forbidden. Third-party optimization flags cannot be proved from arbitrary binary metadata; retain authoritative dependency build provenance when available and state that limitation when it is unavailable. External MSVC Release redistributables are an explicit Python/runtime prerequisite, not silently classified as bundled DLLs.
