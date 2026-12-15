"""Regression tests for the release automation CLI."""

import datetime as dt
import importlib.util
import json
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

ROOT_DIR = Path(__file__).resolve().parents[1]
TOOL_PATH = ROOT_DIR / "tools" / "release_automation.py"


def _load_release_automation():
    spec = importlib.util.spec_from_file_location("release_automation", TOOL_PATH)
    assert spec is not None
    assert spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def test_exported_validation_pack_audits_without_source_checkout(tmp_path, monkeypatch):
    """The portable auditor must carry its module closure and exact license authorities."""
    tool = _load_release_automation()
    monkeypatch.setattr(tool, "state_or_new", lambda version: {"artifacts": []})
    monkeypatch.setattr(tool, "save_state", lambda version, state: None)
    wheel = tmp_path / "datoviz-0.4.0rc3-py3-none-manylinux_2_34_x86_64.whl"
    wheel.write_bytes(b"inventory-only fixture; no native execution")
    args = SimpleNamespace(version="0.4.0rc3", wheel=[wheel], output_dir=tmp_path / "packs", dry_run=False)
    assert tool.validation_pack(args) == 0
    pack = args.output_dir / "datoviz-0.4.0rc3-validation"
    code = """import json,sys
from pathlib import Path
source,pack=map(Path,sys.argv[1:])
sys.path=[p for p in sys.path if Path(p).resolve()!=source.resolve()]
sys.path.insert(0,str(pack))
from tools.datoviz_build_backend.binary_audit import audit_identity
from tools.datoviz_build_backend.runtime_licenses import license_inventory
from tools.release_wheels import operators
assert Path(operators.__file__).resolve().is_relative_to(pack)
for name,module in tuple(sys.modules.items()):
    if name.startswith('tools.datoviz_build_backend.'):
        assert Path(module.__file__).resolve().is_relative_to(pack),name
print(json.dumps({'identity':audit_identity(),'components':len(license_inventory()['components'])}))
"""
    result = subprocess.run([sys.executable, "-I", "-c", code, str(ROOT_DIR), str(pack)],
                            cwd=tmp_path, check=True, capture_output=True, text=True)
    from tools.datoviz_build_backend.binary_audit import audit_identity
    from tools.datoviz_build_backend.runtime_licenses import license_inventory
    exported = json.loads(result.stdout)
    assert exported["identity"] == audit_identity()
    assert exported["components"] == len(license_inventory()["components"])


def test_utc_now_is_python_310_compatible_utc_timestamp() -> None:
    """Ensure release timestamps use APIs available on Python 3.10."""
    release_automation = _load_release_automation()
    timestamp = release_automation.utc_now()

    assert timestamp.endswith("Z")
    parsed = dt.datetime.fromisoformat(timestamp.removesuffix("Z") + "+00:00")
    assert parsed.tzinfo == dt.timezone.utc
    assert parsed.microsecond == 0


def test_rc2_machine_matrix_records_physical_host_exceptions() -> None:
    """RC2 requires the available M3 without pretending hosted CI is physical evidence."""
    release_automation = _load_release_automation()

    rows = {
        row["class"]: row
        for row in release_automation.machine_matrix([], version="0.4.0rc2")
    }

    assert rows["macos-arm64"]["status"] == "missing"
    assert rows["linux-x86_64-vulkan"]["status"] == "excluded-unavailable"
    assert rows["windows-amd64"]["status"] == "excluded-unavailable"
    assert "hosted Linux" in rows["linux-x86_64-vulkan"]["exception"]
    assert "hosted Windows" in rows["windows-amd64"]["exception"]


def test_rc2_machine_exceptions_do_not_weaken_rc3() -> None:
    """The narrow RC2 exception must not change later-candidate physical requirements."""
    release_automation = _load_release_automation()

    rows = {
        row["class"]: row
        for row in release_automation.machine_matrix([], version="0.4.0rc3")
    }

    assert rows["macos-arm64"]["status"] == "missing"
    assert rows["linux-x86_64-vulkan"]["status"] == "missing"
    assert rows["windows-amd64"]["status"] == "missing"


def test_rc2_command_plan_discloses_machine_exceptions() -> None:
    """Maintainer-facing plans make the reduced physical matrix explicit."""
    release_automation = _load_release_automation()

    plan = release_automation.command_plan("0.4.0rc2")

    assert "linux-x86_64-vulkan: required=excluded-unavailable" in plan
    assert "windows-amd64: required=excluded-unavailable" in plan
    assert "No physical Linux host is available for RC2" in plan
    assert "No physical Windows host is available for RC2" in plan

    machine_plan = release_automation.machine_plan_text("0.4.0rc2")
    assert "no physical action; satisfy the hosted evidence" in machine_plan


def test_github_draft_marks_release_candidate_as_prerelease(tmp_path, monkeypatch) -> None:
    """A draft for an RC uses the approved exact title, target, body, flags, and assets."""
    release_automation = _load_release_automation()
    state = _communication_fixture(release_automation, tmp_path, monkeypatch)
    _approve_all(release_automation, state)
    monkeypatch.setattr(
        release_automation,
        "require_rehearsal_ready",
        lambda version, allow_incomplete: {"state": state},
    )
    commands = []
    seen = {}

    def record(argv, dry_run):
        # Capture what gh would read while the frozen copies still exist.
        commands.append(argv)
        for arg in argv:
            if arg.startswith("/") and Path(arg).is_file():
                seen[Path(arg).name] = Path(arg).read_bytes()
        return 0

    monkeypatch.setattr(release_automation, "run_checked", record)

    result = release_automation.github_draft(
        SimpleNamespace(
            version=VERSION,
            confirm="no",
            dry_run=True,
            allow_incomplete=False,
            allow_missing_tag=True,
            notes_file=None,
        )
    )

    assert result == 0
    assert commands[0][:4] == ["gh", "release", "create", "v0.4.0rc4"]
    assert "--prerelease" in commands[0]
    assert commands[0][commands[0].index("--title") + 1] == "Datoviz v0.4.0rc4"
    assert commands[0][commands[0].index("--target") + 1] == CAND
    # gh reads private verified copies, not the mutable working files.
    notes_arg = commands[0][commands[0].index("--notes-file") + 1]
    assert "datoviz-release-frozen-" in notes_arg and not Path(notes_arg).exists()
    assert seen["release-body.md"] == (tmp_path / "notes.md").read_bytes()
    assert [Path(p).name for p in commands[1][4:-1]] == ["datoviz-0.4.0rc4-linux.whl"]
    assert seen["datoviz-0.4.0rc4-linux.whl"] == b"frozen wheel payload"


def test_github_draft_refuses_unapproved_communication(tmp_path, monkeypatch) -> None:
    """Unapproved release communication blocks the draft."""
    release_automation = _load_release_automation()
    state = _communication_fixture(release_automation, tmp_path, monkeypatch)
    monkeypatch.setattr(
        release_automation,
        "require_rehearsal_ready",
        lambda version, allow_incomplete: {"state": state},
    )
    monkeypatch.setattr(release_automation, "run_checked", lambda argv, dry_run: 0)
    args = SimpleNamespace(version=VERSION, confirm="no", dry_run=True, allow_incomplete=False,
                           allow_missing_tag=True, notes_file=None)
    try:
        release_automation.github_draft(args)
    except RuntimeError as exc:
        assert "changelog=unapproved" in str(exc)
    else:
        raise AssertionError("unapproved release communication must block the draft")


def test_conformance_campaign_matches_candidate_wheels(tmp_path, monkeypatch) -> None:
    """Accepted campaign evidence supersedes unavailable legacy physical hosts."""
    release_automation = _load_release_automation()
    from tools.datoviz_build_backend.runtime_audit import runtime_audit_identity
    monkeypatch.setattr(release_automation, "ROOT", tmp_path)
    monkeypatch.setattr(release_automation.subprocess, "call", lambda *args, **kwargs: 0)
    report_path = tmp_path / "report.json"
    report_path.write_text(
        json.dumps(
            {
                "schema": release_automation.CONFORMANCE_REPORT_SCHEMA,
                "runtime_auditor_sha256": runtime_audit_identity(),
                "status": "pass",
                "campaign": {
                    "wheel_run_id": "123",
                    "artifact_commit": "artifact",
                    "validator_commit": "validator",
                },
                "gates": {"required_machine_coverage": "pass", "wheel_runtime_relocation": "pass",
                          "wheel_validation_policy": "pass"},
                "missing_machines": [],
                "evidence": [
                    {
                        "machine_id": "cloud-linux-x86_64-lavapipe",
                        "artifact_checksums": {
                            "wheel": {"name": "datoviz-0.4.0rc1-linux.whl", "sha256": "abc"}
                        },
                    }
                ],
            }
        ),
        encoding="utf8",
    )
    artifacts = [
        {"kind": "wheel", "name": "datoviz-0.4.0rc1-linux.whl", "sha256": "abc"},
        {"kind": "conformance-report", "path": "report.json"},
    ]

    result = release_automation.conformance_campaign({"commit": "release"}, artifacts)

    assert result["status"] == "pass"
    assert result["wheel_run_id"] == "123"
    assert result["machines"] == ["cloud-linux-x86_64-lavapipe"]


def test_conformance_campaign_rejects_other_wheel_checksums(tmp_path, monkeypatch) -> None:
    """A green report cannot validate a different candidate wheel payload."""
    release_automation = _load_release_automation()
    monkeypatch.setattr(release_automation, "ROOT", tmp_path)
    monkeypatch.setattr(release_automation.subprocess, "call", lambda *args, **kwargs: 0)
    report_path = tmp_path / "report.json"
    report_path.write_text(
        json.dumps(
            {
                "schema": release_automation.CONFORMANCE_REPORT_SCHEMA,
                "status": "pass",
                "campaign": {"artifact_commit": "artifact"},
                "gates": {"required_machine_coverage": "pass"},
                "missing_machines": [],
                "evidence": [
                    {
                        "machine_id": "cloud-linux",
                        "artifact_checksums": {
                            "wheel": {"name": "datoviz-0.4.0rc1-linux.whl", "sha256": "old"}
                        },
                    }
                ],
            }
        ),
        encoding="utf8",
    )
    artifacts = [
        {"kind": "wheel", "name": "datoviz-0.4.0rc1-linux.whl", "sha256": "new"},
        {"kind": "conformance-report", "path": "report.json"},
    ]

    result = release_automation.conformance_campaign({"commit": "release"}, artifacts)

    assert result["status"] == "fail"
    assert "checksums differ" in result["detail"]


def test_binary_audit_gate_is_bound_to_exact_wheels_policy_and_report(tmp_path, monkeypatch):
    from tools.datoviz_build_backend.binary_audit import audit_identity
    release = _load_release_automation()
    monkeypatch.setattr(release, 'ROOT', tmp_path)
    path = tmp_path / 'binary-audit.json'
    report = {'schema': 'datoviz.wheel-binary-audit-report.v1', **audit_identity(), 'status': 'pass',
              'wheels': [{**audit_identity(), 'wheel': {'name': 'wheel.whl', 'sha256': 'abc'}, 'status': 'pass',
                          'errors': [], 'binaries': {'lib': {}}, 'files': [{}]}]}
    path.write_text(json.dumps(report))
    artifacts = [{'kind': 'wheel', 'name': 'wheel.whl', 'sha256': 'abc'}, release.artifact_record(path, 'binary-audit')]
    assert release.binary_audit_gate(artifacts)['status'] == 'pass'
    artifacts[0]['sha256'] = 'changed-wheel'
    assert release.binary_audit_gate(artifacts)['status'] == 'fail'
    artifacts[0]['sha256'] = 'abc'
    report['policy_sha256'] = 'old-policy'
    path.write_text(json.dumps(report))
    artifacts[1] = release.artifact_record(path, 'binary-audit')
    assert 'policy changed' in release.binary_audit_gate(artifacts)['detail']
    path.write_text('{}')
    assert 'checksum changed' in release.binary_audit_gate(artifacts)['detail']
    assert release.binary_audit_gate(artifacts[:1])['status'] == 'missing'


VERSION = "0.4.0rc4"
BASE = "0" * 40
RANGE = ["1" * 40, "2" * 40, "3" * 40]
CAND = RANGE[-1]
REFS = {"v0.4.0rc3": BASE, **{sha: sha for sha in [BASE, *RANGE]}}


def _communication_fixture(tool, tmp_path, monkeypatch, *, body=None, changelog=None):
    """Local release state with an RC3..RC4 review manifest; no Git or GitHub access."""
    monkeypatch.setattr(tool, "ROOT", tmp_path)
    def fake_range(baseline, candidate):
        assert candidate == CAND
        return list(RANGE) if baseline == BASE else RANGE[RANGE.index(baseline) + 1 :]

    monkeypatch.setattr(tool, "git_range_commits", fake_range)
    monkeypatch.setattr(tool, "git_resolve_commit", lambda ref: REFS.get(ref))
    monkeypatch.setattr(tool, "git_previous_release_tag",
                        lambda candidate, exclude: "v0.4.0rc3" if candidate == CAND else None)
    notes = "# v0.4.0rc4\n\nAdded X relative to v0.4.0rc3.\n"
    (tmp_path / "notes.md").write_text(notes, encoding="utf8")
    wheel = tmp_path / "datoviz-0.4.0rc4-linux.whl"
    wheel.write_bytes(b"frozen wheel payload")
    github = {"title": "Datoviz v0.4.0rc4", "tag": "v0.4.0rc4", "target": CAND, "draft": True,
              "prerelease": True, "assets": [wheel.name]}
    if body is not None:
        (tmp_path / "body.md").write_text(body, encoding="utf8")
        github["body_path"] = "body.md"
    manifest = {
        "schema": tool.COMMUNICATION_SCHEMA,
        "series": "v0.4",
        "baseline": "v0.4.0rc3",
        "changelog": changelog or {"disposition": "unchanged",
                                   "reason": "RC changes are tracked in release notes only."},
        "notes": {"path": "notes.md"},
        "review": {
            "baseline_ref": "v0.4.0rc3", "baseline_commit": BASE, "candidate_commit": CAND,
            "reviewed_commits": list(RANGE),
            "areas": {area: {"status": "reviewed", "evidence": f"{area} diff reviewed"}
                      for area in tool.REVIEW_AREAS},
            "checks": dict.fromkeys(tool.REVIEW_CHECKS, "pass"),
        },
        "github_release": github,
        "approvals": {},
    }
    return {
        "tag": "v0.4.0rc4",
        "commit": CAND,
        "artifacts": [tool.artifact_record(wheel, "wheel"),
                      tool.artifact_record(tmp_path / "notes.md", "release-notes")],
        "release_communication": manifest,
    }


def _approve_all(tool, state, approver="maintainer", status="approved"):
    state["release_communication"]["approvals"] = {}
    comm = tool.communication_analysis(state, VERSION)
    assert not comm["errors"], comm["errors"]
    approvals = {}
    for item in comm["items"]:
        record = {"status": status, "identity": item["identity"], "approver": approver,
                  "approved_at_utc": "2026-12-08T00:00:00Z"}
        record["binding"] = tool.approval_binding(item["id"], record)
        approvals[item["id"]] = record
    state["release_communication"]["approvals"] = approvals


def _errors(tool, state):
    return tool.communication_analysis(state, VERSION)["errors"]


def _require_ready(tool, state):
    tool.require_communication_ready(
        state, VERSION, tool.COMMUNICATION_ITEMS, allow_incomplete=False
    )


def _patch_ready(monkeypatch, tool, name, state):
    monkeypatch.setattr(tool, name, lambda version, allow_incomplete: {"state": state})


def _items(tool, state):
    comm = tool.communication_analysis(state, VERSION)
    return comm, {item["id"]: item for item in comm["items"]}


def test_unchanged_changelog_decision_requires_visible_reason(tmp_path, monkeypatch) -> None:
    """An unchanged changelog is a visible decision with a reason."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    comm, items = _items(tool, state)
    assert comm["status"] == "pass"
    assert items["changelog"]["status"] == "approved"
    assert comm["changelog"]["disposition"] == "unchanged"
    text = "\n".join(tool.render_communication_lines(comm))
    assert "disposition: `unchanged`" in text
    assert "RC changes are tracked in release notes only." in text
    state["release_communication"]["changelog"]["reason"] = " "
    comm, items = _items(tool, state)
    assert items["changelog"]["status"] == "invalid"
    assert comm["status"] == "fail"


def test_incomplete_or_sampled_review_is_rejected(tmp_path, monkeypatch) -> None:
    """Partial, sampled, area-missing, or unknown ranges fail review."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    review = state["release_communication"]["review"]
    review["reviewed_commits"] = RANGE[-2:]
    comm, items = _items(tool, state)
    assert items["notes"]["status"] == "invalid"
    assert "review omits 1 of 3 range commits" in comm["detail"] or any(
        "review omits 1 of 3" in error for error in comm["errors"])
    review["reviewed_commits"] = list(RANGE)
    review["sample"] = True
    assert _items(tool, state)[1]["notes"]["status"] == "invalid"
    review.pop("sample")
    review["areas"]["guides"] = {"status": "skipped"}
    comm, items = _items(tool, state)
    assert items["notes"]["status"] == "invalid"
    assert any("guides" in error for error in comm["errors"])
    review["areas"]["guides"] = {"status": "reviewed", "evidence": "guides"}
    monkeypatch.setattr(tool, "git_range_commits", lambda baseline, candidate: None)
    assert any("cannot enumerate" in e for e in _errors(tool, state))


def test_identical_body_shows_shared_digest(tmp_path, monkeypatch) -> None:
    """A body equal to the notes shows one shared digest."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    comm, _ = _items(tool, state)
    gh = comm["github_release"]
    assert gh["shared_body"] is True
    assert gh["body_sha256"] == comm["notes"]["sha256"]
    text = "\n".join(tool.render_communication_lines(comm))
    assert f"identical to release notes, shared sha256 `{gh['body_sha256']}`" in text
    assert "Datoviz v0.4.0rc4" in text and f"`{CAND}`" in text
    assert gh["asset_records"][0]["sha256"] in text


def test_separate_body_shows_both_bodies_and_diff(tmp_path, monkeypatch) -> None:
    """A separate body shows both texts and their diff."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch,
                                   body="# v0.4.0rc4\n\nShort GitHub body.\n")
    _approve_all(tool, state)
    comm, items = _items(tool, state)
    assert comm["status"] == "pass"
    gh = comm["github_release"]
    assert gh["shared_body"] is False
    assert "+Short GitHub body." in gh["body_diff"]
    text = "\n".join(tool.render_communication_lines(comm))
    assert "Short GitHub body." in text and "Added X relative to v0.4.0rc3." in text
    assert "```diff" in text
    # Editing only the separate body invalidates only the GitHub release approval.
    (tmp_path / "body.md").write_text("# v0.4.0rc4\n\nReworded body.\n", encoding="utf8")
    comm, items = _items(tool, state)
    assert items["github_release"]["status"] == "stale"
    assert items["notes"]["status"] == "approved"
    assert items["changelog"]["status"] == "approved"


def test_changed_editorial_identity_keeps_artifacts_valid(tmp_path, monkeypatch) -> None:
    """Wording edits stale approvals without staling frozen artifacts."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    wheel_record = dict(state["artifacts"][0])
    assert _items(tool, state)[0]["status"] == "pass"

    # Wording change in the shared notes/body: notes and GitHub approvals go stale.
    (tmp_path / "notes.md").write_text("# v0.4.0rc4\n\nAdded X and Y.\n", encoding="utf8")
    comm, items = _items(tool, state)
    assert comm["status"] == "fail"
    assert items["notes"]["status"] == "stale"
    assert items["github_release"]["status"] == "stale"
    assert items["changelog"]["status"] == "approved"
    try:
        _require_ready(tool, state)
    except RuntimeError as exc:
        assert "notes=stale" in str(exc)
    else:
        raise AssertionError("stale editorial approval must block publication")

    # Unchanged frozen artifacts remain valid; the notes drift is editorial, not artifact drift.
    monkeypatch.setattr(tool, "load_state", lambda version: state)
    monkeypatch.setattr(tool, "discover_evidence", lambda version: [])
    monkeypatch.setattr(
        tool, "conformance_campaign", lambda state, artifacts: {"status": "missing"}
    )
    analysis = tool.release_analysis(VERSION)
    assert analysis["changed_artifacts"] == []
    assert analysis["changed_editorial"] == ["notes.md"]
    rows = {row["id"]: row for row in tool.gate_rows(analysis)}
    assert rows["artifact_integrity"]["status"] == "pass"
    assert rows["release_communication"]["status"] == "fail"
    assert state["artifacts"][0] == wheel_record
    report = tool.render_report_text(analysis)
    assert report.index("## Release Communication") < report.index("## Identity")

    # Metadata changes (title, target, flags, changelog disposition) also stale approvals.
    _approve_all(tool, state)
    state["release_communication"]["github_release"]["title"] = "Datoviz 0.4 RC4"
    assert _items(tool, state)[1]["github_release"]["status"] == "stale"
    _approve_all(tool, state)
    state["release_communication"]["changelog"] = {
        "disposition": "not-applicable",
        "reason": "n/a",
    }
    assert _items(tool, state)[1]["changelog"]["status"] == "stale"


def test_changed_asset_hash_restales_only_github_release(tmp_path, monkeypatch) -> None:
    """A rebuilt asset stales only the GitHub release approval."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    # A rebuilt wheel with a re-recorded hash needs renewed GitHub release approval only.
    wheel = tmp_path / "datoviz-0.4.0rc4-linux.whl"
    wheel.write_bytes(b"rebuilt wheel payload")
    state["artifacts"][0] = tool.artifact_record(wheel, "wheel")
    _, items = _items(tool, state)
    assert items["github_release"]["status"] == "stale"
    assert items["notes"]["status"] == "approved"


def test_release_communication_cli_records_identity_bound_approvals(tmp_path, monkeypatch) -> None:
    """The CLI records approvals bound to exact identities."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    manifest = state.pop("release_communication")
    stored = {"state": state}
    monkeypatch.setattr(tool, "load_state", lambda version: stored["state"])
    monkeypatch.setattr(tool, "save_state", lambda version, new: stored.update(state=new))
    (tmp_path / "manifest.json").write_text(json.dumps(manifest), encoding="utf8")
    base = dict(version=VERSION, manifest=tmp_path / "manifest.json", item=None, status="approved",
                approver="", confirm="no", json=True)
    assert tool.release_communication(SimpleNamespace(**base, action="record")) == 1
    try:
        tool.release_communication(SimpleNamespace(**{**base, "item": "notes"}, action="approve"))
    except RuntimeError as exc:
        assert "--confirm yes" in str(exc)
    else:
        raise AssertionError("approval requires explicit confirmation")

    def shown(item):
        return _items(tool, stored["state"])[1][item]["identity"]

    for item in tool.COMMUNICATION_ITEMS:
        tool.release_communication(SimpleNamespace(
            **{**base, "item": item, "approver": "maintainer", "confirm": "yes",
               "identity": shown(item)},
            action="approve",
        ))
    comm = tool.communication_analysis(stored["state"], VERSION)
    assert comm["status"] == "pass"
    # Re-recording an edited manifest keeps approvals, which then fail their identity check.
    manifest["github_release"]["draft"] = False
    (tmp_path / "manifest.json").write_text(json.dumps(manifest), encoding="utf8")
    assert tool.release_communication(SimpleNamespace(**base, action="record")) == 1
    _, items = _items(tool, stored["state"])
    assert items["github_release"]["status"] == "stale"
    assert items["notes"]["status"] == "approved"
    # A damaged record is reported invalid and can be replaced by a fresh exact approval.
    stored["state"]["release_communication"]["approvals"]["notes"]["approver"] = "edited"
    assert _items(tool, stored["state"])[1]["notes"]["status"] == "invalid"
    for item in ("notes", "github_release"):
        tool.release_communication(SimpleNamespace(
            **{**base, "item": item, "approver": "maintainer", "confirm": "yes",
               "identity": shown(item)},
            action="approve",
        ))
    assert tool.communication_analysis(stored["state"], VERSION)["status"] == "pass"


def _expect_refusal(func, *args, match):
    try:
        func(*args)
    except RuntimeError as exc:
        assert match in str(exc), str(exc)
    else:
        raise AssertionError(f"expected refusal containing {match!r}")


def test_approval_actor_and_status_are_bound_to_identity(tmp_path, monkeypatch) -> None:
    """Edited approver or status fields do not verify."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    approvals = state["release_communication"]["approvals"]
    approvals["notes"]["approver"] = "someone-else"
    comm, items = _items(tool, state)
    assert items["notes"]["status"] == "invalid"
    assert comm["status"] == "fail"
    _approve_all(tool, state, status="held")
    assert _items(tool, state)[0]["status"] == "manual"
    approvals = state["release_communication"]["approvals"]
    approvals["changelog"]["status"] = "approved"
    assert _items(tool, state)[1]["changelog"]["status"] == "invalid"
    try:
        _require_ready(tool, state)
    except RuntimeError as exc:
        assert "notes=held" in str(exc)
    else:
        raise AssertionError("held approvals must block publication")


def test_review_range_cannot_be_narrowed_or_shortened(tmp_path, monkeypatch) -> None:
    """The reviewed range must start at the named baseline."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    review = state["release_communication"]["review"]
    # A recent-commit window that is internally complete still fails: wrong baseline commit.
    review["baseline_commit"] = RANGE[0]
    review["reviewed_commits"] = RANGE[1:]
    comm, items = _items(tool, state)
    assert items["notes"]["status"] == "invalid"
    assert any("v0.4.0rc3 resolves to" in error for error in comm["errors"])
    review["baseline_commit"] = BASE
    review["reviewed_commits"] = list(RANGE)
    review["baseline_ref"] = "v0.4.0rc2"
    assert any("comparison baseline" in e for e in _errors(tool, state))
    review["baseline_ref"] = "v0.4.0rc3"
    review["candidate_commit"] = "3333333"
    assert any("full commit SHA" in e for e in _errors(tool, state))
    review["candidate_commit"] = CAND
    review["reviewed_commits"] = [*RANGE, RANGE[0]]
    assert any("duplicate" in e for e in _errors(tool, state))
    review["reviewed_commits"] = list(reversed(RANGE))
    assert _errors(tool, state) == []


def test_target_version_and_source_mismatches_are_rejected(tmp_path, monkeypatch) -> None:
    """Target, tag, version, and source mismatches fail."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    state["commit"] = RANGE[1]
    assert any("frozen release source" in e for e in _errors(tool, state))
    state["commit"] = CAND
    manifest = state["release_communication"]
    manifest["github_release"]["target"] = RANGE[1]
    assert any("target must equal" in e for e in _errors(tool, state))
    manifest["github_release"]["target"] = CAND
    manifest["github_release"]["tag"] = "v0.4.0rc3"
    assert any("does not match release tag" in e for e in _errors(tool, state))
    manifest["github_release"]["tag"] = "v0.4.0rc4"
    manifest["github_release"]["prerelease"] = False
    assert any("prerelease flag" in e for e in _errors(tool, state))
    manifest["github_release"]["prerelease"] = True
    manifest["version"] = "0.4.0rc3"
    assert any("manifest version" in e for e in _errors(tool, state))
    manifest["version"] = VERSION
    manifest["candidate"] = "v0.4.0"
    assert any("manifest candidate" in e for e in _errors(tool, state))


def test_mutated_asset_bytes_invalidate_github_release(tmp_path, monkeypatch) -> None:
    """Asset bytes must still match their recorded hashes."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    (tmp_path / "datoviz-0.4.0rc4-linux.whl").write_bytes(b"tampered")
    comm, items = _items(tool, state)
    assert items["github_release"]["status"] == "invalid"
    assert items["notes"]["status"] == "approved"
    state["release_communication"]["github_release"]["assets"].append("unrecorded.whl")
    assert any("not a recorded release artifact" in e for e in _errors(tool, state))


def test_changed_changelog_section_must_exist_in_changelog(tmp_path, monkeypatch) -> None:
    """A proposed changelog section must be in CHANGELOG.md."""
    tool = _load_release_automation()
    (tmp_path / "section.md").write_text("## v0.4.0rc4\n\n- Added X.\n", encoding="utf8")
    (tmp_path / "changelog.diff").write_text("+## v0.4.0rc4\n+\n+- Added X.\n", encoding="utf8")
    state = _communication_fixture(tool, tmp_path, monkeypatch, changelog={
        "disposition": "changed", "section_path": "section.md", "diff_path": "changelog.diff"})
    assert any("not present in the candidate changelog" in e for e in _errors(tool, state))
    changelog = "# Changelog\n\n## v0.4.0rc4\n\n- Added X.\n"
    (tmp_path / "CHANGELOG.md").write_text(changelog, encoding="utf8")
    _approve_all(tool, state)
    comm, items = _items(tool, state)
    assert items["changelog"]["status"] == "approved"
    assert "+- Added X." in "\n".join(tool.render_communication_lines(comm))


def _publication_args(**extra):
    base = dict(version=VERSION, confirm="no", dry_run=True, allow_incomplete=False)
    return SimpleNamespace(**{**base, **extra})


def test_publication_entry_points_enforce_the_gate(tmp_path, monkeypatch) -> None:
    """Tag and PyPI publication refuse unapproved or stale text."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    for name in ("require_rehearsal_ready", "require_release_ready"):
        monkeypatch.setattr(tool, name, lambda version, allow_incomplete: {"state": state})
    commands = []
    monkeypatch.setattr(tool, "run_checked", lambda argv, dry_run: commands.append(argv) or 0)
    tag_args = _publication_args(allow_dirty=True, allow_existing=True, allow_commit_mismatch=True)
    pypi_args = _publication_args(dist_dir=None, allow_prerelease=True, skip_twine_check=True)
    _expect_refusal(tool.create_tag, tag_args, match="changelog=unapproved")
    _expect_refusal(tool.pypi, pypi_args, match="changelog=unapproved")
    _expect_refusal(tool.github_publish, _publication_args(), match="changelog=unapproved")
    _approve_all(tool, state)
    (tmp_path / "notes.md").write_text("# edited after approval\n", encoding="utf8")
    _expect_refusal(tool.create_tag, tag_args, match="notes=stale")
    _expect_refusal(tool.pypi, pypi_args, match="notes=stale")
    assert commands == []


def test_github_draft_refuses_unapproved_body_or_flag(tmp_path, monkeypatch) -> None:
    """Drafts refuse unapproved bodies and publication-only approvals."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    _patch_ready(monkeypatch, tool, "require_rehearsal_ready", state)
    monkeypatch.setattr(tool, "run_checked", lambda argv, dry_run: 0)
    (tmp_path / "other.md").write_text("Unreviewed body\n", encoding="utf8")
    args = _publication_args(allow_missing_tag=True, notes_file=Path("other.md"))
    _expect_refusal(tool.github_draft, args, match="differs from the approved GitHub release body")
    state["release_communication"]["github_release"]["draft"] = False
    _approve_all(tool, state)
    _expect_refusal(tool.github_draft, _publication_args(allow_missing_tag=True, notes_file=None),
                    match="draft=true")


def test_github_publish_requires_draft_built_from_current_approval(tmp_path, monkeypatch) -> None:
    """Publication requires a draft made from the current approval."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    drafted = tool.github_release_content(tool.communication_analysis(state, VERSION))
    state["publication"] = {
        "github_draft": {"status": "drafted", "communication_content": drafted}
    }
    _patch_ready(monkeypatch, tool, "require_release_ready", state)
    commands = []
    monkeypatch.setattr(tool, "run_checked", lambda argv, dry_run: commands.append(argv) or 0)
    # The draft=true approval authorizes drafting only, not publication.
    _expect_refusal(tool.github_publish, _publication_args(), match="draft=false")
    state["release_communication"]["github_release"]["draft"] = False
    _approve_all(tool, state)
    assert tool.github_publish(_publication_args()) == 0
    assert commands == [["gh", "release", "edit", "v0.4.0rc4", "--draft=false"]]
    # Re-approved new wording after the draft was made: the draft is out of date.
    (tmp_path / "notes.md").write_text("# v0.4.0rc4\n\nReworded.\n", encoding="utf8")
    _approve_all(tool, state)
    _expect_refusal(tool.github_publish, _publication_args(), match="rerun github-draft")
    assert len(commands) == 1


# Independent cross-review regressions (wave 4).


def _real_mutation_args(**extra):
    base = dict(version=VERSION, confirm="yes", dry_run=False, allow_incomplete=True)
    return SimpleNamespace(**{**base, **extra})


def _no_github(monkeypatch, tool, view=None):
    """Replace every GitHub/subprocess path with recorders; nothing leaves the process."""
    calls = []
    monkeypatch.setattr(tool, "command_exists", lambda name: f"/fake/{name}")
    monkeypatch.setattr(tool.subprocess, "call", lambda *a, **k: calls.append(a) or 1)
    monkeypatch.setattr(tool, "github_release_view", lambda tag: view, raising=False)
    commands = []
    monkeypatch.setattr(tool, "run_checked", lambda argv, dry_run: commands.append(argv) or 0)
    monkeypatch.setattr(tool, "update_publication_state", lambda *a, **k: None)
    return commands, calls


def test_allow_incomplete_cannot_waive_communication_in_real_mutations(tmp_path, monkeypatch):
    """--allow-incomplete waives evidence gaps, never exact-content approval, outside dry runs."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    for name in ("require_rehearsal_ready", "require_release_ready"):
        _patch_ready(monkeypatch, tool, name, state)
    commands, calls = _no_github(monkeypatch, tool)
    tag_args = _real_mutation_args(
        allow_dirty=True, allow_existing=True, allow_commit_mismatch=True)
    pypi_args = _real_mutation_args(dist_dir=None, allow_prerelease=True, skip_twine_check=True)
    draft_args = _real_mutation_args(allow_missing_tag=True, notes_file=None)
    for func, args in ((tool.create_tag, tag_args), (tool.pypi, pypi_args),
                       (tool.github_draft, draft_args),
                       (tool.github_publish, _real_mutation_args())):
        _expect_refusal(func, args, match="changelog=unapproved")
    assert commands == [] and calls == []
    # The dry-run conductor keeps its incomplete-state rehearsal.
    dry = _publication_args(allow_incomplete=True, allow_missing_tag=True, notes_file=None)
    assert tool.github_draft(dry) == 0


def test_review_baseline_must_be_the_previous_release(tmp_path, monkeypatch):
    """A self-reported recent baseline cannot shorten the previous-release-to-candidate range."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    refs = {**REFS, "v0.4.0rc4-late": RANGE[1]}
    monkeypatch.setattr(tool, "git_resolve_commit", lambda ref: refs.get(ref))
    manifest = state["release_communication"]
    manifest["baseline"] = "v0.4.0rc4-late"
    manifest["review"].update(baseline_ref="v0.4.0rc4-late", baseline_commit=RANGE[1],
                              reviewed_commits=[RANGE[2]])
    assert any("previous release" in e for e in _errors(tool, state))
    assert _items(tool, state)[1]["notes"]["status"] == "invalid"
    monkeypatch.setattr(tool, "git_previous_release_tag", lambda candidate, exclude: None)
    manifest["baseline"] = "v0.4.0rc3"
    manifest["review"].update(baseline_ref="v0.4.0rc3", baseline_commit=BASE,
                              reviewed_commits=list(RANGE))
    assert any("cannot determine the previous release" in e for e in _errors(tool, state))


def test_review_requires_a_frozen_release_source_commit(tmp_path, monkeypatch):
    """Without a frozen source commit the reviewed candidate is unbound."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    del state["commit"]
    assert any("has no frozen release source commit" in e for e in _errors(tool, state))


def test_approve_binds_the_identity_the_approver_reviewed(tmp_path, monkeypatch):
    """`approve` records only the exact identity the approver names, never newer content."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    stored = {"state": state}
    monkeypatch.setattr(tool, "load_state", lambda version: stored["state"])
    monkeypatch.setattr(tool, "save_state", lambda version, new: stored.update(state=new))
    shown = _items(tool, state)[1]["notes"]["identity"]
    base = dict(version=VERSION, manifest=None, item="notes", status="approved",
                approver="maintainer", confirm="yes", json=True)
    _expect_refusal(tool.release_communication,
                    SimpleNamespace(**base, identity="", action="approve"),
                    match="--identity is required")
    # The notes change after the approver reviewed `shown`.
    (tmp_path / "notes.md").write_text("# v0.4.0rc4\n\nSilently changed.\n", encoding="utf8")
    _expect_refusal(tool.release_communication,
                    SimpleNamespace(**base, identity=shown, action="approve"),
                    match="does not match the current exact content")
    assert "notes" not in stored["state"]["release_communication"]["approvals"]
    current = _items(tool, state)[1]["notes"]["identity"]
    tool.release_communication(SimpleNamespace(**base, identity=current, action="approve"))
    assert _items(tool, stored["state"])[1]["notes"]["status"] == "approved"
    # A hold needs no identity and never authorizes publication.
    tool.release_communication(SimpleNamespace(**{**base, "status": "held"}, identity="",
                                               action="approve"))
    assert _items(tool, stored["state"])[1]["notes"]["status"] == "held"


def test_create_tag_points_at_the_approved_target(tmp_path, monkeypatch):
    """A tag created away from the frozen commit still points at the approved target."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    _patch_ready(monkeypatch, tool, "require_release_ready", state)
    commands, _ = _no_github(monkeypatch, tool)
    monkeypatch.setattr(tool, "git_value", lambda args: "")
    args = _publication_args(allow_dirty=True, allow_existing=False, allow_commit_mismatch=True)
    assert tool.create_tag(args) == 0
    assert commands == [["git", "tag", "-a", "v0.4.0rc4", "-m", "v0.4.0rc4", CAND]]


def test_github_draft_refuses_published_or_foreign_asset_releases(tmp_path, monkeypatch):
    """An existing release must be a draft whose assets are all approved."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    _patch_ready(monkeypatch, tool, "require_rehearsal_ready", state)
    args = _real_mutation_args(allow_incomplete=False, allow_missing_tag=True, notes_file=None)
    wheel = "datoviz-0.4.0rc4-linux.whl"
    commands, _ = _no_github(monkeypatch, tool, view={"isDraft": False, "assets": []})
    _expect_refusal(tool.github_draft, args, match="already published")
    commands, _ = _no_github(monkeypatch, tool, view={
        "isDraft": True, "assets": [{"name": wheel}, {"name": "stale-unapproved.whl"}]})
    _expect_refusal(tool.github_draft, args, match="stale-unapproved.whl")
    assert commands == []
    view = {"isDraft": True, "assets": [{"name": wheel}]}
    commands, _ = _no_github(monkeypatch, tool, view=view)
    assert tool.github_draft(args) == 0
    assert commands[0][:4] == ["gh", "release", "edit", "v0.4.0rc4"]
    commands, _ = _no_github(monkeypatch, tool, view=None)
    assert tool.github_draft(args) == 0
    assert commands[0][:4] == ["gh", "release", "create", "v0.4.0rc4"]


def test_existing_tag_must_point_at_the_approved_target(tmp_path, monkeypatch):
    """An existing local tag on another commit cannot stand in for the approved target."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    for name in ("require_rehearsal_ready", "require_release_ready"):
        _patch_ready(monkeypatch, tool, name, state)
    commands, _ = _no_github(monkeypatch, tool)
    tag_refs = {"v0.4.0rc4": RANGE[1]}
    monkeypatch.setattr(tool, "git_resolve_commit", lambda ref: {**REFS, **tag_refs}.get(ref))
    monkeypatch.setattr(tool, "git_value", lambda args: "tagged" if "refs/tags/v0.4.0rc4" in args
                        else "")
    tag_args = _publication_args(allow_dirty=True, allow_existing=True, allow_commit_mismatch=True)
    _expect_refusal(tool.create_tag, tag_args, match="not the approved target")
    draft_args = _publication_args(allow_missing_tag=False, notes_file=None)
    _expect_refusal(tool.github_draft, draft_args, match="not the approved target")
    assert commands == []
    tag_refs["v0.4.0rc4"] = CAND
    assert tool.create_tag(tag_args) == 0
    assert tool.github_draft(draft_args) == 0


def _approved_release(tool, state):
    return tool.communication_analysis(state, VERSION)["github_release"]


def test_draft_uses_frozen_inputs_verified_from_one_read(tmp_path, monkeypatch):
    """Working files edited after verification cannot reach gh; edited inputs are refused."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    _approve_all(tool, state)
    _patch_ready(monkeypatch, tool, "require_rehearsal_ready", state)
    approved_body = (tmp_path / "notes.md").read_bytes()
    commands, _ = _no_github(monkeypatch, tool, view=None)
    seen = []

    def edit_working_files_then_run(argv, dry_run):
        # Simulate a concurrent edit between verification and the gh call.
        (tmp_path / "notes.md").write_text("# swapped after verification\n", encoding="utf8")
        (tmp_path / "datoviz-0.4.0rc4-linux.whl").write_bytes(b"swapped wheel")
        files = [Path(a) for a in argv if a.startswith("/") and Path(a).is_file()]
        seen.append([path.read_bytes() for path in files])
        return 0

    monkeypatch.setattr(tool, "run_checked", edit_working_files_then_run)
    args = _real_mutation_args(allow_incomplete=False, allow_missing_tag=True, notes_file=None)
    assert tool.github_draft(args) == 0
    assert seen[0] == [approved_body] and seen[1] == [b"frozen wheel payload"]
    # Inputs that no longer match the approval are refused before any gh mutation.
    (tmp_path / "datoviz-0.4.0rc4-linux.whl").write_bytes(b"frozen wheel payload")
    approved = _approved_release(tool, state)
    (tmp_path / "datoviz-0.4.0rc4-linux.whl").write_bytes(b"tampered")
    try:
        tool.FrozenGithubInputs((tmp_path / "notes.md", approved["body_sha256"]),
                                approved["asset_records"])
    except RuntimeError as exc:
        assert "differs from its approved sha256" in str(exc)
    else:
        raise AssertionError("tampered inputs must not be frozen")


def _publish_ready(tool, state, monkeypatch):
    state["release_communication"]["github_release"]["draft"] = False
    _approve_all(tool, state)
    comm = tool.communication_analysis(state, VERSION)
    state["publication"] = {"github_draft": {
        "status": "drafted", "communication_content": tool.github_release_content(comm)}}
    _patch_ready(monkeypatch, tool, "require_release_ready", state)
    approved = comm["github_release"]
    body = (tool.ROOT / "notes.md").read_text(encoding="utf8")
    # GitHub may return CRLF newlines and drop trailing whitespace; both are equivalent.
    return {
        "isDraft": True, "tagName": "v0.4.0rc4", "name": approved["title"],
        "isPrerelease": True, "targetCommitish": CAND,
        "body": body.rstrip().replace("\n", "\r\n"),
        "assets": [{"name": a["name"], "size": a["bytes"], "digest": f"sha256:{a['sha256']}"}
                   for a in approved["asset_records"]],
    }


def test_publish_compares_the_live_draft_with_the_approval(tmp_path, monkeypatch):
    """github-publish re-reads the remote draft and refuses any divergence."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    remote = _publish_ready(tool, state, monkeypatch)
    args = _real_mutation_args(allow_incomplete=False)
    mutations = {
        "isDraft": False, "tagName": "v0.4.0rc3", "name": "Other title", "isPrerelease": False,
        "targetCommitish": RANGE[1], "body": "Edited on GitHub after drafting",
        "assets": remote["assets"] + [{"name": "extra.whl", "size": 1}],
    }
    for key, value in mutations.items():
        commands, _ = _no_github(monkeypatch, tool, view={**remote, key: value})
        _expect_refusal(tool.github_publish, args, match="live GitHub draft differs")
        assert commands == [], key
    for asset_change in ({"size": 3}, {"digest": "sha256:" + "f" * 64}):
        assets = [{**remote["assets"][0], **asset_change}]
        commands, _ = _no_github(monkeypatch, tool, view={**remote, "assets": assets})
        _expect_refusal(tool.github_publish, args, match="live GitHub draft differs")
    commands, _ = _no_github(monkeypatch, tool, view=None)
    _expect_refusal(tool.github_publish, args, match="no GitHub release exists")
    # A branch-name target is accepted only when the local tag pins the approved commit.
    tags = {"v0.4.0rc4": RANGE[1]}
    monkeypatch.setattr(tool, "git_resolve_commit", lambda ref: {**REFS, **tags}.get(ref))
    commands, _ = _no_github(monkeypatch, tool, view={**remote, "targetCommitish": "main"})
    _expect_refusal(tool.github_publish, args, match="not pinned by a local tag")
    tags["v0.4.0rc4"] = CAND
    commands, _ = _no_github(monkeypatch, tool, view={**remote, "targetCommitish": "main"})
    assert tool.github_publish(args) == 0
    commands, _ = _no_github(monkeypatch, tool, view=remote)
    assert tool.github_publish(args) == 0
    assert commands == [["gh", "release", "edit", "v0.4.0rc4", "--draft=false"]]


def test_published_status_requires_publication_evidence(tmp_path, monkeypatch):
    """`published` cannot be granted by approval; only a github-publish record supplies it."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    stored = {"state": state}
    monkeypatch.setattr(tool, "load_state", lambda version: stored["state"])
    monkeypatch.setattr(tool, "save_state", lambda version, new: stored.update(state=new))
    identity = _items(tool, state)[1]["notes"]["identity"]
    base = dict(version=VERSION, manifest=None, item="notes", status="published",
                approver="maintainer", confirm="yes", json=True, identity=identity)
    _expect_refusal(tool.release_communication, SimpleNamespace(**base, action="approve"),
                    match="needs github-publish evidence")
    # A hand-written published record is not honored either.
    _approve_all(tool, state, status="published")
    comm, items = _items(tool, state)
    assert {i: items[i]["status"] for i in items} == dict.fromkeys(items, "invalid")
    _expect_refusal(_require_ready, tool, state, match="notes=invalid")
    # Evidence from an actual github-publish run for this exact identity makes it valid.
    state["publication"] = {"github_release": {
        "status": "published", "communication_identities": {
            item: entry["identity"] for item, entry in items.items()}}}
    assert _items(tool, state)[0]["status"] == "pass"
    state["release_communication"]["approvals"].pop("notes")
    tool.release_communication(SimpleNamespace(**base, action="approve"))
    assert _items(tool, stored["state"])[1]["notes"]["status"] == "published"
    # Evidence for other content does not carry over to edited text.
    (tmp_path / "notes.md").write_text("# v0.4.0rc4\n\nReworded.\n", encoding="utf8")
    assert _items(tool, stored["state"])[1]["notes"]["status"] == "stale"


def test_publish_records_identities_as_publication_evidence(tmp_path, monkeypatch):
    """A successful github-publish records the exact item identities it published."""
    tool = _load_release_automation()
    state = _communication_fixture(tool, tmp_path, monkeypatch)
    remote = _publish_ready(tool, state, monkeypatch)
    _no_github(monkeypatch, tool, view=remote)
    recorded = {}
    monkeypatch.setattr(tool, "update_publication_state",
                        lambda version, key, data: recorded.update({key: data}))
    assert tool.github_publish(_real_mutation_args(allow_incomplete=False)) == 0
    identities = {i["id"]: i["identity"] for i in _items(tool, state)[0]["items"]}
    assert recorded["github_release"]["communication_identities"] == identities
