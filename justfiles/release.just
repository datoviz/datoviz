version:
    #!/usr/bin/env sh
    set -e
    VERSION=$(awk '
    /#define DVZ_VERSION_MAJOR/ { major = $3 }
    /#define DVZ_VERSION_MINOR/ { minor = $3 }
    /#define DVZ_VERSION_PATCH/ { patch = $3 }
    /#define DVZ_VERSION_DEVEL/ { dev = $3 }
    END { print major "." minor "." patch dev }
    ' "include/datoviz/common/version.h")
    echo ${VERSION}
#

version-bump version confirm='no':
    @just bump "{{version}}" "{{confirm}}"
#

bump version confirm='no':
    #!/usr/bin/env python
    from datetime import datetime
    import re
    import subprocess

    if "{{confirm}}" != "yes":
        raise SystemExit("Refusing to bump versions without confirm=yes. Run: just version-bump {{version}} yes")

    # Define the version
    version = "{{version}}"
    match = re.fullmatch(r'(\d+)\.(\d+)\.(\d+)((?:dev|a|b|rc)\d+)?', version)
    if match is None:
        raise SystemExit(f"Invalid PEP 440 release version: {version}")
    major, minor, patch, dev = match.groups()
    dev = dev or ""

    # Function to update file content using regex
    def update_file(file_path, patterns_replacements):
        with open(file_path, 'r') as file:
            content = file.read()
        for pattern, replacement in patterns_replacements:
            content = re.sub(pattern, replacement, content, flags=re.MULTILINE)
        with open(file_path, 'w') as file:
            file.write(content)

    # Update the include file with the new version numbers
    include_file = "include/datoviz/common/version.h"
    include_patterns_replacements = [
        (r'#define DVZ_VERSION_MAJOR \d+', f'#define DVZ_VERSION_MAJOR {major}'),
        (r'#define DVZ_VERSION_MINOR \d+', f'#define DVZ_VERSION_MINOR {minor}'),
        (r'#define DVZ_VERSION_PATCH \d+', f'#define DVZ_VERSION_PATCH {patch}'),
        (r'#define DVZ_VERSION_DEVEL[^\n]*', f'#define DVZ_VERSION_DEVEL {dev}'.strip())
    ]
    update_file(include_file, include_patterns_replacements)
    print(f"Updated {include_file}")

    # Get today's date in ISO format (YYYY-MM-DD)
    today_date = datetime.now().strftime("%Y-%m-%d")

    # Update the CITATION.cff file with the new version number
    citation_file = "CITATION.cff"
    citation_patterns_replacements = [
        (r'^version: .+', f'version: {version}'),
        (r'^date-released: .+', f'date-released: {today_date}'),
    ]
    update_file(citation_file, citation_patterns_replacements)
    print(f"Updated {citation_file}")

    # Update the pyproject.toml file with the new version number
    toml_file = "pyproject.toml"
    toml_patterns_replacements = [
        (r'^version = ".+"', f'version = "{version}"')
    ]
    update_file(toml_file, toml_patterns_replacements)
    print(f"Updated {toml_file}")

    # Call the `just ctypes` command
    subprocess.run(["just", "ctypes"], check=True)
    print("Updated ctypes wrapper")
#

tag version confirm='no':
    @if [ "{{confirm}}" != "yes" ]; then echo "Refusing to create tag without confirm=yes. Run: just release-tag {{version}} yes" >&2; exit 2; fi
    @git tag -a v{{version}} -m "v{{version}}"
#

release-tag version confirm='no':
    @just tag "{{version}}" "{{confirm}}"
#

release-plan version:
    @python3 tools/release_automation.py plan "{{version}}"
#

release-dry-run version *args:
    @python3 tools/release_automation.py dry-run "{{version}}" {{args}}
#

release-notes version *args:
    @python3 tools/release_automation.py release-notes "{{version}}" {{args}}
#

release-docs-validate version *args:
    @python3 tools/release_automation.py docs-validate "{{version}}" {{args}}
#

release-candidate version *args:
    @python3 tools/release_automation.py candidate "{{version}}" {{args}}
#

release-validation-pack version *args:
    @python3 tools/release_automation.py validation-pack "{{version}}" {{args}}
#

release-machine-plan version *args:
    @python3 tools/release_automation.py machine-plan "{{version}}" {{args}}
#

release-ingest-evidence version path *args:
    @python3 tools/release_automation.py ingest-evidence "{{version}}" "{{path}}" {{args}}
#

release-gates version *args:
    @python3 tools/release_automation.py gates "{{version}}" {{args}}
#

release-testpypi version *args:
    @python3 tools/release_automation.py testpypi "{{version}}" {{args}}
#

release-github-draft version *args:
    @python3 tools/release_automation.py github-draft "{{version}}" {{args}}
#

release-create-tag version *args:
    @python3 tools/release_automation.py create-tag "{{version}}" {{args}}
#

release-pypi version *args:
    @python3 tools/release_automation.py pypi "{{version}}" {{args}}
#

release-github-publish version *args:
    @python3 tools/release_automation.py github-publish "{{version}}" {{args}}
#

release-docs-publish version *args:
    @python3 tools/release_automation.py docs-publish "{{version}}" {{args}}
#

release-machine-validate version *args:
    @python3 tools/release_automation.py machine-validate "{{version}}" {{args}}
#

release-test *args:
    @python3 tools/release_wheels/conformance.py run {{args}}
#

[positional-arguments]
release-test-approve *args:
    @python3 tools/release_wheels/conformance.py approve "$@"
#

release-test-physical wheel_run_id version *args:
    @python3 tools/release_wheels/conformance.py physical --wheel-run-id "{{wheel_run_id}}" --version "{{version}}" {{args}}
#

[positional-arguments]
release-interactive *args:
    @python3 tools/release_wheels/operators.py "$@"
#

release-test-submit *args:
    @python3 tools/release_wheels/conformance.py submit {{args}}
#

release-evidence-sync wheel_run_id *args:
    @python3 tools/release_wheels/conformance.py sync --wheel-run-id "{{wheel_run_id}}" {{args}}
#

package-index-report workflow_run_id *args:
    @python3 tools/release_wheels/index_verify.py fetch --workflow-run-id "{{workflow_run_id}}" {{args}}
#

release-report version *args:
    @python3 tools/release_automation.py report "{{version}}" {{args}}
#

runid:
    @echo "Use the manual .github/workflows/wheels.yml workflow for v0.4 RC wheel builds." >&2
    @echo "Query the selected GitHub Actions run ID explicitly before downloading artifacts." >&2
    @exit 1
#

# Download the built wheel artifacts
download:
    @echo "Obsolete v0.3 artifact download flow. Use manual .github/workflows/wheels.yml artifacts plus just wheel-inspect/wheel-check." >&2
    @exit 2
#

draft confirm='no':
    #!/usr/bin/env sh
    if [ "{{confirm}}" != "yes" ]; then
        echo "Refusing to create a GitHub release draft without confirm=yes. Prefer the documented manual RC flow." >&2
        exit 2
    fi
    echo "Obsolete v0.3 draft flow. Use the v0.4 release checklist and vetted artifacts." >&2
    exit 2
#

release-draft confirm='no':
    @just draft "{{confirm}}"
#

upload confirm='no':
    #!/usr/bin/env sh
    if [ "{{confirm}}" != "yes" ]; then
        echo "Refusing PyPI upload without confirm=yes. Prefer TestPyPI rehearsal and the manual release checklist." >&2
        exit 2
    fi

    # Put this in your ~/.pypirc:
    # [pypi]
    #     username = __token__
    #     password = pypi-YOUR_API_TOKEN_HERE

    tag=$(git describe --tags --abbrev=0)
    artifacts_dir="release_artifacts/$tag"
    twine upload $artifacts_dir/*.whl
#

pypi-upload confirm='no':
    @just upload "{{confirm}}"
#

wheels:
    #!/usr/bin/env sh
    echo "The v0.4 wheel workflow is manual: .github/workflows/wheels.yml" >&2
    echo "Use local validation first: just wheel-ci-local <platform-tag>" >&2
    echo "Then dispatch the GitHub Actions workflow from the Actions tab or gh workflow run." >&2
    exit 1
#

nightly arg='' confirm='no':
    #!/usr/bin/env sh
    set -e
    if [ "{{confirm}}" != "yes" ]; then
        echo "Refusing nightly artifact mutation without confirm=yes." >&2
        exit 2
    fi

    DATE=$(date +%Y%m%d)
    VERSION_TAG="dev${DATE}"
    OUTDIR="dist"

    echo "📦 Building nightly wheel with tag: $VERSION_TAG and arg: {{arg}}"

    # Optionally clean the dist directory
    rm -rf $OUTDIR/*
    mkdir -p $OUTDIR

    # Build the wheel
    just wheel {{arg}}

    # Find the built wheel
    WHEEL=$(ls $OUTDIR/datoviz-*.whl | head -n 1)

    if [ ! -f "$WHEEL" ]; then
        echo "❌ No wheel found in $OUTDIR/"
        exit 1
    fi

    # Only rename if not already tagged
    BASENAME=$(basename "$WHEEL")
    if echo "$BASENAME" | grep -q "$VERSION_TAG"; then
        echo "✅ Wheel already tagged with $VERSION_TAG: $BASENAME"
    else
        NEWNAME=$(echo "$BASENAME" | sed "s/dev0/$VERSION_TAG/")
        if [ "$BASENAME" = "$NEWNAME" ]; then
            echo "ℹ️  No rename needed: $BASENAME == $NEWNAME"
        else
            echo "Renaming $BASENAME → $NEWNAME"
            mv "$WHEEL" "$OUTDIR/$NEWNAME"
        fi
    fi

    echo "✅ Nightly wheel ready: $OUTDIR/$(ls $OUTDIR | grep $VERSION_TAG)"
#

# Display the list of commits since the last tag.
commits since='' until='':
    #!/usr/bin/env sh
    set -e
    tag=""
    if [ -z "{{since}}" ]; then
        tag=$(git describe --tags --abbrev=0)
        since=$(git log -1 --date=format:'%Y-%m-%d' --format=%ad "${tag}")
    else
        since="{{since}}"
    fi
    if [ -z "{{until}}" ]; then
        until=$(date +%Y-%m-%d)
    else
        until="{{until}}"
    fi
    echo "commits between ${since} (tag: ${tag}) and ${until}:\n"
    git log --since="$since" --until="$until" --pretty=format:"%s" | sort | uniq
#

release-commits since='' until='':
    @just commits "{{since}}" "{{until}}"
#

release-preflight profile='rc1' *args='':
    @python3 tasks/release_preflight.py "{{profile}}" {{args}}
#


# -------------------------------------------------------------------------------------------------
dockerpush name confirm='no':
    @if [ "{{confirm}}" != "yes" ]; then echo "Refusing Docker push without confirm=yes." >&2; exit 2; fi
    @docker build -t rossant/datoviz_{{name}}:latest -f docker/Dockerfile_{{name}} .
    @docker login
    @docker push rossant/datoviz_{{name}}:latest
    # docker run -it rossant/datoviz_{{name}}:latest
#

docker-push name confirm='no':
    @just dockerpush "{{name}}" "{{confirm}}"
#

# on macOS do
# export DOCKER_HOST=$(docker context inspect | jq -r '.[0].Endpoints.docker.Host')
[linux]
[macos]
act arg:
    act --bind --env USING_ACT=1 -j {{arg}}
#

ci-act arg:
    @just act "{{arg}}"
#

[windows]
act arg:
