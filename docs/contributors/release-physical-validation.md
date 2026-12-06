# Physical Release Validation

Use this procedure for every release candidate and final release. Durable requirements live in the
[`PHYSICAL_VALIDATION.md` specification](https://github.com/datoviz/datoviz/blob/main/spec/release/PHYSICAL_VALIDATION.md);
current candidate state and pending machine work live in `agents/now/`.


## Inputs And Safety

Set the concrete release version, artifact commit, release commit, wheel-workflow run ID, host
wheel, and stable machine ID before starting. Work from a compatible clean checkout and preserve
unrelated changes. Keep wheels, captures, logs, and evidence under
`build/release/<version>/`; do not stage them.

Do not push, dispatch workflows, upload evidence, or publish during physical validation without the
explicit approval required by the repository rules.


## Coordinated Interactive Batches

The normal release operator can prepare and supervise the installed-wheel interaction batch on local and SSH-connected platforms from one coordinator. Keep machine targets and access details in an ignored local configuration. Evidence and the maintainer's feedback return to the coordinator.

```sh
just release-interactive --help
just release-interactive prepare --config path/to/local-operators.json
just release-interactive status --config path/to/local-operators.json
```

Start a selected machine only when the maintainer is ready, using `start --machine <machine-label>`. After the batch, use `collect`, enter actual observations in the collected `feedback.json`, and use `record --approved-by <reviewer>` to record acceptance. Keep explicit failures and skips. The tool does not invent human feedback or waive the candidate's source/native, artifact-identity or installed-consumer checks below. Use `stop` and `cleanup` after the session as appropriate.


## 1. Verify The Candidate Artifact

Record host facts, `git rev-parse HEAD`, and `git status --short --branch`. Inspect the selected
successful `wheels.yml` run and require its `headSha` to equal the artifact commit. Record the wheel
filename and SHA-256 before installation.

If the release commit differs, require it to descend from the artifact commit and audit the complete
diff before accepting the wheel:

```sh
git merge-base --is-ancestor <artifact-commit> <release-commit>
git diff --name-status <artifact-commit>..<release-commit>
git diff --stat <artifact-commit>..<release-commit>
```

Record why every intervening file is artifact-neutral and runtime-neutral. Release-process prose,
authored documentation, and site navigation normally qualify. Native/Python source, headers,
bindings, live examples, build or packaging inputs, dependencies, versions, wheel workflows,
runtime payloads, and uncertain files require a new wheel run.

Install only that wheel into a new virtual environment. Run the applicable installed validator:

```sh
just release-machine-validate <version> --wheel <wheel> --profile rc --machine-id <machine-id>
```

Use `full` on the designated graphics-capable host. A validation pack may instead run
`./validate-rc.sh`, `./validate-full.sh`, or `./validate.ps1 -Profile rc`. Retain the resulting
evidence directory.


## 2. Run The Exact-Wheel Quickstart

Run the Quickstart from a directory outside the checkout using the fresh wheel environment. Copying
the fixture to a disposable directory prevents an accidental checkout import.

Linux and macOS:

```sh
release_scratch=$(mktemp -d)
cp /path/to/datoviz/examples/docs/quickstart.py "$release_scratch/quickstart.py"
cd "$release_scratch"
/path/to/wheel-venv/bin/python quickstart.py
```

Windows PowerShell:

```powershell
$releaseScratch = New-Item -ItemType Directory -Path ([IO.Path]::GetTempPath()) `
  -Name ("datoviz-release-" + [guid]::NewGuid())
Copy-Item C:\path\to\datoviz\examples\docs\quickstart.py $releaseScratch\quickstart.py
Set-Location $releaseScratch
& C:\path\to\wheel-venv\Scripts\python.exe .\quickstart.py
```

Ask the maintainer to resize, pan, zoom, and close the window normally. Record `pass` only after all
four actions succeed. The exact-wheel Quickstart is a distinct manual scenario; neither an
offscreen render nor a checkout-built native example can satisfy it. Retain the wheel checksum,
interpreter path, imported `datoviz` path, command, and interaction observation beside this result.


## 3. Run The Fixed Native Interaction Set

Build the checkout at the artifact commit, or at a descendant release commit whose intervening diff
has also been audited as runtime-neutral. Launch each executable without `--png`,
`--smoke-ms`, or other bounded flags. State the requested action, wait for the maintainer's result,
then close the program before launching the next one.

| Example | Maintainer action |
| --- | --- |
| `start/scatter` | Resize; pan and wheel-zoom. |
| `features/controller_arcball` | Rotate and zoom the 3D view. |
| `features/text_block` | Resize; verify text remains legible and correctly laid out. |
| `features/image_probe` | Move the probe; verify the readout changes coherently. |
| `features/mesh_texture` | Rotate the textured mesh; verify texture and depth remain correct. |
| `features/picking` | Exercise picking, resize, close, reopen once, and close again. |

The checkout command is:

```sh
./build/examples/c/<example>
```

These rich examples are currently checkout-built because the wheel does not package interactive
examples. Report them as source live-smoke evidence paired with the exact-wheel Quickstart and
installed validator. Do not describe them as wheel-contained examples.

On a constrained but supported host, `scatter`, `controller_arcball`, and `text_block` are the
minimum focused set. Record every omitted example as `skip` with its reason.


## Platform Additions

### Linux

Record distribution/version, architecture, GPU, Vulkan implementation, and driver. Use `just build`
for the native examples. A host without a desktop session may run automated offscreen validation,
but its manual profile is `skip`; offscreen output does not satisfy live interaction.

Linux x86_64 with a Vulkan GPU is required. Linux aarch64 execution is required when a native host
is available.

### macOS

Record `uname -m`, `sw_vers`, CPU, GPU, Vulkan/MoltenVK, and compiler facts. Use `direnv exec .` for
graphics commands when available. Apple Silicon runs the full interaction set; Intel runs at least
the focused set and records other checks explicitly.

On Apple Silicon, also perform the documented IPython `RunSession` close/reopen test from
[`use-ipython.md`](../how-to/use-ipython.md). When Qt development packages and PyQt6 are present,
run the optional native Qt and hosted PyQt smoke checks; otherwise record an explicit provider skip.

The designated Linux documentation host supplies the strict MkDocs/WebGPU build. Do not install
Emscripten merely to repeat that proof on a Mac.

### Windows

Record Windows version, architecture, GPU, and driver. Run the PowerShell validator before the
interactive phase. Treat an assertion dialog, hidden crash dialog, or hung process as a failure and
record its text; a zero exit observed only after dismissing a dialog is not a pass.

Windows AMD64 is required. Windows ARM64 execution is required when a native host is available; do
not execute an ARM64 wheel on an x64 host.


## Full Example Review Partition

The definitive pre-freeze example review may be split across four machines. Together these assignments cover all 117 reviewed manifest IDs exactly once:

| Worker | Focus | Review batches | Count |
| --- | --- | --- | ---: |
| A | Portable core | 00–05, 11 | 38 |
| B | Portable graphics | 06–08, 12–15, 17–18 | 40 |
| C | Native and optional providers | 09, 10, 19, 22 | 22 |
| D | Prepared data and showcases | 16, 20, 21 | 17 |

Run each assigned batch interactively with `just review <batch> --strict` and record the exact commit, host facts, batch result, and visual observations. Use an isolated capture directory when producing comparison images. Worker D must use a clean `data` checkout and controlled user cache, then repeat one prepared-data example from outside the repository to verify its missing-data diagnostic.

Batch 22 contains three C examples plus the C++ ImPlot and Qt examples. The strict C runner intentionally rejects and names those non-C members instead of silently omitting them. Run the three C entries with `just review 22`, then launch the built ImPlot and Qt executables explicitly on a host configured for those providers; record a skip when a provider was deliberately deferred or unavailable.

This partition complements the fixed interaction set rather than replacing it. Automated frame-bounded runs prove lifecycle behavior, while the maintainer's live review supplies the subjective rendering and interaction decision.


## 4. Record And Return Evidence

Record:

1. machine ID, OS/architecture, GPU, driver, and runtime facts;
2. release version, artifact commit, release commit, workflow run ID, wheel filename, and checksum;
3. intervening-diff classification when the two commits differ;
4. installed-validator profile and evidence path;
5. exact-wheel Quickstart result;
6. one result for every selected native example;
7. resize, close, reopen, visual, and lifecycle observations;
8. explicit skips and blocking failures.

Summarize the results to the maintainer before moving to another machine. A new artifact checksum or
artifact/runtime-affecting intervening change makes the corresponding evidence stale. An audited
artifact-neutral release commit does not require a rebuild or repeat pass.


## Agent-First Campaign Commands

The worker agent can download the native wheel from an exact successful Wheels run, clear local
Vulkan SDK and dynamic-library discovery overrides, and run the shared cloud/physical unattended
profile twice without maintainer input:

```sh
just release-test-physical <wheels-run-id> <version> --machine-id macbook-m3
```

After it guides the maintainer through the fixed interaction set above, it records every result.
Omitted scenarios remain pending and cannot be approved:

```sh
just release-test-approve \
  --evidence-dir build/release/<version>/conformance/macbook-m3 \
  --approved-by cyrille \
  --result 'exact-wheel-quickstart=pass:wheel SHA-256, interpreter, import path, command; resize, pan, zoom, and close succeeded' \
  --result 'scatter-panzoom=pass:resize, pan, and wheel-zoom succeeded' \
  --result 'arcball-3d=pass:rotate and zoom succeeded' \
  --result 'text-resize=pass:text remained legible after resize' \
  --result 'image-probe=pass:probe readout changed coherently' \
  --result 'textured-mesh=pass:texture and depth remained correct while rotating' \
  --result 'picking=pass:picking and resize succeeded' \
  --result 'close-reopen=pass:closed, reopened, and closed normally'
```

Every manual result requires a non-empty observation. Use `skip:<reason>` for an unavailable
optional scenario and `fail:<observation>` for a failure; do not turn an automated native-window
smoke into a human interaction pass.

Submission requires ORAS, GitHub CLI authentication, package write access, and explicit upload
approval. `--confirm yes` creates a checksummed archive, pushes it to
`ghcr.io/datoviz/datoviz-release-evidence`, and dispatches the intake workflow:

```sh
just release-test-submit \
  --evidence-dir build/release/<version>/conformance/macbook-m3 \
  --confirm yes
```

The intake workflow safely extracts the bundle, checks the immutable campaign identity, rejects
failed or unapproved evidence, and retains the accepted bundle as a GitHub Actions artifact. The
release machine is also a worker and must submit its own evidence. Its agent may repeatedly poll
accepted submissions and regenerate the combined hosted/physical HTML report:

```sh
just release-evidence-sync <wheels-run-id> \
  --input path/to/hosted-evidence \
  --expected-machine macbook-m3
```

The report opens from `build/physical-evidence/report/index.html`. Hosted and physical rows retain
their distinct execution classes and manual state. Missing required machines remain visible and
fail the report; hosted success never substitutes for unavailable physical testing.

An agent performs unattended work before requesting attention, stops on an unattended failure, and
only asks the maintainer when interactive scenarios are ready. It must not infer a human pass from
an exit code, screenshot, synthetic input, or earlier run.
