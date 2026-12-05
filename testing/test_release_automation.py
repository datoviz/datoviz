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
    """A draft for an RC must retain GitHub's prerelease classification."""
    release_automation = _load_release_automation()
    monkeypatch.setattr(release_automation, "ROOT", tmp_path)
    (tmp_path / "notes.md").write_text("RC notes\n", encoding="utf8")
    (tmp_path / "candidate.whl").write_bytes(b"wheel")
    state = {
        "tag": "v0.4.0rc2",
        "artifacts": [
            {"kind": "release-notes", "path": "notes.md"},
            {"kind": "wheel", "path": "candidate.whl"},
        ],
    }
    monkeypatch.setattr(
        release_automation,
        "require_rehearsal_ready",
        lambda version, allow_incomplete: {"state": state},
    )
    commands = []
    monkeypatch.setattr(
        release_automation,
        "run_checked",
        lambda argv, dry_run: commands.append(argv) or 0,
    )

    result = release_automation.github_draft(
        SimpleNamespace(
            version="0.4.0rc2",
            confirm="no",
            dry_run=True,
            allow_incomplete=False,
            allow_missing_tag=True,
            notes_file=None,
        )
    )

    assert result == 0
    assert commands[0][:4] == ["gh", "release", "create", "v0.4.0rc2"]
    assert "--prerelease" in commands[0]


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
