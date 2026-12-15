# RC4 continuation after Linux IBL review

Updated 2026-12-08. Read `AGENTS.md` and the current lane instructions before acting. This handoff records accepted work and pending integration; it does not authorize a merge, push, freeze, tag, package upload or public publication.

## Start here

1. Continue IBL application acceptance on macOS, then Windows, using the existing private review page and its native launch buttons. Wait for the maintainer's green light or page action before launching attended windows. Keep automated and human results separate. The private URL and routing configuration are in the ignored evidence listed below.
2. Review and integrate the completed benchmark worker's changes before relying on its measurements. Its physical macOS/Windows runs are untested; its Linux render-call timing floor needs investigation before interpreting results as renderer throughput.
3. Review the uncommitted RC4 checklist reconciliation, then prepare an exact renderer-branch integration proposal. Reconcile hosted/provider/tutorial gates against current evidence rather than treating every historical pending paragraph as current work.
4. Prepare the remaining exact-candidate and release decisions. No consumer baseline promotion or release publication has been approved here.

## Repositories and identities

- Datoviz: `rc4/renderer-correctness-performance`. Runtime/package baseline remains `1a2f81c0a7027a8c074c3799270956c399672eea`; later build/test/conda corrections are `0519a9a58`. The per-adapter operator tooling is `2dcfed6f3`. Do not describe the wheels as rebuilt from a later documentation/tooling commit.
- `ibl-datoviz`: `feature/datoviz-v04`; keep `main` untouched. Application review implementation is in `feb6f9c`, `2de5354`, `5b8aaef`, `620ed29`; the isolated reader-provenance test correction is `9986bf1`; the trajectory context correction and review history are `40ed3bd`, `31c754d`. Read that repository's `docs/NEXT_STEPS.md` for current acceptance.
- IBL's existing adopted Datoviz source pin remains `4ba28d359`; the review uses isolated candidate-wheel environments. Neither the pin nor lockfile was changed to adopt the candidate.
- No worker remains running at this handoff. Launch metadata and reports are durable; do not assume an old PID still owns work.

## Accepted and prepared evidence

All three default Datoviz exact-wheel attended batches passed. Windows default-adapter feedback did not identify a GPU; a later explicitly pinned NVIDIA attended batch passed separately. Both Windows adapters passed pinned automated preflights. The separate attended AMD engine batch remains pending.

The IBL review has six scenarios: atlas exploration, batched trajectories, linked slices, scalar values, two-recording selection and dynamic updates. The original bundle `620ed29782-1a2f81c0a-9011e71d` received six Linux NVIDIA passes and one computer pass. The trajectory pass requested less cluttered anatomical context.

The corrected bundle `31c754de14-1a2f81c0a-9011e71d` uses six major anatomical landmarks, preserves all 698 trajectories in one path visual, and preserves detailed atlas mappings and selection identities. Only the trajectory scenario definition changed. The maintainer replayed it on Linux and accepted it with “ok reviewed, all good.” That pass is recorded against its completed interactive session. The other five passes remain historical evidence on the original exact bundle; no Linux repetition is requested.

Automated checks of the corrected trajectory scenario pass on Linux NVIDIA, macOS Apple GPU, Windows NVIDIA and Windows AMD, five steps each. All six scenario videos were regenerated for the new bundle; videos are Linux captures, while other platforms have screenshots. The worker reports 168 focused checks passing in both candidate and locked environments, plus lint, formatting and strict documentation checks. Human IBL reviews on macOS and Windows remain pending. Windows AMD attended launches remain disabled pending explicit approval.

The candidate-environment failure was a unit test reading real Git-install metadata despite mocking the contour launch. `9986bf1` supplies controlled provenance and adds rejection checks without changing runtime behavior. The full candidate suite then passed 1,597 tests with four skips and no failures. Subsequent context work used focused checks; do not describe that earlier full-suite result as an exact full run of the later context commit.

## Pending work and boundaries

- Preserve the original AMD logical-device `ERROR_DEVICE_LOST` incident. Many clean source repeats and current application smokes do not establish its cause. No speculative driver or engine fix was made.
- Preserve the macOS primitive-restart warning and approximately 88 MB teardown report; no leak-clean claim. The separate Linux NVIDIA retained-allocation reproducer is distinct evidence.
- Optional Qt split packages pass local automated checks on all three platforms. Attended Qt, hosted exact-provider gates and official publication retain their separate scope.
- Matplotlib compatibility retains known extent discrepancies. The unchanged corpus rendered successfully; that does not establish complete visual parity or authorize downstream baseline updates.
- The benchmark worker implemented 60-second and 600-second profiles, three-computer concurrency and Windows `amd|nvidia|both` selection. Its 17 focused tests and one Linux installed-wheel smoke are worker evidence, not integration acceptance. Review deadline enforcement, actual measured work, comparison validity and remote execution before adoption.
- Seven Datoviz handoff/status files were edited by the reconciliation worker but remain uncommitted. New benchmark files and `spec/testing/BENCHMARK_SUITE.md` also remain uncommitted. Review these exact changes before staging. Preserve the pre-existing generated `datoviz/_ctypes.py` modification; do not stage it.
- IBL has pre-existing untracked `.python-version` and `bugs/`; preserve them. The private gateway repository has uncommitted route/inventory changes; do not commit them without following its approval rules.
- A worker reported accidentally printing three runtime gateway keys into its private execution transcript. Values are not reproduced here. The maintainer subsequently scoped work to the test failure only, so no rotation was attempted. Keep this reported risk visible and obtain appropriate authorization before remediation. Never dump runtime gateway configuration, secrets or the raw affected transcript.
- The maintainer says the private review page works. The review service is transient and may need restarting after reboot/logout; consult its local report. This does not imply every authenticated browser action has been independently audited.

## Local evidence for the next agent

All paths below are relative to the relevant repository and contain ignored execution evidence, not publishable package payloads.

- Datoviz `build/rc4-renderer-preparation/ibl-context-correction/{report.md,result.json,media/}`: correction, before/after comparison, source identities and platform sessions.
- Datoviz `build/rc4-renderer-preparation/ibl-application-review/{supervisor-report.md,result.json,candidate-failure-followup.json}`: initial application review, private URL, service/operator notes and resolved test failure.
- Datoviz `build/rc4-renderer-preparation/review-reconciliation/{worker-report.md,result.json}`: RC4 gate table, exceptions and immutable private readiness snapshot.
- Datoviz `build/rc4-renderer-preparation/benchmark-suite/{worker-report.md,launch.json,smoke/}`: benchmark implementation evidence and limitations.
- Datoviz `build/rc4-renderer-preparation/package-qualification-1a2f81c0a/`: source archive, exact wheels, conformance and operator configuration. The GPU-specific configuration is `operators-gpu-v2.local.json`; do not use the superseded failed first attempt.
- IBL `build/rc4-review/feedback/feedback.jsonl`: authoritative append-only human feedback. Preserve earlier entries and candidate identities.
- IBL `build/rc4-review/{config.local.json,bundles/,sessions/,videos/}`: current review configuration, immutable bundles, automatic/interactive receipts and media.
- IBL `build/rc4-review/tests/reader-provenance-fix-620ed29/`: full candidate test log and JUnit results.

Humanizer review covers this handoff only. The IBL acceptance update in `docs/NEXT_STEPS.md` also received a scoped prose pass; unrelated historical prose was not reviewed.
