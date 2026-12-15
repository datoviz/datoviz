#!/usr/bin/env python3
"""Local Datoviz release-candidate planning, state, and reports."""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import platform
import re
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import time
from pathlib import Path
from typing import Any

try:
    import tomllib
except ModuleNotFoundError:  # pragma: no cover - Python 3.10 fallback.
    import tomli as tomllib  # type: ignore[no-redef]


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
STATE_SCHEMA = "datoviz.release-state.v1"
CONFORMANCE_REPORT_SCHEMA = "datoviz.release-conformance-report.v1"
DEFAULT_DIST_DIR = ROOT / "dist"

PREFLIGHT_PROFILES: dict[str, list[list[str]]] = {
    "none": [],
    "light": [
        ["git", "diff", "--check"],
        ["just", "wheel-matrix"],
        ["just", "check-example-manifests"],
        ["just", "docs-api-check"],
    ],
    "rc1": [
        ["git", "diff", "--check"],
        ["just", "build"],
        ["just", "test"],
        ["just", "spec-check"],
        ["just", "ctypes"],
        ["just", "wheel-matrix"],
        ["just", "check-example-manifests"],
        ["just", "docs-api-check"],
    ],
}

APPROVAL_GATES = [
    {
        "id": "version_identity",
        "description": "Package, citation, C runtime, tag, notes, and artifacts agree.",
        "status": "manual",
    },
    {
        "id": "machine_validation",
        "description": "Required physical-machine validation evidence is present.",
        "status": "missing",
    },
    {
        "id": "release_notes_review",
        "description": "Maintainer reviewed release notes and known issues.",
        "status": "manual",
    },
    {
        "id": "testpypi_rehearsal",
        "description": "Candidate artifacts uploaded to TestPyPI and installed from there.",
        "status": "missing",
    },
    {
        "id": "publication_approval",
        "description": "Maintainer explicitly approved tag/upload/publish actions.",
        "status": "manual",
    },
]

MACHINE_CLASSES = [
    {
        "class": "macos-arm64",
        "required_for_rc": True,
        "profiles": ["rc", "manual"],
        "proof": "arm64 wheel install, offscreen render, live app smoke, optional Qt/PyQt",
    },
    {
        "class": "macos-x86_64",
        "required_for_rc": "if-available",
        "profiles": ["rc"],
        "proof": "x86_64 wheel install, native dependency inventory, import/render smoke",
    },
    {
        "class": "linux-x86_64-vulkan",
        "required_for_rc": True,
        "profiles": ["rc", "full"],
        "proof": "manylinux wheel install, Vulkan validation, C/Python examples",
    },
    {
        "class": "linux-aarch64",
        "required_for_rc": "artifact-required",
        "profiles": ["quick"],
        "proof": "wheel inventory and native execution when a host exists",
    },
    {
        "class": "windows-amd64",
        "required_for_rc": True,
        "profiles": ["rc"],
        "proof": "wheel install, datoviz.raw, CMake consumer, Python smoke",
    },
    {
        "class": "windows-arm64",
        "required_for_rc": "artifact-required",
        "profiles": ["quick"],
        "proof": "wheel inventory and native execution when a host exists",
    },
]

MACHINE_REQUIREMENT_OVERRIDES: dict[str, dict[str, dict[str, Any]]] = {
    "0.4.0rc2": {
        "linux-x86_64-vulkan": {
            "required_for_rc": "excluded-unavailable",
            "exception": (
                "No physical Linux host is available for RC2; require fresh hosted Linux "
                "build, wheel, install, Vulkan, and Xvfb window evidence instead."
            ),
        },
        "windows-amd64": {
            "required_for_rc": "excluded-unavailable",
            "exception": (
                "No physical Windows host is available for RC2; require fresh hosted Windows "
                "AMD64 and ARM64 build, wheel, install, shaderc, and consumer evidence instead."
            ),
        },
    }
}

VALIDATION_PROFILES: dict[str, dict[str, Any]] = {
    "quick": {
        "description": "Wheel inventory plus installed import and CLI smoke.",
        "commands": [
            {"kind": "wheel-inspect", "args": []},
            {
                "kind": "wheel-check",
                "args": ["--release-build", "--qt-probe", "optional"],
            },
        ],
    },
    "rc": {
        "description": (
            "Required installed wheel smoke with CMake consumer, examples, and optional Qt probe."
        ),
        "commands": [
            {"kind": "wheel-inspect", "args": ["--native-deps"]},
            {
                "kind": "wheel-check",
                "args": [
                    "--release-build",
                    "--cmake-consumer",
                    "--examples",
                    "basic",
                    "--qt-probe",
                    "optional",
                ],
            },
        ],
    },
    "full": {
        "description": "Installed wheel smoke with CMake, shaderc, render, and optional Qt probe.",
        "commands": [
            {"kind": "wheel-inspect", "args": ["--native-deps"]},
            {
                "kind": "wheel-check",
                "args": [
                    "--release-build",
                    "--shaderc",
                    "--cmake-consumer",
                    "--examples",
                    "render",
                    "--render",
                    "--qt-probe",
                    "optional",
                ],
            },
        ],
    },
}


def utc_now() -> str:
    return (
        dt.datetime.now(dt.timezone.utc)
        .replace(microsecond=0)
        .isoformat()
        .replace("+00:00", "Z")
    )


def relpath(path: Path) -> str:
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return os.fspath(path)


def state_dir(version: str) -> Path:
    return ROOT / "build" / "release" / version


def state_path(version: str) -> Path:
    return state_dir(version) / "release-state.json"


def run_text(args: list[str], *, check: bool = False) -> str:
    result = subprocess.run(args, cwd=ROOT, text=True, capture_output=True, check=False)
    if check and result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or result.stdout.strip())
    return result.stdout.strip()


def git_value(args: list[str]) -> str:
    try:
        return run_text(["git", *args], check=True)
    except Exception:
        return ""


def read_pyproject_version() -> str:
    with (ROOT / "pyproject.toml").open("rb") as f:
        data = tomllib.load(f)
    return str(data.get("project", {}).get("version", ""))


def read_citation_version() -> str:
    path = ROOT / "CITATION.cff"
    if not path.is_file():
        return ""
    for line in path.read_text(encoding="utf8").splitlines():
        if line.startswith("version:"):
            return line.split(":", 1)[1].strip()
    return ""


def read_c_header_version() -> str:
    path = ROOT / "include" / "datoviz" / "common" / "version.h"
    if not path.is_file():
        return ""
    macros: dict[str, str] = {}
    for line in path.read_text(encoding="utf8").splitlines():
        match = re.match(r"#define\s+(DVZ_VERSION_(?:MAJOR|MINOR|PATCH|DEVEL))\s+(.+)", line)
        if match:
            macros[match.group(1)] = match.group(2).strip()
    major = macros.get("DVZ_VERSION_MAJOR")
    minor = macros.get("DVZ_VERSION_MINOR")
    patch = macros.get("DVZ_VERSION_PATCH")
    devel = macros.get("DVZ_VERSION_DEVEL", "")
    if not (major and minor and patch):
        return ""
    return f"{major}.{minor}.{patch}{devel}"


def collect_identity(version: str) -> dict[str, Any]:
    identity = {
        "requested": version,
        "tag": f"v{version}",
        "pyproject": read_pyproject_version(),
        "citation": read_citation_version(),
        "c_header": read_c_header_version(),
    }
    mismatches = []
    for key in ("pyproject", "citation"):
        if identity[key] and identity[key] != version:
            mismatches.append(f"{key}={identity[key]} differs from requested {version}")
    if identity["c_header"] and identity["c_header"] != version:
        mismatches.append(f"c_header={identity['c_header']} differs from requested {version}")
    identity["status"] = "pass" if not mismatches else "manual"
    identity["mismatches"] = mismatches
    return identity


def file_checksums(path: Path) -> dict[str, Any]:
    sha256 = hashlib.sha256()
    sha512 = hashlib.sha512()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            sha256.update(chunk)
            sha512.update(chunk)
    return {
        "bytes": path.stat().st_size,
        "sha256": sha256.hexdigest(),
        "sha512": sha512.hexdigest(),
    }


def artifact_record(path: Path, kind: str, *, validated: bool = False) -> dict[str, Any]:
    record = {
        "kind": kind,
        "path": relpath(path),
        "name": path.name,
        "validated": validated,
    }
    record.update(file_checksums(path))
    return record


def command_exists(name: str) -> str | None:
    found = shutil.which(name)
    return found if found else None


def command_output(args: list[str], *, timeout: int = 10) -> dict[str, Any]:
    try:
        result = subprocess.run(
            args,
            cwd=ROOT,
            text=True,
            capture_output=True,
            check=False,
            timeout=timeout,
        )
    except FileNotFoundError:
        return {"argv": args, "status": "missing"}
    except subprocess.TimeoutExpired as exc:
        return {
            "argv": args,
            "status": "timeout",
            "stdout": exc.stdout or "",
            "stderr": exc.stderr or "",
        }
    return {
        "argv": args,
        "status": "pass" if result.returncode == 0 else "fail",
        "returncode": result.returncode,
        "stdout": result.stdout.strip(),
        "stderr": result.stderr.strip(),
    }


def environment_metadata(version: str, machine_id: str, wheel: Path | None) -> dict[str, Any]:
    return {
        "schema": "datoviz.release-environment.v1",
        "version": version,
        "machine_id": machine_id,
        "created_at_utc": utc_now(),
        "hostname": socket.gethostname(),
        "platform": {
            "system": platform.system(),
            "release": platform.release(),
            "version": platform.version(),
            "machine": platform.machine(),
            "processor": platform.processor(),
            "platform": platform.platform(),
        },
        "python": {
            "version": platform.python_version(),
            "implementation": platform.python_implementation(),
            "executable": sys.executable,
        },
        "git": {
            "commit": git_value(["rev-parse", "HEAD"]),
            "branch": git_value(["branch", "--show-current"]),
            "dirty": bool(git_value(["status", "--porcelain"])),
        },
        "commands": {
            "cmake": command_exists("cmake"),
            "ninja": command_exists("ninja"),
            "vulkaninfo": command_exists("vulkaninfo"),
            "glslangValidator": command_exists("glslangValidator"),
        },
        "vulkaninfo": command_output(["vulkaninfo", "--summary"], timeout=15)
        if command_exists("vulkaninfo")
        else {"status": "missing"},
        "environment": {
            key: os.environ.get(key, "")
            for key in (
                "VULKAN_SDK",
                "VK_ICD_FILENAMES",
                "VK_LAYER_PATH",
                "DYLD_FALLBACK_LIBRARY_PATH",
                "LD_LIBRARY_PATH",
                "PATH",
            )
        },
        "wheel": artifact_record(wheel, "wheel") if wheel and wheel.is_file() else None,
    }


def run_command(
    argv: list[str],
    *,
    log_dir: Path,
    index: int,
    dry_run: bool,
) -> dict[str, Any]:
    label = re.sub(r"[^A-Za-z0-9_.-]+", "_", "_".join(argv[:3])).strip("_") or "command"
    log_path = log_dir / f"{index:02d}_{label}.log"
    record: dict[str, Any] = {
        "argv": argv,
        "started_at_utc": utc_now(),
        "log": relpath(log_path),
        "dry_run": dry_run,
    }
    print("+ " + " ".join(argv), flush=True)
    if dry_run:
        record.update({"returncode": None, "status": "dry-run", "duration_seconds": 0.0})
        return record

    start = time.monotonic()
    result = subprocess.run(argv, cwd=ROOT, text=True, capture_output=True, check=False)
    duration = time.monotonic() - start
    diagnostics = scan_output_diagnostics(result.stdout, result.stderr)
    log_path.write_text(
        "COMMAND: " + " ".join(argv) + "\n\n"
        + "STDOUT:\n"
        + result.stdout
        + "\nSTDERR:\n"
        + result.stderr,
        encoding="utf8",
    )
    record.update(
        {
            "finished_at_utc": utc_now(),
            "returncode": result.returncode,
            "status": "pass" if result.returncode == 0 else "fail",
            "duration_seconds": round(duration, 3),
        }
    )
    if diagnostics:
        warning_count = len([item for item in diagnostics if item["severity"] == "warning"])
        error_count = len([item for item in diagnostics if item["severity"] == "error"])
        record["diagnostics"] = diagnostics
        record["diagnostic_counts"] = {"warning": warning_count, "error": error_count}
    if result.returncode != 0:
        print(f"failed: {' '.join(argv)}", file=sys.stderr)
    return record


_DVZ_LOG_RE = re.compile(r"\bT\d+\s+([EWF])\s+\S")
_ERROR_DIAGNOSTICS = [
    ("python-traceback", re.compile(r"Traceback \(most recent call last\):")),
    ("crash", re.compile(r"\b(?:Segmentation fault|Abort trap|Bus error)\b", re.IGNORECASE)),
    ("asan", re.compile(r"\b(?:AddressSanitizer|UndefinedBehaviorSanitizer|LeakSanitizer)\b")),
    ("vulkan-validation-error", re.compile(r"\b(?:Validation Error|VUID-[A-Za-z0-9_-]+)\b")),
    ("vulkan-error-result", re.compile(r"\bERROR_[A-Z0-9_]+\b")),
]


def scan_output_diagnostics(stdout: str, stderr: str, *, limit: int = 50) -> list[dict[str, Any]]:
    diagnostics: list[dict[str, Any]] = []
    combined = stdout + "\n" + stderr
    optional_qt_probe_expected = "optional Qt probe failed as expected" in combined

    def append(
        *, severity: str, source: str, pattern: str, stream: str, line_number: int, text: str
    ) -> None:
        if len(diagnostics) >= limit:
            return
        diagnostics.append(
            {
                "severity": severity,
                "source": source,
                "pattern": pattern,
                "stream": stream,
                "line": line_number,
                "text": text[:500],
            }
        )

    for stream, text in (("stdout", stdout), ("stderr", stderr)):
        for line_number, line in enumerate(text.splitlines(), start=1):
            stripped = line.strip()
            if not stripped:
                continue
            if optional_qt_probe_expected and (
                "Traceback (most recent call last):" in stripped
                or "No module named 'PyQt6'" in stripped
                or "datoviz.qt requires PyQt6" in stripped
            ):
                continue

            dvz_match = _DVZ_LOG_RE.search(stripped)
            if dvz_match:
                level = dvz_match.group(1)
                append(
                    severity="warning" if level == "W" else "error",
                    source="datoviz-log",
                    pattern=f"datoviz-{level}",
                    stream=stream,
                    line_number=line_number,
                    text=stripped,
                )
                continue

            for name, pattern in _ERROR_DIAGNOSTICS:
                if pattern.search(stripped):
                    append(
                        severity="error",
                        source="process-output",
                        pattern=name,
                        stream=stream,
                        line_number=line_number,
                        text=stripped,
                    )
                    break

    return diagnostics


def validation_command(entry: dict[str, Any], wheel: Path, work_dir: Path | None) -> list[str]:
    kind = entry["kind"]
    args = list(entry.get("args", []))
    if kind == "wheel-inspect":
        return [
            sys.executable,
            "tools/release_wheels/inspect_wheel.py",
            "--wheel",
            os.fspath(wheel),
            *args,
        ]
    if kind == "wheel-check":
        cmd = [
            sys.executable,
            "tools/release_wheels/check_wheel.py",
            "--wheel",
            os.fspath(wheel),
            *args,
        ]
        if work_dir is not None:
            cmd.extend(["--work-dir", os.fspath(work_dir)])
        return cmd
    raise ValueError(f"unknown validation command kind: {kind}")


def load_state(version: str) -> dict[str, Any]:
    path = state_path(version)
    if not path.is_file():
        raise FileNotFoundError(f"release state not found: {relpath(path)}")
    return json.loads(path.read_text(encoding="utf8"))


def save_state(version: str, state: dict[str, Any]) -> None:
    path = state_path(version)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(state, indent=2, sort_keys=True) + "\n", encoding="utf8")


def state_or_new(version: str) -> dict[str, Any]:
    path = state_path(version)
    if path.is_file():
        return load_state(version)
    return {
        "schema": STATE_SCHEMA,
        "version": version,
        "tag": f"v{version}",
        "created_at_utc": utc_now(),
        "commit": git_value(["rev-parse", "HEAD"]),
        "branch": git_value(["branch", "--show-current"]),
        "identity": collect_identity(version),
        "profile": "validation-pack",
        "commands": [],
        "artifacts": [],
        "evidence": [],
        "gates": APPROVAL_GATES,
        "status": "pack-only",
    }


def discover_wheels(dist_dir: Path) -> list[dict[str, Any]]:
    if not dist_dir.is_absolute():
        dist_dir = ROOT / dist_dir
    records = []
    for wheel in sorted(dist_dir.glob("datoviz-*.whl")):
        records.append(artifact_record(wheel, "wheel"))
    return records


def discover_release_notes(version: str) -> list[dict[str, Any]]:
    candidates = [
        ROOT / "docs" / "releases" / f"v{version}.md",
        ROOT / "docs" / "releases" / f"{version}.md",
    ]
    return [artifact_record(path, "release-notes") for path in candidates if path.is_file()]


def discover_evidence(version: str) -> list[dict[str, Any]]:
    evidence_root = state_dir(version) / "evidence"
    if not evidence_root.is_dir():
        return []
    records = []
    for path in sorted(evidence_root.glob("*/evidence.json")):
        try:
            evidence = json.loads(path.read_text(encoding="utf8"))
        except json.JSONDecodeError:
            evidence = {"status": "fail", "error": "invalid JSON"}
        records.append({"path": relpath(path), **evidence})
    return records


def find_evidence_dirs(path: Path) -> list[Path]:
    if path.is_file():
        return []
    if (path / "evidence.json").is_file():
        return [path]
    evidence_root = path / "evidence"
    if evidence_root.is_dir():
        return sorted(parent for parent in evidence_root.iterdir() if (parent / "evidence.json").is_file())
    return sorted(parent for parent in path.rglob("*") if parent.is_dir() and (parent / "evidence.json").is_file())


def read_evidence_dir(path: Path) -> dict[str, Any]:
    evidence_path = path / "evidence.json"
    if not evidence_path.is_file():
        raise FileNotFoundError(f"missing evidence.json in {path}")
    try:
        evidence = json.loads(evidence_path.read_text(encoding="utf8"))
    except json.JSONDecodeError as exc:
        raise ValueError(f"invalid evidence JSON: {evidence_path}") from exc
    if not isinstance(evidence, dict):
        raise ValueError(f"evidence JSON must be an object: {evidence_path}")
    return evidence


def validate_evidence_for_ingest(
    evidence: dict[str, Any], version: str, *, force: bool = False
) -> tuple[str, str]:
    schema = evidence.get("schema")
    if schema != "datoviz.release-evidence.v1" and not force:
        raise ValueError(f"unsupported evidence schema {schema!r}")
    evidence_version = str(evidence.get("version", ""))
    if evidence_version != version and not force:
        raise ValueError(f"evidence version {evidence_version!r} does not match {version!r}")
    machine_id = str(evidence.get("machine_id", "")).strip()
    if not machine_id:
        raise ValueError("evidence is missing machine_id")
    profile = str(evidence.get("profile", "")).strip()
    if not profile:
        raise ValueError(f"evidence for {machine_id} is missing profile")
    return machine_id, profile


def copy_evidence_dir(src: Path, dst: Path, *, replace: bool = False) -> None:
    if dst.exists():
        if not replace:
            raise FileExistsError(f"evidence already exists: {relpath(dst)}")
        shutil.rmtree(dst)
    shutil.copytree(src, dst)


def safe_extract_tar(archive: Path, dst: Path) -> None:
    dst_resolved = dst.resolve()
    with tarfile.open(archive) as tar:
        for member in tar.getmembers():
            target = (dst / member.name).resolve()
            if not target.is_relative_to(dst_resolved):
                raise ValueError(f"unsafe tar member path: {member.name}")
        try:
            tar.extractall(dst, filter="data")
        except TypeError:  # pragma: no cover - Python versions before tar filters.
            tar.extractall(dst)


def class_from_environment(environment: dict[str, Any]) -> str:
    platform_info = environment.get("platform") or {}
    system = str(platform_info.get("system", "")).lower()
    machine = str(platform_info.get("machine", "")).lower()
    vulkan = environment.get("vulkaninfo") or {}
    vulkan_ready = vulkan.get("status") == "pass"

    if system == "darwin":
        if machine in {"arm64", "aarch64"}:
            return "macos-arm64"
        if machine in {"x86_64", "amd64"}:
            return "macos-x86_64"
        return "macos-unknown"
    if system == "linux":
        if machine in {"x86_64", "amd64"}:
            return "linux-x86_64-vulkan" if vulkan_ready else "linux-x86_64"
        if machine in {"aarch64", "arm64"}:
            return "linux-aarch64"
        return "linux-unknown"
    if system == "windows":
        if machine in {"amd64", "x86_64"}:
            return "windows-amd64"
        if machine in {"arm64", "aarch64"}:
            return "windows-arm64"
        return "windows-unknown"
    return "unknown"


def evidence_class(item: dict[str, Any]) -> str:
    env_ref = item.get("environment")
    if isinstance(env_ref, str):
        env_path = ROOT / env_ref
        if env_path.is_file():
            try:
                return class_from_environment(json.loads(env_path.read_text(encoding="utf8")))
            except (json.JSONDecodeError, OSError):
                pass
    machine = str(item.get("machine_id", "")).lower()
    for machine_class in MACHINE_CLASSES:
        class_name = str(machine_class["class"])
        if class_name in machine:
            return class_name
    return "unknown"


def machine_classes(version: str) -> list[dict[str, Any]]:
    """Return physical-machine requirements, including exact-candidate exceptions."""
    overrides = MACHINE_REQUIREMENT_OVERRIDES.get(version, {})
    return [{**machine, **overrides.get(str(machine["class"]), {})} for machine in MACHINE_CLASSES]


def machine_matrix(evidence: list[dict[str, Any]], version: str = "") -> list[dict[str, Any]]:
    rows = []
    evidence_by_class: dict[str, list[dict[str, Any]]] = {}
    for item in evidence:
        evidence_by_class.setdefault(evidence_class(item), []).append(item)

    for machine in machine_classes(version):
        class_name = str(machine["class"])
        items = evidence_by_class.get(class_name, [])
        passing = [item for item in items if item.get("status") == "pass"]
        failing = [item for item in items if item.get("status") == "fail"]
        if passing:
            status = "pass"
        elif failing:
            status = "fail"
        elif machine["required_for_rc"] is True:
            status = "missing"
        elif machine["required_for_rc"] == "excluded-unavailable":
            status = "excluded-unavailable"
        else:
            status = "optional-missing"
        rows.append(
            {
                "class": class_name,
                "required_for_rc": machine["required_for_rc"],
                "status": status,
                "profiles": sorted({str(item.get("profile", "")) for item in items if item.get("profile")}),
                "machines": sorted({str(item.get("machine_id", "")) for item in items if item.get("machine_id")}),
                "proof": machine["proof"],
                "exception": machine.get("exception", ""),
            }
        )
    return rows


def release_analysis(version: str) -> dict[str, Any]:
    state = load_state(version)
    artifacts = state.get("artifacts", [])
    commands = state.get("commands", [])
    evidence = discover_evidence(version) or state.get("evidence", [])
    failed_evidence = [item for item in evidence if item.get("status") == "fail"]
    matrix = machine_matrix(evidence, version)
    missing_required = [
        row for row in matrix if row["required_for_rc"] is True and row["status"] == "missing"
    ]
    campaign = conformance_campaign(state, artifacts)
    if campaign.get("status") == "pass":
        missing_required = []

    changed = []
    changed_editorial = []
    missing = []
    version_mismatch = []
    for artifact in artifacts:
        path_text = artifact.get("path", "")
        path = ROOT / path_text
        if not path.is_file():
            missing.append(path_text)
            continue
        if artifact.get("kind") in {"wheel", "source-bundle"} and version not in artifact.get("name", ""):
            version_mismatch.append(path_text)
        current = file_checksums(path)
        if current.get("sha256") != artifact.get("sha256"):
            # Editorial text is governed by identity-bound communication approvals, not
            # by frozen artifact integrity; a wording change must not stale wheels.
            if artifact.get("kind") in EDITORIAL_ARTIFACT_KINDS:
                changed_editorial.append(path_text)
            else:
                changed.append(path_text)

    return {
        "version": version,
        "state": state,
        "artifacts": artifacts,
        "commands": commands,
        "evidence": evidence,
        "failed_evidence": failed_evidence,
        "matrix": matrix,
        "conformance_campaign": campaign,
        "missing_required": missing_required,
        "missing_artifacts": missing,
        "changed_artifacts": changed,
        "changed_editorial": changed_editorial,
        "version_mismatch_artifacts": version_mismatch,
        "communication": communication_analysis(state, version),
    }


def artifact_kinds(artifacts: list[dict[str, Any]], kind: str) -> list[dict[str, Any]]:
    return [artifact for artifact in artifacts if artifact.get("kind") == kind]


def conformance_campaign(
    state: dict[str, Any], artifacts: list[dict[str, Any]]
) -> dict[str, Any]:
    """Validate an accepted cross-platform conformance report against candidate wheels."""
    from tools.datoviz_build_backend.runtime_audit import runtime_audit_identity
    reports = artifact_kinds(artifacts, "conformance-report")
    if not reports:
        return {"status": "missing", "detail": "no conformance campaign report recorded"}
    report_path = ROOT / str(reports[-1].get("path", ""))
    try:
        report = json.loads(report_path.read_text(encoding="utf8"))
    except (OSError, json.JSONDecodeError) as exc:
        return {"status": "fail", "detail": f"unable to read conformance report: {exc}"}

    failures = []
    if report.get("runtime_auditor_sha256") != runtime_audit_identity():
        failures.append("runtime audit code changed or was not recorded; rerun the campaign")
    if report.get("schema") != CONFORMANCE_REPORT_SCHEMA:
        failures.append(f"unexpected schema {report.get('schema')!r}")
    if report.get("status") != "pass":
        failures.append(f"campaign status is {report.get('status')!r}")
    failed_gates = [
        str(key) for key, value in (report.get("gates") or {}).items() if value != "pass"
    ]
    if failed_gates:
        failures.append("non-passing gates: " + ", ".join(sorted(failed_gates)))
    if report.get("missing_machines"):
        failures.append("required machines are missing")
    for gate in ("wheel_runtime_relocation", "wheel_validation_policy"):
        if report.get("gates", {}).get(gate) != "pass":
            failures.append(f"required artifact policy gate is not passing: {gate}")

    expected_wheels = {
        (str(item.get("name", "")), str(item.get("sha256", "")))
        for item in artifact_kinds(artifacts, "wheel")
    }
    reported_wheels = {
        (
            str((item.get("artifact_checksums") or {}).get("wheel", {}).get("name", "")),
            str((item.get("artifact_checksums") or {}).get("wheel", {}).get("sha256", "")),
        )
        for item in report.get("evidence", [])
    }
    if expected_wheels != reported_wheels:
        failures.append("campaign wheel names or checksums differ from candidate artifacts")

    campaign = report.get("campaign") or {}
    artifact_commit = str(campaign.get("artifact_commit", ""))
    release_commit = str(state.get("commit", ""))
    if not artifact_commit or not release_commit:
        failures.append("campaign or release commit is missing")
    elif subprocess.call(
        ["git", "merge-base", "--is-ancestor", artifact_commit, release_commit],
        cwd=ROOT,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    ) != 0:
        failures.append("validated wheel commit is not an ancestor of the release commit")

    return {
        "status": "fail" if failures else "pass",
        "detail": "; ".join(failures)
        if failures
        else "accepted hosted and physical campaign matches all candidate wheels",
        "path": relpath(report_path),
        "wheel_run_id": str(campaign.get("wheel_run_id", "")),
        "artifact_commit": artifact_commit,
        "validator_commit": str(campaign.get("validator_commit", "")),
        "machines": sorted(
            str(item.get("machine_id", ""))
            for item in report.get("evidence", [])
            if item.get("machine_id")
        ),
    }


def binary_audit_gate(artifacts: list[dict[str, Any]]) -> dict[str, str]:
    """Require current audit code/policy and the exact candidate wheel set."""
    from tools.datoviz_build_backend.binary_audit import audit_identity

    entries = artifact_kinds(artifacts, "binary-audit")
    wheels = artifact_kinds(artifacts, "wheel")
    if not entries or not wheels:
        return {"status": "missing", "detail": "record the final-wheel binary audit report"}
    try:
        entry = entries[-1]
        path = ROOT / entry["path"]
        if file_checksums(path)["sha256"] != entry["sha256"]:
            raise ValueError("binary audit report checksum changed")
        report = json.loads(path.read_text())
        if report.get("schema") != "datoviz.wheel-binary-audit-report.v1" or report.get("status") != "pass":
            raise ValueError("binary audit report is not passing")
        for key, value in audit_identity().items():
            if report.get(key) != value:
                raise ValueError("binary audit code or policy changed; rerun the audit")
        expected = {(w["name"], w["sha256"]) for w in wheels}
        audited = report["wheels"]
        found = {(w["wheel"]["name"], w["wheel"]["sha256"]) for w in audited}
        if found != expected or len(found) != len(audited):
            raise ValueError("binary audit wheel set or checksums differ from candidate artifacts")
        for wheel in audited:
            if wheel.get("status") != "pass" or wheel.get("errors") or not wheel.get("binaries") or not wheel.get("files"):
                raise ValueError("incomplete or failed per-wheel binary audit")
            if any(wheel.get(key) != value for key, value in audit_identity().items()):
                raise ValueError("per-wheel audit code or policy does not match the report")
        return {"status": "pass", "detail": "all candidate wheels match the current binary audit"}
    except (OSError, KeyError, ValueError, TypeError) as exc:
        return {"status": "fail", "detail": str(exc)}


# ---------------------------------------------------------------------------
# Release communication approval (spec/release/RELEASE_AUTOMATION.md, R16)
# ---------------------------------------------------------------------------

COMMUNICATION_SCHEMA = "datoviz.release-communication.v1"
COMMUNICATION_ITEMS = ("changelog", "notes", "github_release")
CHANGELOG_DISPOSITIONS = {"changed", "unchanged", "not-applicable"}
REVIEW_AREAS = ("public_api", "examples", "guides")
REVIEW_CHECKS = (
    "additions_absent_from_baseline",
    "compatibility_claims_match_api",
    "deferred_work_not_advertised",
    "platform_claims_match_artifacts",
)
APPROVAL_RECORD_STATUSES = {"approved", "held", "published"}
EDITORIAL_ARTIFACT_KINDS = {"release-notes"}


def canonical_digest(value: Any) -> str:
    """Return the SHA-256 of a value's canonical JSON form."""
    data = json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    return hashlib.sha256(data.encode("utf8")).hexdigest()


def text_record(path_text: str | None) -> dict[str, Any]:
    """Return exact-byte identity for an editorial file relative to ROOT."""
    if not path_text:
        return {"path": "", "exists": False}
    path = ROOT / path_text
    if not path.is_file():
        return {"path": path_text, "exists": False}
    data = path.read_bytes()
    return {
        "path": path_text,
        "exists": True,
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "text": data.decode("utf8", errors="replace"),
    }


def git_range_commits(baseline: str, candidate: str) -> list[str] | None:
    """Every commit reachable from candidate but not from baseline, or None if unknown."""
    try:
        output = run_text(["git", "rev-list", "--reverse", f"{baseline}..{candidate}"], check=True)
    except (OSError, RuntimeError):
        return None
    return [line.strip() for line in output.splitlines() if line.strip()]


_FULL_SHA_RE = re.compile(r"[0-9a-f]{40}|[0-9a-f]{64}")


def git_resolve_commit(ref: str) -> str | None:
    """Resolve a ref to its full commit SHA, or None if Git cannot resolve it."""
    if not ref or ref.startswith("-"):
        return None
    return git_value(["rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}"]) or None


def git_previous_release_tag(candidate: str, exclude: str) -> str | None:
    """Nearest `v<version>` tag reachable from candidate, excluding the candidate's own tag."""
    if not candidate or candidate.startswith("-"):
        return None
    args = ["describe", "--tags", "--abbrev=0", "--match", "v[0-9]*"]
    if exclude:
        args.extend(["--exclude", exclude])
    return git_value([*args, candidate]) or None


def communication_review(
    manifest: dict[str, Any], range_commits=None, resolve_commit=None, own_tag: str = ""
) -> dict[str, Any]:
    """
    Validate that the full baseline-to-candidate range and public surfaces were reviewed.

    The range is enumerated from Git, never taken from the caller, and its baseline must be the
    commit that the named previous-release ref resolves to, so a narrowed recent-commit range
    cannot stand in for the full previous-release-to-candidate history.
    """
    range_commits = range_commits or git_range_commits
    resolve_commit = resolve_commit or git_resolve_commit
    review = manifest.get("review") or {}
    errors: list[str] = []
    baseline = str(review.get("baseline_commit", ""))
    candidate = str(review.get("candidate_commit", ""))
    baseline_ref = str(review.get("baseline_ref", ""))
    reviewed = [str(item) for item in review.get("reviewed_commits") or []]
    if not baseline or not candidate:
        errors.append("review must name baseline_commit and candidate_commit")
    for label, sha in (("baseline_commit", baseline), ("candidate_commit", candidate)):
        if sha and not _FULL_SHA_RE.fullmatch(sha):
            errors.append(f"review {label} must be a full commit SHA")
    if not baseline_ref or baseline_ref != str(manifest.get("baseline", "")):
        errors.append("review baseline_ref must name the manifest's comparison baseline")
    elif baseline and resolve_commit(baseline_ref) != baseline:
        errors.append(f"review baseline_commit is not the commit {baseline_ref} resolves to")
    if candidate and resolve_commit(candidate) != candidate:
        errors.append("review candidate_commit does not resolve to itself")
    elif candidate and baseline_ref:
        # The baseline is derived from Git, not from the manifest: a self-reported recent ref
        # could otherwise stand in for the previous release and shorten the reviewed range.
        previous = git_previous_release_tag(candidate, own_tag)
        if previous is None:
            errors.append(f"cannot determine the previous release tag before {candidate}")
        elif previous != baseline_ref:
            errors.append(
                f"review baseline {baseline_ref} is not the previous release {previous}"
            )
    if review.get("sample") or review.get("method") == "sample":
        errors.append("a commit sample cannot establish review completeness")
    if len(set(reviewed)) != len(reviewed):
        errors.append("review lists duplicate commits")
    expected: list[str] | None = None
    if baseline and candidate and not any("full commit SHA" in e for e in errors):
        expected = range_commits(baseline, candidate)
        if expected is None:
            errors.append(f"cannot enumerate commit range {baseline}..{candidate}")
        elif not expected:
            errors.append(f"commit range {baseline}..{candidate} is empty")
        else:
            missing = [sha for sha in expected if sha not in set(reviewed)]
            extra = [sha for sha in reviewed if sha not in set(expected)]
            if missing:
                errors.append(f"review omits {len(missing)} of {len(expected)} range commits")
            if extra:
                errors.append(f"review lists {len(extra)} commits outside the range")
    areas = review.get("areas") or {}
    for area in REVIEW_AREAS:
        entry = areas.get(area) or {}
        if entry.get("status") != "reviewed" or not entry.get("evidence"):
            errors.append(f"review area {area} lacks reviewed status and evidence")
    checks = review.get("checks") or {}
    for check in REVIEW_CHECKS:
        if checks.get(check) != "pass":
            errors.append(f"review check {check} is {checks.get(check, 'missing')}")
    return {
        "status": "fail" if errors else "pass",
        "errors": errors,
        "baseline_ref": baseline_ref,
        "baseline_commit": baseline,
        "candidate_commit": candidate,
        "range_commit_count": len(expected) if expected is not None else None,
        "reviewed_commit_count": len(reviewed),
        "reviewed_commits_sha256": canonical_digest(sorted(set(reviewed))),
        "areas": {area: areas.get(area) or {} for area in REVIEW_AREAS},
        "checks": {check: checks.get(check, "missing") for check in REVIEW_CHECKS},
    }


def approval_binding(item_id: str, record: dict[str, Any]) -> str:
    """Digest tying one approval record's actor and status to the exact approved identity."""
    return canonical_digest({
        "item": item_id,
        "identity": str(record.get("identity", "")),
        "approver": str(record.get("approver", "")),
        "status": str(record.get("status", "")),
        "approved_at_utc": str(record.get("approved_at_utc", "")),
    })


def unified_text_diff(a: str, b: str, a_name: str, b_name: str) -> str:
    """Return a unified diff between two texts."""
    import difflib

    return "".join(
        difflib.unified_diff(a.splitlines(True), b.splitlines(True), a_name, b_name)
    )


def communication_analysis(
    state: dict[str, Any], version: str, range_commits=None, resolve_commit=None
) -> dict[str, Any]:
    """Compute editorial identities, validation errors, and approval status per item."""
    manifest = state.get("release_communication")
    if not manifest:
        return {"status": "missing", "detail": "no release-communication manifest recorded",
                "items": [], "errors": []}
    errors: list[str] = []
    if manifest.get("schema") != COMMUNICATION_SCHEMA:
        errors.append(f"manifest schema must be {COMMUNICATION_SCHEMA}")
    series = str(manifest.get("series", ""))
    baseline = str(manifest.get("baseline", ""))
    if not series or not baseline:
        errors.append("manifest must state release series and comparison baseline")
    expected_tag = str(state.get("tag", f"v{version}"))
    review = communication_review(manifest, range_commits, resolve_commit, own_tag=expected_tag)
    if manifest.get("version", version) != version:
        errors.append(f"manifest version {manifest.get('version')!r} does not match {version!r}")
    if manifest.get("candidate", expected_tag) != expected_tag:
        errors.append(
            f"manifest candidate {manifest.get('candidate')!r} does not match {expected_tag!r}"
        )
    frozen = str(state.get("commit", ""))
    if not frozen:
        review["errors"].append("release state has no frozen release source commit")
        review["status"] = "fail"
    elif review["candidate_commit"] != frozen:
        review["errors"].append(
            "reviewed candidate_commit does not match the frozen release source commit"
        )
        review["status"] = "fail"

    # 1. Changelog disposition.
    changelog = manifest.get("changelog") or {}
    disposition = str(changelog.get("disposition", ""))
    reason = str(changelog.get("reason", ""))
    section = text_record(changelog.get("section_path"))
    changelog_diff = text_record(changelog.get("diff_path"))
    cl_errors = []
    if disposition not in CHANGELOG_DISPOSITIONS:
        cl_errors.append(f"changelog disposition must be one of {sorted(CHANGELOG_DISPOSITIONS)}")
    elif disposition == "changed":
        if not section["exists"] or not changelog_diff["exists"]:
            cl_errors.append("changed changelog requires section_path and diff_path files")
        else:
            source = text_record(str(changelog.get("path") or "CHANGELOG.md"))
            if not source["exists"] or section["text"].strip() not in source["text"]:
                cl_errors.append(
                    "proposed changelog section is not present in the candidate changelog"
                )
    elif not reason.strip():
        cl_errors.append(f"changelog disposition {disposition} requires the maintainer's reason")
    changelog_content = {
        "disposition": disposition,
        "reason": reason,
        "section_sha256": section.get("sha256"),
        "diff_sha256": changelog_diff.get("sha256"),
    }

    # 2. User-facing release notes, bound to the reviewed range.
    notes = text_record((manifest.get("notes") or {}).get("path"))
    notes_errors = list(review["errors"])
    if not notes["exists"] or not notes.get("bytes"):
        notes_errors.append("release notes file is missing or empty")
    notes_content = {
        "series": series,
        "baseline": baseline,
        "notes_sha256": notes.get("sha256"),
        "review": {key: review[key] for key in (
            "baseline_commit", "candidate_commit", "reviewed_commits_sha256", "areas", "checks")},
    }

    # 3. Exact GitHub release title/tag/target/body/flags/assets.
    github = manifest.get("github_release") or {}
    gh_errors = []
    body_path = github.get("body_path") or (manifest.get("notes") or {}).get("path")
    body = text_record(body_path)
    shared_body = bool(body.get("sha256")) and body.get("sha256") == notes.get("sha256")
    body_diff = ""
    if not body["exists"] or not body.get("bytes"):
        gh_errors.append("GitHub release body is missing or empty")
    elif not shared_body and notes["exists"]:
        body_diff = unified_text_diff(notes["text"], body["text"], notes["path"], body["path"])
    title = str(github.get("title", ""))
    tag = str(github.get("tag", ""))
    target = str(github.get("target", ""))
    if not title:
        gh_errors.append("GitHub release title is missing")
    if tag != expected_tag:
        gh_errors.append(f"GitHub release tag {tag!r} does not match release tag {expected_tag!r}")
    if not target or target != review["candidate_commit"]:
        gh_errors.append("GitHub release target must equal the reviewed candidate commit")
    flags = {"draft": github.get("draft"), "prerelease": github.get("prerelease")}
    if not all(isinstance(value, bool) for value in flags.values()):
        gh_errors.append("GitHub release draft/prerelease flags must be explicit booleans")
    elif flags["prerelease"] != is_prerelease_version(version):
        gh_errors.append("GitHub prerelease flag does not match the version")
    by_name = {str(item.get("name")): item for item in state.get("artifacts", [])}
    assets = []
    for name in github.get("assets") or []:
        artifact = by_name.get(str(name))
        if artifact is None or not artifact.get("sha256"):
            gh_errors.append(f"GitHub asset {name} is not a recorded release artifact")
            continue
        current = text_record(str(artifact.get("path", ""))) if artifact.get("path") else {}
        if current.get("sha256") != artifact["sha256"]:
            gh_errors.append(f"GitHub asset {name} is missing or differs from its recorded hash")
        assets.append({"name": str(name), "path": artifact.get("path", ""),
                       "sha256": artifact["sha256"], "bytes": artifact.get("bytes", 0)})
    if not assets:
        gh_errors.append("GitHub release names no assets")
    github_content = {
        "title": title, "tag": tag, "target": target, **flags,
        "body_sha256": body.get("sha256"),
        "assets": [{"name": a["name"], "sha256": a["sha256"]} for a in assets],
    }

    contents = {"changelog": changelog_content, "notes": notes_content,
                "github_release": github_content}
    item_errors = {"changelog": cl_errors, "notes": notes_errors, "github_release": gh_errors}
    previews = {
        "changelog": [p for p in (section["path"], changelog_diff["path"]) if p],
        "notes": [p for p in (notes["path"],) if p],
        "github_release": [p for p in (body["path"],) if p],
    }
    approvals = manifest.get("approvals") or {}
    published = publication_identities(state)
    items = []
    for item_id in COMMUNICATION_ITEMS:
        identity = canonical_digest({"item": item_id, "version": version, **contents[item_id]})
        record = approvals.get(item_id) or {}
        recorded = str(record.get("status", ""))
        approved_identity = str(record.get("identity", ""))
        if item_errors[item_id]:
            status = "invalid"
        elif not record:
            status = "unapproved"
        elif recorded not in APPROVAL_RECORD_STATUSES:
            status = "invalid"
            item_errors[item_id].append(f"unknown approval status {recorded!r}")
        elif recorded == "held":
            status = "held"
        elif not record.get("approver"):
            status = "invalid"
            item_errors[item_id].append("approval record lacks approver")
        elif record.get("binding") != approval_binding(item_id, record):
            status = "invalid"
            item_errors[item_id].append(
                "approval record actor/status/identity binding does not verify"
            )
        elif approved_identity != identity:
            # Wording or metadata changed after approval: renewed exact approval is required.
            status = "stale"
        elif recorded == "published" and published.get(item_id) != identity:
            # "published" carries authority only with evidence from an actual publication run.
            status = "invalid"
            item_errors[item_id].append(
                "published record has no matching github-publish evidence for this identity"
            )
        else:
            status = recorded
        items.append({
            "id": item_id, "status": status, "identity": identity,
            "approved_identity": approved_identity, "approver": record.get("approver", ""),
            "approved_at_utc": record.get("approved_at_utc", ""),
            "errors": item_errors[item_id], "previews": previews[item_id],
            "content": contents[item_id],
        })
        errors.extend(f"{item_id}: {error}" for error in item_errors[item_id])

    blocking = [item for item in items if item["status"] not in {"approved", "published"}]
    detail = "all release-communication items approved for their exact identities" if not (
        blocking or errors) else "; ".join(
        f"{item['id']}={item['status']}" for item in blocking) or "; ".join(errors)
    return {
        "status": "fail" if errors or any(i["status"] == "stale" for i in items)
        else "pass" if not blocking else "manual",
        "detail": detail,
        "errors": errors,
        "items": items,
        "series": series,
        "baseline": baseline,
        "review": review,
        "changelog": {"disposition": disposition, "reason": reason,
                      "section": section, "diff": changelog_diff},
        "notes": notes,
        "github_release": {**github_content, "body": body, "shared_body": shared_body,
                           "body_diff": body_diff, "asset_records": assets},
    }


def require_communication_ready(
    state: dict[str, Any], version: str, items: tuple[str, ...], *, allow_incomplete: bool
) -> dict[str, Any]:
    """Refuse unless every named item is approved or published for its exact identity."""
    comm = communication_analysis(state, version)
    if allow_incomplete:
        return comm
    if comm["status"] == "missing":
        raise RuntimeError(
            "release-communication manifest is missing; record and approve it first"
        )
    by_id = {item["id"]: item for item in comm["items"]}
    blockers = [
        f"{item_id}={by_id[item_id]['status']}" for item_id in items
        if by_id[item_id]["status"] not in {"approved", "published"}
    ]
    if blockers:
        raise RuntimeError(
            "release-communication approval is not current for the exact content: "
            + ", ".join(blockers)
        )
    return comm


def communication_waived(args: argparse.Namespace) -> bool:
    """--allow-incomplete waives exact-content approval only for dry-run planning."""
    return bool(args.allow_incomplete and args.dry_run)


GITHUB_RELEASE_VIEW_FIELDS = "assets,body,isDraft,isPrerelease,name,tagName,targetCommitish"


def github_release_view(tag: str) -> dict[str, Any] | None:
    """Read-only view of an existing GitHub release, or None when none exists."""
    proc = subprocess.run(
        ["gh", "release", "view", tag, "--json", GITHUB_RELEASE_VIEW_FIELDS],
        cwd=ROOT, text=True, capture_output=True, check=False,
    )
    if proc.returncode != 0:
        return None
    return json.loads(proc.stdout)


def require_existing_release_compatible(
    existing: dict[str, Any] | None, approved_assets: set[str] | None
) -> None:
    """Refuse to re-draft a published release or keep assets outside the approved set."""
    if existing is None:
        return
    if not existing.get("isDraft"):
        raise RuntimeError(
            "the GitHub release is already published; github-draft will not turn it back "
            "into a draft"
        )
    if approved_assets is not None:
        foreign = sorted(
            str(asset.get("name")) for asset in existing.get("assets") or []
            if str(asset.get("name")) not in approved_assets
        )
        if foreign:
            raise RuntimeError(
                "the existing GitHub draft has assets outside the approved set: "
                + ", ".join(foreign) + "; remove them before re-drafting"
            )


def require_tag_at_target(tag: str, target: str) -> None:
    """Refuse when an existing local tag points somewhere other than the approved target."""
    if not target:
        return
    tagged = git_resolve_commit(tag)
    if tagged is not None and tagged != target:
        raise RuntimeError(
            f"existing tag {tag} points at {tagged}, not the approved target {target}"
        )


def verified_bytes(path: Path, sha256: str, label: str) -> bytes:
    """Read a file once and return its bytes only if they hash to the approved digest."""
    try:
        data = path.read_bytes()
    except OSError as exc:
        raise RuntimeError(f"{label} {path} cannot be read: {exc}") from exc
    if hashlib.sha256(data).hexdigest() != sha256:
        raise RuntimeError(f"{label} {path} differs from its approved sha256 {sha256}")
    return data


class FrozenGithubInputs:
    """
    Private copies of the approved GitHub body and assets, verified from a single read.

    `gh` reads these copies, so edits to the working files after verification cannot reach
    GitHub. Asset copies keep their approved names, which `gh release upload` uses.
    """

    def __init__(self, body: tuple[Path, str], assets: list[dict[str, Any]]):
        """Freeze `body` (path, sha256) and approved asset records, or raise."""
        self._tmp = tempfile.TemporaryDirectory(prefix="datoviz-release-frozen-")
        root = Path(self._tmp.name)
        body_path, body_sha = body
        self.body_bytes = verified_bytes(body_path, body_sha, "release body")
        self.notes_file = root / "body" / "release-body.md"
        self.notes_file.parent.mkdir()
        self.notes_file.write_bytes(self.body_bytes)
        self.assets: list[Path] = []
        for asset in assets:
            name = str(asset["name"])
            if Path(name).name != name or name in {"", ".", ".."}:
                raise RuntimeError(f"approved asset name {name!r} is not a plain file name")
            data = verified_bytes(ROOT / str(asset["path"]), str(asset["sha256"]), "asset")
            frozen = root / "assets" / name
            frozen.parent.mkdir(exist_ok=True)
            frozen.write_bytes(data)
            self.assets.append(frozen)

    def close(self) -> None:
        """Delete the private copies."""
        self._tmp.cleanup()

    def __enter__(self) -> FrozenGithubInputs:
        """Use the frozen inputs as a context manager."""
        return self

    def __exit__(self, *exc: object) -> None:
        """Delete the private copies on exit."""
        self.close()


def normalized_release_body(text: str) -> str:
    """GitHub stores bodies with LF newlines and may drop trailing whitespace."""
    return text.replace("\r\n", "\n").rstrip()


def require_remote_draft_matches(
    remote: dict[str, Any] | None, approved: dict[str, Any], body_text: str
) -> None:
    """Refuse publication unless the live draft is exactly the approved release."""
    if remote is None:
        raise RuntimeError("no GitHub release exists for the approved tag; rerun github-draft")
    tag = str(approved["tag"])
    problems = []
    if not remote.get("isDraft"):
        problems.append("release is not a draft")
    if remote.get("tagName") != tag:
        problems.append(f"tag {remote.get('tagName')!r} != {tag!r}")
    if remote.get("name") != approved["title"]:
        problems.append(f"title {remote.get('name')!r} != {approved['title']!r}")
    if remote.get("isPrerelease") is not approved["prerelease"]:
        problems.append(f"prerelease {remote.get('isPrerelease')!r} != {approved['prerelease']!r}")
    remote_body = normalized_release_body(str(remote.get("body") or ""))
    if remote_body != normalized_release_body(body_text):
        problems.append("body differs from the approved body")
    commitish = str(remote.get("targetCommitish") or "")
    if _FULL_SHA_RE.fullmatch(commitish):
        if commitish != approved["target"]:
            problems.append(f"target {commitish} != {approved['target']}")
    elif git_resolve_commit(tag) != approved["target"]:
        # A branch-name target is only acceptable when the tag already pins the commit.
        problems.append(
            f"target {commitish!r} is not pinned by a local tag at the approved commit"
        )
    expected = {a["name"]: a for a in approved["asset_records"]}
    actual = {str(a.get("name")): a for a in remote.get("assets") or []}
    if set(actual) != set(expected):
        problems.append(f"assets {sorted(actual)} != approved {sorted(expected)}")
    else:
        for name, asset in actual.items():
            want = expected[name]
            if want.get("bytes") and asset.get("size") not in (None, want["bytes"]):
                problems.append(f"asset {name} size {asset.get('size')} != {want['bytes']}")
            digest = str(asset.get("digest") or "")
            if digest and digest != f"sha256:{want['sha256']}":
                problems.append(f"asset {name} digest {digest} != sha256:{want['sha256']}")
    if problems:
        raise RuntimeError(
            "the live GitHub draft differs from the approved release: " + "; ".join(problems)
        )


def publication_identities(state: dict[str, Any]) -> dict[str, str]:
    """Item identities that an actual github-publish run recorded as published."""
    record = (state.get("publication") or {}).get("github_release") or {}
    if record.get("status") != "published":
        return {}
    return {str(k): str(v) for k, v in (record.get("communication_identities") or {}).items()}


def github_release_content(comm: dict[str, Any]) -> dict[str, Any]:
    """Approved GitHub release content excluding the draft flag, shared by draft and publish."""
    for item in comm.get("items", []):
        if item["id"] == "github_release":
            return {key: value for key, value in item["content"].items() if key != "draft"}
    return {}


def require_github_action_content(
    comm: dict[str, Any], *, draft: bool, notes_file: Path | None = None
) -> None:
    """Refuse a GitHub mutation whose approved draft flag or exact body bytes differ."""
    approved = comm["github_release"]
    if approved["draft"] is not draft:
        action = "github-draft" if draft else "github-publish"
        raise RuntimeError(
            f"{action} needs an approved GitHub release identity with draft={str(draft).lower()}; "
            "record that exact content and renew approval"
        )
    if notes_file is not None:
        digest = ""
        if notes_file.is_file():
            digest = hashlib.sha256(notes_file.read_bytes()).hexdigest()
        if digest != approved["body_sha256"]:
            raise RuntimeError("release body file differs from the approved GitHub release body")


def render_communication_lines(comm: dict[str, Any]) -> list[str]:
    """Render the release-communication report section."""
    lines = ["## Release Communication", ""]
    lines.append(f"- gate: `{comm['status']}` {comm['detail']}")
    if comm["status"] == "missing":
        lines.append(
            "- record a manifest with `release-communication record` before requesting tag, "
            "draft-release, or publication approval"
        )
        return lines
    review = comm["review"]
    lines.append(f"- series: `{comm['series']}`; baseline: `{comm['baseline']}`")
    lines.append(
        f"- review: `{review['status']}` range "
        f"`{review['baseline_commit']}..{review['candidate_commit']}`, "
        f"{review['reviewed_commit_count']} reviewed of {review['range_commit_count']} "
        "range commits "
        f"(list sha256 `{review['reviewed_commits_sha256'][:16]}`)"
    )
    for area, entry in review["areas"].items():
        status = entry.get("status", "missing")
        lines.append(f"  - area {area}: `{status}` {entry.get('evidence', '')}")
    for check, status in review["checks"].items():
        lines.append(f"  - check {check}: `{status}`")
    for error in review["errors"]:
        lines.append(f"  - review error: {error}")
    for item in comm["items"]:
        lines.extend(["", f"### {item['id']}: `{item['status']}`", ""])
        lines.append(f"- identity: `{item['identity']}`")
        lines.append(
            f"- approved identity: `{item['approved_identity'] or '-'}`; "
            f"approver: {item['approver'] or '-'}"
        )
        for preview in item["previews"]:
            lines.append(f"- exact text: `{preview}`")
        for error in item["errors"]:
            lines.append(f"- error: {error}")
        if item["id"] == "changelog":
            changelog = comm["changelog"]
            lines.append(f"- disposition: `{changelog['disposition']}`")
            if changelog["reason"]:
                lines.append(f"- reason: {changelog['reason']}")
            for key in ("section", "diff"):
                if changelog[key].get("exists"):
                    lines.extend(["", f"```{'diff' if key == 'diff' else 'markdown'}",
                                  changelog[key]["text"].rstrip("\n"), "```"])
        elif item["id"] == "notes":
            notes = comm["notes"]
            lines.append(
                f"- notes sha256: `{notes.get('sha256', '-')}` ({notes.get('bytes', 0)} bytes)"
            )
        else:
            gh = comm["github_release"]
            lines.append(f"- title: `{gh['title']}`; tag: `{gh['tag']}`; target: `{gh['target']}`")
            lines.append(f"- draft: `{gh['draft']}`; prerelease: `{gh['prerelease']}`")
            if gh["shared_body"]:
                lines.append(
                    f"- body: identical to release notes, shared sha256 `{gh['body_sha256']}`"
                )
            else:
                lines.append(
                    f"- body: separate, sha256 `{gh['body_sha256']}`; diff from release notes:"
                )
                if gh["body_diff"]:
                    lines.extend(["", "```diff", gh["body_diff"].rstrip("\n"), "```"])
                if gh["body"].get("exists"):
                    lines.extend(["", "```markdown", gh["body"]["text"].rstrip("\n"), "```"])
            for asset in gh["asset_records"]:
                lines.append(f"- asset `{asset['name']}` sha256 `{asset['sha256']}`")
    notes = comm["notes"]
    if notes.get("exists"):
        lines.extend(["", "### Release notes text", "", "```markdown",
                      notes["text"].rstrip("\n"), "```"])
    return lines


def release_communication(args: argparse.Namespace) -> int:
    """Show, record, or approve the release-communication manifest for a version."""
    version = args.version
    state = load_state(version)
    if args.action == "record":
        manifest = json.loads(Path(args.manifest).read_text(encoding="utf8"))
        previous = state.get("release_communication") or {}
        # Approvals are only written by `approve`; keep stored records and let identity
        # checks decide whether they still apply to the re-recorded content.
        manifest["approvals"] = previous.get("approvals", {})
        state["release_communication"] = manifest
        save_state(version, state)
    elif args.action == "approve":
        if args.confirm != "yes":
            raise RuntimeError("refusing to record an approval without --confirm yes")
        if not args.approver:
            raise RuntimeError("--approver is required")
        # Evaluate content without this item's previous record so a stale or damaged record
        # can be replaced by a fresh approval of the current exact content.
        probe = json.loads(json.dumps(state))
        (probe.get("release_communication") or {}).get("approvals", {}).pop(args.item, None)
        comm = communication_analysis(probe, version)
        by_id = {item["id"]: item for item in comm["items"]}
        item = by_id.get(args.item)
        if item is None:
            raise RuntimeError("release-communication manifest is missing")
        if item["errors"] and args.status != "held":
            raise RuntimeError(f"{args.item} is invalid: " + "; ".join(item["errors"]))
        if args.status != "held":
            # Exact-content approval: the approver names the identity they reviewed in the
            # report, so content that changed after review cannot be approved implicitly.
            reviewed_identity = str(getattr(args, "identity", "") or "")
            if not reviewed_identity:
                raise RuntimeError(
                    f"--identity is required: pass the {args.item} identity shown by "
                    "`release-communication show` for the exact content you reviewed"
                )
            if reviewed_identity != item["identity"]:
                raise RuntimeError(
                    f"--identity {reviewed_identity} does not match the current exact content "
                    f"of {args.item} ({item['identity']}); review the current content again"
                )
        if args.status == "published" and (
            publication_identities(state).get(args.item) != item["identity"]
        ):
            raise RuntimeError(
                f"--status published needs github-publish evidence for this exact {args.item} "
                "identity; it cannot be granted by approval alone"
            )
        manifest = state["release_communication"]
        record = {
            "status": args.status, "identity": item["identity"],
            "approver": args.approver, "approved_at_utc": utc_now(),
        }
        record["binding"] = approval_binding(args.item, record)
        manifest.setdefault("approvals", {})[args.item] = record
        save_state(version, state)
    comm = communication_analysis(state, version)
    if args.json:
        print(json.dumps(comm, indent=2, sort_keys=True, default=str))
    else:
        print("\n".join(render_communication_lines(comm)))
    return 0 if comm["status"] == "pass" else 1


def gate_rows(analysis: dict[str, Any]) -> list[dict[str, str]]:
    state = analysis["state"]
    identity = state.get("identity", {})
    artifacts = analysis["artifacts"]
    publication = state.get("publication", {})

    blockers = (
        analysis["missing_artifacts"]
        or analysis["changed_artifacts"]
        or analysis["version_mismatch_artifacts"]
    )
    required_missing = analysis["missing_required"]
    failed_evidence = analysis["failed_evidence"]
    campaign = analysis["conformance_campaign"]

    communication = analysis.get("communication") or {
        "status": "missing",
        "detail": "not analyzed",
    }
    rows = [
        {
            "id": "release_communication",
            "status": str(communication["status"]),
            "detail": str(communication["detail"]),
        },
        {"id": "wheel_binary_audit", **binary_audit_gate(artifacts)},
        {
            "id": "version_identity",
            "status": "pass" if identity.get("status") == "pass" else "manual",
            "detail": "; ".join(identity.get("mismatches", [])) or "metadata versions agree",
        },
        {
            "id": "artifact_integrity",
            "status": "fail" if blockers else "pass",
            "detail": "artifact files exist and match recorded checksums"
            if not blockers
            else "artifact drift or version mismatch present",
        },
        {
            "id": "source_bundle",
            "status": "pass" if artifact_kinds(artifacts, "source-bundle") else "missing",
            "detail": "source bundle artifact recorded",
        },
        {
            "id": "validation_pack",
            "status": "pass" if artifact_kinds(artifacts, "validation-pack") else "missing",
            "detail": "portable validation pack artifact recorded",
        },
        {
            "id": "release_notes",
            "status": "pass" if artifact_kinds(artifacts, "release-notes") else "missing",
            "detail": "release notes artifact recorded",
        },
        {
            "id": "docs_validation",
            "status": str(state.get("docs_validation", {}).get("status", "missing")),
            "detail": "documentation API and fenced snippet checks",
        },
        {
            "id": "release_report",
            "status": "pass" if artifact_kinds(artifacts, "release-report") else "missing",
            "detail": "release report artifact recorded",
        },
        {
            "id": "checksums",
            "status": "pass" if len(artifact_kinds(artifacts, "checksum")) >= 2 else "missing",
            "detail": "SHA256SUMS and SHA512SUMS artifacts recorded",
        },
        {
            "id": "machine_matrix",
            "status": "pass"
            if campaign.get("status") == "pass"
            else "fail"
            if failed_evidence or campaign.get("status") == "fail"
            else "missing"
            if required_missing
            else "pass",
            "detail": str(campaign.get("detail"))
            if campaign.get("status") != "missing"
            else "required legacy machine evidence passed"
            if not required_missing and not failed_evidence
            else "missing or failing required machine evidence",
        },
        {
            "id": "testpypi_rehearsal",
            "status": str(publication.get("testpypi", {}).get("status", "missing")),
            "detail": "TestPyPI rehearsal state",
        },
        {
            "id": "github_draft",
            "status": str(publication.get("github_draft", {}).get("status", "missing")),
            "detail": "GitHub draft release state",
        },
        {
            "id": "pypi_publication",
            "status": str(publication.get("pypi", {}).get("status", "missing")),
            "detail": "final PyPI publication state",
        },
    ]
    return rows


def recommended_machine_profile(machine_class: str, required: Any) -> str:
    if machine_class == "linux-x86_64-vulkan":
        return "full"
    if required == "artifact-required":
        return "quick"
    return "rc"


def machine_plan_text(version: str, wheel: Path | None = None) -> str:
    analysis: dict[str, Any] | None = None
    state_exists = state_path(version).is_file()
    if state_exists:
        analysis = release_analysis(version)
        matrix = analysis["matrix"]
        artifacts = analysis["artifacts"]
        evidence = analysis["evidence"]
        gate_summary = gate_rows(analysis)
    else:
        matrix = machine_matrix([], version)
        artifacts = []
        evidence = []
        gate_summary = []

    validation_packs = artifact_kinds(artifacts, "validation-pack")
    pack_paths = [artifact["path"] for artifact in validation_packs]
    wheel_text = relpath(wheel if wheel.is_absolute() else ROOT / wheel) if wheel else "path/to/wheel.whl"

    lines = [
        f"# Datoviz Machine Validation Plan: {version}",
        "",
        "## Validation Pack",
        "",
    ]
    if pack_paths:
        for path in pack_paths:
            lines.append(f"- available: `{path}`")
    else:
        lines.append("- missing: no validation-pack artifact recorded")
        lines.append(f"- create it with: `just release-validation-pack {version} --wheel {wheel_text}`")

    lines.extend(["", "## Machine Actions", ""])
    for row in matrix:
        class_name = row["class"]
        status = row["status"]
        profile = recommended_machine_profile(class_name, row["required_for_rc"])
        required = row["required_for_rc"]
        machines = ", ".join(row.get("machines") or []) or "-"
        profiles = ", ".join(row.get("profiles") or []) or "-"
        lines.append(f"### {class_name}")
        lines.append(f"- status: `{status}`")
        lines.append(f"- required: `{required}`")
        lines.append(f"- current machines: `{machines}`")
        lines.append(f"- current profiles: `{profiles}`")
        lines.append(f"- proof: {row['proof']}")
        if row.get("exception"):
            lines.append(f"- exception: {row['exception']}")
        if status == "pass":
            lines.append("- next: no action needed unless you want broader optional coverage")
        elif status == "fail":
            lines.append("- next: inspect `failures.md`, fix the issue, then rerun validation")
        elif status == "excluded-unavailable":
            lines.append("- next: no physical action; satisfy the hosted evidence in the exception")
        else:
            lines.append(f"- pack command: `./validate-{profile}.sh`")
            lines.append(f"- PowerShell: `./validate.ps1 -Profile {profile}`")
            lines.append("- return: `./archive-evidence.sh <machine-id>`")
            lines.append("- PowerShell return: `./archive-evidence.ps1 -MachineId <machine-id>`")
        lines.append("")

    lines.extend(["## Returned Evidence", ""])
    if evidence:
        for item in evidence:
            warnings = len(item.get("warnings") or [])
            failures = len(item.get("failures") or [])
            lines.append(
                f"- `{item.get('status', 'unknown')}` {item.get('machine_id', 'unknown')} "
                f"profile={item.get('profile', '-')} warnings={warnings} failures={failures} "
                f"path=`{item.get('path', '-')}`"
            )
    else:
        lines.append("- missing: no physical-machine evidence ingested")

    lines.extend(["", "## Ingest Commands", ""])
    lines.append(
        f"- ingest returned directory or tarball: "
        f"`just release-ingest-evidence {version} path/to/evidence-or-tar`"
    )
    lines.append(f"- refresh report: `just release-report {version} --strict-matrix`")
    lines.append(
        f"- refresh gates: `just release-gates {version} --write-artifacts --strict-matrix`"
    )

    if gate_summary:
        lines.extend(["", "## Gate Summary", ""])
        for row in gate_summary:
            lines.append(f"- `{row['status']}` {row['id']}: {row['detail']}")
    else:
        lines.extend(["", "## Gate Summary", "", "- missing: release state has not been created"])

    return "\n".join(lines).rstrip()


def machine_plan(args: argparse.Namespace) -> int:
    print(machine_plan_text(args.version, wheel=args.wheel))
    return 0


def next_actions(analysis: dict[str, Any]) -> list[str]:
    version = analysis["version"]
    actions: list[str] = []

    if analysis["missing_artifacts"]:
        for path in analysis["missing_artifacts"]:
            actions.append(f"Restore or regenerate missing recorded artifact `{path}`.")
    if analysis["changed_artifacts"]:
        for path in analysis["changed_artifacts"]:
            actions.append(
                f"Artifact checksum changed for `{path}`; rerun validation or discard stale evidence."
            )
    if analysis["version_mismatch_artifacts"]:
        for path in analysis["version_mismatch_artifacts"]:
            actions.append(f"Replace version-mismatched artifact `{path}` with a `{version}` artifact.")

    rows_by_id = {row["id"]: row for row in gate_rows(analysis)}
    if rows_by_id.get("release_communication", {}).get("status") != "pass":
        actions.append(
            f"Record and approve the exact changelog decision, release notes, and GitHub release "
            f"with `release_automation.py release-communication {version}` before requesting tag, "
            f"draft-release, or publication approval."
        )
    if rows_by_id.get("source_bundle", {}).get("status") != "pass":
        actions.append(
            f"Create source bundle with `just release-candidate {version}` without `--skip-source`."
        )
    if rows_by_id.get("release_notes", {}).get("status") != "pass":
        actions.append(f"Generate and review release notes with `just release-notes {version}`.")
    if rows_by_id.get("docs_validation", {}).get("status") != "pass":
        actions.append(f"Run documentation validation with `just release-docs-validate {version}`.")
    if rows_by_id.get("validation_pack", {}).get("status") != "pass":
        actions.append(
            f"Create validation pack with `just release-validation-pack {version} --wheel path/to/wheel.whl`."
        )

    for item in analysis["failed_evidence"]:
        machine = item.get("machine_id", item.get("path", "unknown"))
        actions.append(f"Fix failed machine evidence for `{machine}`, then rerun that machine validation.")

    for row in analysis["missing_required"]:
        profile = recommended_machine_profile(row["class"], row["required_for_rc"])
        actions.append(
            f"Required missing machine `{row['class']}`: run `./validate-{profile}.sh` "
            f"from the validation pack, then ingest returned evidence."
        )

    if rows_by_id.get("release_report", {}).get("status") != "pass":
        actions.append(
            f"Write release report/checksums with `just release-gates {version} --write-artifacts`."
        )
    if rows_by_id.get("checksums", {}).get("status") != "pass":
        actions.append(f"Write checksum artifacts with `just release-gates {version} --write-artifacts`.")

    if rows_by_id.get("testpypi_rehearsal", {}).get("status") != "uploaded":
        actions.append(
            f"After required validation passes, rehearse TestPyPI with "
            f"`just release-testpypi {version} --dry-run --dist-dir dist`."
        )
    if rows_by_id.get("github_draft", {}).get("status") != "drafted":
        actions.append(
            f"After release notes and artifacts are final, dry-run GitHub draft with "
            f"`just release-github-draft {version} --dry-run`."
        )

    if not actions:
        actions.append(
            "No blocking next action found in release state; request maintainer approval for the "
            "next publication gate."
        )
    return actions


def rehearsal_blockers(analysis: dict[str, Any]) -> list[str]:
    blockers = []
    if analysis["missing_artifacts"]:
        blockers.append("recorded artifacts are missing")
    if analysis["changed_artifacts"]:
        blockers.append("recorded artifact checksums changed")
    if analysis["version_mismatch_artifacts"]:
        blockers.append("recorded wheel/source artifact version mismatch")
    if analysis["failed_evidence"]:
        blockers.append("machine evidence contains failures")
    if analysis["missing_required"]:
        blockers.append("required machine evidence is missing")
    if analysis["conformance_campaign"].get("status") == "fail":
        blockers.append("accepted conformance campaign evidence failed validation")
    for row in gate_rows(analysis):
        if (
            row["id"] in {"source_bundle", "docs_validation", "release_report", "checksums"}
            and row["status"] != "pass"
        ):
            blockers.append(f"{row['id']} gate is {row['status']}")
    return blockers


def write_checksum_file(path: Path, algorithm: str, artifacts: list[dict[str, Any]]) -> None:
    digest_key = algorithm.lower()
    lines = []
    for artifact in artifacts:
        if artifact.get("kind") in {"checksum", "release-report"}:
            continue
        artifact_path = ROOT / str(artifact.get("path", ""))
        if not artifact_path.is_file():
            continue
        digest = file_checksums(artifact_path)[digest_key]
        lines.append(f"{digest}  {artifact.get('path')}")
    path.write_text("\n".join(lines) + ("\n" if lines else ""), encoding="utf8")


def write_release_artifacts(version: str, report_text: str) -> list[dict[str, Any]]:
    out_dir = state_dir(version)
    out_dir.mkdir(parents=True, exist_ok=True)
    report_path = out_dir / "release-report.md"
    sha256_path = out_dir / "SHA256SUMS"
    sha512_path = out_dir / "SHA512SUMS"

    state = load_state(version)
    artifacts = list(state.get("artifacts", []))
    report_path.write_text(report_text + "\n", encoding="utf8")
    write_checksum_file(sha256_path, "sha256", artifacts)
    write_checksum_file(sha512_path, "sha512", artifacts)

    generated = [
        artifact_record(report_path, "release-report"),
        artifact_record(sha256_path, "checksum"),
        artifact_record(sha512_path, "checksum"),
    ]
    generated_paths = {artifact["path"] for artifact in generated}
    state["artifacts"] = [
        artifact for artifact in artifacts if artifact.get("path") not in generated_paths
    ] + generated
    state["updated_at_utc"] = utc_now()
    save_state(version, state)

    # Render once more after registering the generated files so the attached report describes
    # its own report/checksum gates accurately. Checksum manifests intentionally exclude the
    # release report and checksum files, so this second pass does not introduce a digest cycle.
    final_report = render_report_text(release_analysis(version))
    report_path.write_text(final_report + "\n", encoding="utf8")
    generated = [
        artifact_record(report_path, "release-report"),
        artifact_record(sha256_path, "checksum"),
        artifact_record(sha512_path, "checksum"),
    ]
    state = load_state(version)
    state["artifacts"] = [
        artifact
        for artifact in state.get("artifacts", [])
        if artifact.get("path") not in generated_paths
    ] + generated
    state["updated_at_utc"] = utc_now()
    save_state(version, state)
    return generated


def latest_git_tag() -> str:
    return git_value(["describe", "--tags", "--abbrev=0"])


def git_commit_subjects(since_ref: str | None, max_count: int) -> tuple[str, list[str]]:
    range_ref = ""
    if since_ref:
        range_ref = f"{since_ref}..HEAD"
    elif latest_git_tag():
        range_ref = f"{latest_git_tag()}..HEAD"

    args = ["log", "--no-merges", f"--max-count={max_count}", "--format=%s"]
    if range_ref:
        args.append(range_ref)
    subjects = [line.strip() for line in git_value(args).splitlines() if line.strip()]
    return range_ref or f"HEAD last {max_count} commits", subjects


def grouped_commit_subjects(subjects: list[str]) -> dict[str, list[str]]:
    groups: dict[str, list[str]] = {}
    for subject in subjects:
        if ":" in subject:
            key, rest = subject.split(":", 1)
            key = key.strip().lower() or "other"
            text = rest.strip() or subject
        else:
            key = "other"
            text = subject
        groups.setdefault(key, []).append(text)
    return groups


def render_release_notes_draft(
    version: str, analysis: dict[str, Any] | None, *, since_range: str, subjects: list[str]
) -> str:
    identity = (
        analysis.get("identity", collect_identity(version)) if analysis else collect_identity(version)
    )
    lines = [
        f"# Datoviz {version} Release Notes Draft",
        "",
        "Status: generated draft for maintainer review.",
        "",
        "## Identity",
        "",
        f"- Version: `{version}`",
        f"- Tag: `{identity.get('tag', f'v{version}')}`",
        f"- Commit: `{git_value(['rev-parse', 'HEAD'])}`",
        f"- Branch: `{git_value(['branch', '--show-current'])}`",
    ]
    mismatches = identity.get("mismatches") or []
    if mismatches:
        lines.append(f"- Identity status: `manual` ({'; '.join(mismatches)})")
    else:
        lines.append("- Identity status: `pass`")

    lines.extend(["", "## Generated Change Summary", ""])
    if subjects:
        lines.append(f"Source range: `{since_range}`")
        lines.append("")
        for group, items in sorted(grouped_commit_subjects(subjects).items()):
            lines.append(f"### {group}")
            for item in items[:20]:
                lines.append(f"- {item}")
            if len(items) > 20:
                lines.append(f"- ... {len(items) - 20} more")
            lines.append("")
    else:
        lines.append("No git commit subjects found for the selected range.")
        lines.append("")

    if analysis:
        artifacts = analysis["artifacts"]
        lines.extend(["## Artifacts", ""])
        if artifacts:
            for artifact in artifacts:
                lines.append(
                    f"- `{artifact.get('kind')}` `{artifact.get('name')}` "
                    f"({artifact.get('bytes', 0)} bytes, sha256 {str(artifact.get('sha256', ''))[:16]}...)"
                )
        else:
            lines.append("- missing: no artifacts recorded")

        lines.extend(["", "## Validation Matrix", ""])
        for row in analysis["matrix"]:
            lines.append(
                f"- `{row['status']}` {row['class']} required={row['required_for_rc']} "
                f"profiles={', '.join(row.get('profiles') or []) or '-'}"
            )

        lines.extend(["", "## Gates", ""])
        for row in gate_rows(analysis):
            lines.append(f"- `{row['status']}` {row['id']}: {row['detail']}")
    else:
        lines.extend(
            [
                "## Release State",
                "",
                f"- missing: create state with `just release-candidate {version}`.",
            ]
        )

    lines.extend(
        [
            "",
            "## Maintainer Review Checklist",
            "",
            "- [ ] Replace generated commit grouping with user-facing release highlights.",
            "- [ ] Fill final artifact URLs, checksums, tag date, and commit.",
            "- [ ] Confirm known issues and deferred features are accurate.",
            "- [ ] Confirm validation matrix reflects returned physical-machine evidence.",
            "- [ ] Confirm publication wording before GitHub/PyPI release.",
        ]
    )
    return "\n".join(lines).rstrip()


def release_notes(args: argparse.Namespace) -> int:
    analysis: dict[str, Any] | None = None
    if state_path(args.version).is_file():
        analysis = release_analysis(args.version)
    since_range, subjects = git_commit_subjects(args.since_ref, args.max_commits)
    output = render_release_notes_draft(
        args.version,
        analysis,
        since_range=since_range,
        subjects=subjects,
    )

    if args.dry_run:
        print(output)
        return 0

    output_path = args.output or (state_dir(args.version) / "release-notes.md")
    if not output_path.is_absolute():
        output_path = ROOT / output_path
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(output + "\n", encoding="utf8")

    state = state_or_new(args.version)
    artifacts = [
        artifact for artifact in state.get("artifacts", []) if artifact.get("kind") != "release-notes"
    ]
    artifacts.append(artifact_record(output_path, "release-notes"))
    state["artifacts"] = artifacts
    state["updated_at_utc"] = utc_now()
    save_state(args.version, state)
    print(f"wrote release-notes: {relpath(output_path)}")
    print(f"updated {relpath(state_path(args.version))}")
    return 0


def docs_validate(args: argparse.Namespace) -> int:
    version = args.version
    log_dir = state_dir(version) / "logs" / "docs-validation"
    if not args.dry_run:
        log_dir.mkdir(parents=True, exist_ok=True)

    commands: list[list[str]] = []
    if not args.skip_api:
        commands.append(["just", "docs-api-check"])
    if not args.skip_doctest:
        if args.file:
            command = [sys.executable, "tools/doctest.py", "--lang", args.lang]
            command.extend(os.fspath(path) for path in args.file)
            commands.append(command)
        else:
            commands.append(["just", "docs-doctest", args.lang])

    records = []
    failures = 0
    for index, command in enumerate(commands, start=1):
        record = run_command(command, log_dir=log_dir, index=index, dry_run=args.dry_run)
        records.append(record)
        if record.get("returncode") not in (0, None):
            failures += 1
            if not args.keep_going:
                break

    evidence = {
        "schema": "datoviz.release-docs-validation.v1",
        "version": version,
        "created_at_utc": utc_now(),
        "status": "fail" if failures else "pass",
        "commands": records,
    }

    if args.dry_run:
        print(json.dumps(evidence, indent=2, sort_keys=True))
        return 0 if not failures else 1

    output = args.output or (state_dir(version) / "docs-validation.json")
    if not output.is_absolute():
        output = ROOT / output
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(evidence, indent=2, sort_keys=True) + "\n", encoding="utf8")

    state = state_or_new(version)
    state["docs_validation"] = {
        "status": evidence["status"],
        "updated_at_utc": evidence["created_at_utc"],
        "path": relpath(output),
    }
    artifacts = [
        artifact
        for artifact in state.get("artifacts", [])
        if artifact.get("kind") != "docs-validation"
    ]
    artifacts.append(
        artifact_record(output, "docs-validation", validated=evidence["status"] == "pass")
    )
    state["artifacts"] = artifacts
    state["updated_at_utc"] = utc_now()
    save_state(version, state)
    print(f"wrote docs-validation: {relpath(output)}")
    print(f"updated {relpath(state_path(version))}")
    return 0 if not failures else 1


def update_state_evidence(version: str) -> None:
    path = state_path(version)
    if not path.is_file():
        return
    state = load_state(version)
    state["evidence"] = discover_evidence(version)
    state["updated_at_utc"] = utc_now()
    save_state(version, state)


def initial_state(version: str, args: argparse.Namespace) -> dict[str, Any]:
    return {
        "schema": STATE_SCHEMA,
        "version": version,
        "tag": f"v{version}",
        "created_at_utc": utc_now(),
        "commit": git_value(["rev-parse", "HEAD"]),
        "branch": git_value(["branch", "--show-current"]),
        "identity": collect_identity(version),
        "profile": args.profile,
        "commands": [],
        "artifacts": [],
        "evidence": [],
        "gates": APPROVAL_GATES,
    }


def command_plan(version: str) -> str:
    lines = [
        f"Release automation plan for {version}",
        "",
        "Local commands:",
        f"  just release-plan {version}",
        f"  just release-dry-run {version} --wheel path/to/wheel.whl",
        f"  just release-candidate {version}",
        f"  just release-notes {version}",
        f"  just release-docs-validate {version}",
        f"  just release-validation-pack {version} --wheel path/to/wheel.whl",
        f"  just release-machine-plan {version} --wheel path/to/wheel.whl",
        f"  just release-report {version}",
        "",
        "Candidate phase:",
        "  - run selected local preflight profile",
        "  - create source bundle under build/release/<version>/artifacts/",
        "  - collect wheel metadata and checksums from dist/",
        "  - write build/release/<version>/release-state.json",
        "",
        "Machine validation phase:",
        f"  just release-machine-validate {version} --wheel path/to/wheel.whl --profile rc",
        "",
        "Target machine classes:",
    ]
    for machine in machine_classes(version):
        required = machine["required_for_rc"]
        profiles = ", ".join(machine["profiles"])
        lines.append(f"  - {machine['class']}: required={required}, profiles={profiles}")
        if machine.get("exception"):
            lines.append(f"    exception: {machine['exception']}")
    lines.extend(
        [
            "",
            "Approval gates:",
            "  - version identity review",
            "  - physical-machine validation acceptance",
            "  - release notes and known issues approval",
            "  - TestPyPI rehearsal approval",
            "  - publication approval for tag/upload/publish commands",
            "",
            "This first automation slice does not tag, upload, publish, push, or mutate GitHub.",
        ]
    )
    return "\n".join(lines)


def copy_pack_file(src: Path, dst_root: Path, rel: Path | None = None) -> None:
    rel = rel or src.relative_to(ROOT)
    dst = dst_root / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)


def write_pack_scripts(pack_root: Path, version: str, wheels: list[Path]) -> None:
    if not wheels:
        raise ValueError("validation pack requires at least one wheel")
    wheel_rel = Path("wheels") / wheels[0].name

    validate_sh = f"""#!/usr/bin/env sh
set -eu

profile="${{1:-rc}}"
case "$profile" in
    quick|rc|full) ;;
    *)
        echo "usage: $0 [quick|rc|full]" >&2
        exit 2
        ;;
esac

python_bin="${{PYTHON:-python3}}"
machine_id="${{DATOVIZ_RELEASE_MACHINE_ID:-}}"
if [ -z "$machine_id" ]; then
    machine_id="$("$python_bin" - <<'PY'
import platform
import socket
host = socket.gethostname().split('.')[0] or 'machine'
system = platform.system().lower() or 'unknown'
arch = platform.machine().lower() or 'unknown'
print(f"{{host}}-{{system}}-{{arch}}")
PY
)"
fi

exec "$python_bin" tools/release_automation.py machine-validate "{version}" \\
    --wheel "{wheel_rel.as_posix()}" \\
    --profile "$profile" \\
    --machine-id "$machine_id" \\
    --output-dir "evidence/$machine_id"
"""
    path = pack_root / "validate.sh"
    path.write_text(validate_sh, encoding="utf8")
    path.chmod(0o755)

    for profile in ("quick", "rc", "full"):
        wrapper = f"""#!/usr/bin/env sh
set -eu
exec "$(dirname "$0")/validate.sh" {profile}
"""
        wrapper_path = pack_root / f"validate-{profile}.sh"
        wrapper_path.write_text(wrapper, encoding="utf8")
        wrapper_path.chmod(0o755)

    archive_sh = """#!/usr/bin/env sh
set -eu

machine_id="${1:-${DATOVIZ_RELEASE_MACHINE_ID:-}}"
if [ -z "$machine_id" ]; then
    count=$(find evidence -mindepth 1 -maxdepth 1 -type d 2>/dev/null | wc -l | tr -d ' ')
    if [ "$count" = "1" ]; then
        machine_id=$(basename "$(find evidence -mindepth 1 -maxdepth 1 -type d)")
    else
        echo "usage: $0 <machine-id>" >&2
        echo "found $count evidence directories under ./evidence" >&2
        exit 2
    fi
fi

evidence_dir="evidence/$machine_id"
if [ ! -f "$evidence_dir/evidence.json" ]; then
    echo "missing $evidence_dir/evidence.json" >&2
    exit 2
fi

archive="evidence-$machine_id.tar.gz"
tar -czf "$archive" "$evidence_dir"
echo "$archive"
"""
    archive_path = pack_root / "archive-evidence.sh"
    archive_path.write_text(archive_sh, encoding="utf8")
    archive_path.chmod(0o755)

    validate_ps1 = f"""param(
    [ValidateSet("quick", "rc", "full")]
    [string]$Profile = "rc",
    [string]$MachineId = $env:DATOVIZ_RELEASE_MACHINE_ID,
    [string]$Python = "python"
)

if (-not $MachineId) {{
    $hostName = ([System.Net.Dns]::GetHostName()).Split(".")[0]
    $system = [System.Environment]::OSVersion.Platform.ToString().ToLowerInvariant()
    $arch = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant()
    $MachineId = "$hostName-$system-$arch"
}}

& $Python tools/release_automation.py machine-validate "{version}" `
    --wheel "{wheel_rel.as_posix()}" `
    --profile $Profile `
    --machine-id $MachineId `
    --output-dir "evidence/$MachineId"
exit $LASTEXITCODE
"""
    (pack_root / "validate.ps1").write_text(validate_ps1, encoding="utf8")

    archive_ps1 = """param(
    [string]$MachineId = $env:DATOVIZ_RELEASE_MACHINE_ID
)

if (-not $MachineId) {
    $dirs = @(Get-ChildItem -Path "evidence" -Directory -ErrorAction SilentlyContinue)
    if ($dirs.Count -eq 1) {
        $MachineId = $dirs[0].Name
    } else {
        Write-Error "usage: ./archive-evidence.ps1 -MachineId <machine-id>; found $($dirs.Count) evidence directories"
        exit 2
    }
}

$EvidenceDir = Join-Path "evidence" $MachineId
$EvidenceJson = Join-Path $EvidenceDir "evidence.json"
if (-not (Test-Path $EvidenceJson)) {
    Write-Error "missing $EvidenceJson"
    exit 2
}

$Archive = "evidence-$MachineId.tar.gz"
tar -czf $Archive $EvidenceDir
Write-Output $Archive
"""
    (pack_root / "archive-evidence.ps1").write_text(archive_ps1, encoding="utf8")


def write_pack_readme(
    pack_root: Path, version: str, wheels: list[Path], pack_manifest: dict[str, Any]
) -> None:
    wheel_list = "\n".join(f"- `{wheel.name}`" for wheel in wheels)
    readme = f"""# Datoviz {version} Validation Pack

This pack validates Datoviz release artifacts on a physical machine and writes evidence under
`evidence/<machine-id>/`.

## Artifacts

{wheel_list}

## macOS/Linux

```sh
./validate-quick.sh
./validate-rc.sh
./validate-full.sh
```

or:

```sh
./validate.sh rc
```

Set `PYTHON=/path/to/python` to choose a Python interpreter. Set
`DATOVIZ_RELEASE_MACHINE_ID=<name>` to override the generated machine id.

## Windows PowerShell

```powershell
./validate.ps1 -Profile quick
./validate.ps1 -Profile rc
./validate.ps1 -Profile full
```

## Return Evidence

After validation, copy back:

```text
evidence/<machine-id>/
```

or create a portable archive:

```sh
./archive-evidence.sh <machine-id>
```

On Windows PowerShell:

```powershell
./archive-evidence.ps1 -MachineId <machine-id>
```

The pack manifest is `release-pack.json`. The selected artifact checksums are:

```json
{json.dumps(pack_manifest["artifacts"], indent=2, sort_keys=True)}
```
"""
    (pack_root / "README.md").write_text(readme, encoding="utf8")


def make_tarball(source_dir: Path, archive: Path) -> None:
    if archive.exists():
        archive.unlink()
    with tarfile.open(archive, "w:gz") as tar:
        tar.add(source_dir, arcname=source_dir.name)


def validation_pack(args: argparse.Namespace) -> int:
    version = args.version
    out_dir = args.output_dir or state_dir(version) / "validation-pack"
    pack_root = out_dir / f"datoviz-{version}-validation"
    archive = out_dir / f"datoviz-{version}-validation.tar.gz"

    wheels = args.wheel or sorted(DEFAULT_DIST_DIR.glob(f"datoviz-{version}-*.whl"))
    if not wheels:
        raise RuntimeError("no wheel selected; pass --wheel or build a matching wheel in dist/")

    resolved_wheels = []
    for wheel in wheels:
        resolved = wheel if wheel.is_absolute() else ROOT / wheel
        if not resolved.is_file():
            raise FileNotFoundError(f"wheel not found: {relpath(resolved)}")
        if version not in resolved.name:
            raise RuntimeError(f"wheel name does not contain release version {version}: {resolved.name}")
        resolved_wheels.append(resolved)

    if args.dry_run:
        print(f"Would create validation pack at {relpath(archive)}")
        for wheel in resolved_wheels:
            print(f"Would include wheel: {relpath(wheel)}")
        return 0

    if pack_root.exists():
        shutil.rmtree(pack_root)
    pack_root.mkdir(parents=True, exist_ok=True)
    (pack_root / "wheels").mkdir(parents=True, exist_ok=True)

    copied_wheels = []
    for wheel in resolved_wheels:
        dst = pack_root / "wheels" / wheel.name
        shutil.copy2(wheel, dst)
        copied_wheels.append(dst)

    copy_pack_file(ROOT / "tools" / "release_automation.py", pack_root)
    for rel in (
        Path("tools/release_wheels/check_wheel.py"),
        Path("tools/release_wheels/inspect_wheel.py"),
        Path("tools/release_wheels/audit_wheel.py"),
        Path("tools/release_wheels/audit_runtime.py"),
        Path("tools/release_wheels/requirements-audit.txt"),
        Path("tools/release_wheels/interactive.py"),
        Path("tools/release_wheels/operators.py"),
        Path("tools/release_wheels/operator_worker.py"),
        Path("tools/release_wheels/stage_source.py"),
        Path("tools/release_wheels/conformance.py"),
        Path("tools/release_wheels/runtime_policy_probe.c"),
    ):
        copy_pack_file(ROOT / rel, pack_root, rel)
    # Export the complete backend import closure as new audit helpers are added.
    backend = ROOT / "tools/datoviz_build_backend"
    for path in sorted(backend.iterdir()):
        if path.is_file() and path.suffix in {".py", ".json"}:
            copy_pack_file(path, pack_root, path.relative_to(ROOT))
    from tools.datoviz_build_backend.license_payload import package_license_paths

    for source, relative in package_license_paths(ROOT):
        copy_pack_file(source, pack_root, relative)
    copy_pack_file(ROOT / "pyproject.toml", pack_root)

    pack_manifest = {
        "schema": "datoviz.release-validation-pack.v1",
        "version": version,
        "tag": f"v{version}",
        "created_at_utc": utc_now(),
        "commit": git_value(["rev-parse", "HEAD"]),
        "branch": git_value(["branch", "--show-current"]),
        "profiles": sorted(VALIDATION_PROFILES),
        "artifacts": [artifact_record(path, "wheel") for path in copied_wheels],
        "commands": {
            "unix": ["./validate-quick.sh", "./validate-rc.sh", "./validate-full.sh"],
            "archive_unix": ["./archive-evidence.sh <machine-id>"],
            "powershell": [
                "./validate.ps1 -Profile quick",
                "./validate.ps1 -Profile rc",
                "./validate.ps1 -Profile full",
            ],
            "archive_powershell": ["./archive-evidence.ps1 -MachineId <machine-id>"],
        },
    }
    (pack_root / "release-pack.json").write_text(
        json.dumps(pack_manifest, indent=2, sort_keys=True) + "\n",
        encoding="utf8",
    )
    write_pack_scripts(pack_root, version, copied_wheels)
    write_pack_readme(pack_root, version, copied_wheels, pack_manifest)
    make_tarball(pack_root, archive)

    state = state_or_new(version)
    artifacts = [
        artifact for artifact in state.get("artifacts", []) if artifact.get("path") != relpath(archive)
    ]
    artifacts.append(artifact_record(archive, "validation-pack"))
    state["artifacts"] = artifacts
    state["updated_at_utc"] = utc_now()
    save_state(version, state)

    print(relpath(archive))
    print(f"Wrote {relpath(state_path(version))}")
    return 0


def ingest_evidence(args: argparse.Namespace) -> int:
    version = args.version
    source = args.path if args.path.is_absolute() else ROOT / args.path
    target_root = state_dir(version) / "evidence"

    imported: list[dict[str, str]] = []

    def ingest_from_dir(root: Path) -> None:
        dirs = find_evidence_dirs(root)
        if not dirs:
            raise FileNotFoundError(f"no evidence.json found under {root}")
        for evidence_dir in dirs:
            evidence = read_evidence_dir(evidence_dir)
            machine_id, profile = validate_evidence_for_ingest(
                evidence, version, force=args.force
            )
            dst = target_root / machine_id
            copy_evidence_dir(evidence_dir, dst, replace=args.replace)
            imported.append(
                {
                    "machine_id": machine_id,
                    "profile": profile,
                    "source": relpath(evidence_dir),
                    "destination": relpath(dst),
                }
            )

    if source.is_file() and tarfile.is_tarfile(source):
        with tempfile.TemporaryDirectory(prefix="datoviz-evidence-") as tmp:
            tmp_path = Path(tmp)
            safe_extract_tar(source, tmp_path)
            ingest_from_dir(tmp_path)
    elif source.is_dir():
        ingest_from_dir(source)
    else:
        raise FileNotFoundError(f"evidence path not found or unsupported: {source}")

    update_state_evidence(version)
    if not state_path(version).is_file():
        state = state_or_new(version)
        state["evidence"] = discover_evidence(version)
        state["updated_at_utc"] = utc_now()
        save_state(version, state)

    for item in imported:
        print(
            f"ingested {item['machine_id']} profile={item['profile']} "
            f"-> {item['destination']}"
        )
    return 0


def machine_validate(args: argparse.Namespace) -> int:
    version = args.version
    profile = VALIDATION_PROFILES[args.profile]
    machine_id = args.machine_id or f"{platform.system().lower()}-{platform.machine().lower()}"
    evidence_dir = args.output_dir or state_dir(version) / "evidence" / machine_id
    log_dir = evidence_dir / "logs"
    work_dir = args.work_dir
    if work_dir is not None and not work_dir.is_absolute():
        work_dir = ROOT / work_dir

    wheel = args.wheel
    if wheel is None:
        wheels = sorted(DEFAULT_DIST_DIR.glob(f"datoviz-{version}-*.whl"))
        if len(wheels) == 1:
            wheel = wheels[0]
        else:
            wheels_text = ", ".join(relpath(path) for path in wheels) or "none"
            raise RuntimeError(
                "pass --wheel explicitly; "
                f"found {len(wheels)} wheel(s) matching version {version}: {wheels_text}"
            )
    if not wheel.is_absolute():
        wheel = ROOT / wheel

    if args.dry_run:
        print(f"Dry run for machine validation {version} on {machine_id} ({args.profile})")
    else:
        log_dir.mkdir(parents=True, exist_ok=True)
        evidence_dir.mkdir(parents=True, exist_ok=True)

    environment = environment_metadata(version, machine_id, wheel)
    if not args.dry_run:
        (evidence_dir / "environment.json").write_text(
            json.dumps(environment, indent=2, sort_keys=True) + "\n",
            encoding="utf8",
        )

    evidence: dict[str, Any] = {
        "schema": "datoviz.release-evidence.v1",
        "version": version,
        "machine_id": machine_id,
        "profile": args.profile,
        "profile_description": profile["description"],
        "started_at_utc": utc_now(),
        "artifact_checksums": {
            "wheel": artifact_record(wheel, "wheel") if wheel.is_file() else None,
        },
        "environment": relpath(evidence_dir / "environment.json"),
        "results": [],
        "captures": [],
        "skips": [],
        "warnings": [],
        "failures": [],
    }

    if not wheel.is_file():
        failure = f"wheel not found: {relpath(wheel)}"
        evidence["failures"].append({"status": "fail", "message": failure})
        print(failure, file=sys.stderr)
    else:
        for index, entry in enumerate(profile["commands"], start=1):
            argv = validation_command(entry, wheel, work_dir)
            record = run_command(argv, log_dir=log_dir, index=index, dry_run=args.dry_run)
            evidence["results"].append(record)
            diagnostics = list(record.get("diagnostics") or [])
            diagnostic_errors = [item for item in diagnostics if item.get("severity") == "error"]
            diagnostic_warnings = [
                item for item in diagnostics if item.get("severity") == "warning"
            ]
            for warning in diagnostic_warnings:
                evidence["warnings"].append(
                    {
                        "status": "warning",
                        "argv": record.get("argv"),
                        "log": record.get("log"),
                        "diagnostic": warning,
                    }
                )
            if record.get("returncode") not in (0, None) or diagnostic_errors:
                evidence["failures"].append(
                    {
                        "status": "fail",
                        "argv": record.get("argv"),
                        "log": record.get("log"),
                        "returncode": record.get("returncode"),
                        "diagnostics": diagnostic_errors,
                    }
                )
                if not args.keep_going:
                    break

    evidence["finished_at_utc"] = utc_now()
    if args.dry_run:
        evidence["status"] = "dry-run"
        print("Dry run did not write evidence.")
        return 0
    evidence["status"] = "fail" if evidence["failures"] else "pass"

    failures_lines = []
    if evidence["failures"]:
        failures_lines.append(f"# Failures for {version} on {machine_id}\n")
        for failure in evidence["failures"]:
            if "message" in failure:
                failures_lines.append(f"- {failure['message']}")
            else:
                argv = " ".join(failure.get("argv", []))
                diagnostics = failure.get("diagnostics") or []
                if diagnostics:
                    details = "; ".join(item.get("text", "") for item in diagnostics[:3])
                    failures_lines.append(
                        f"- `{argv}` produced error diagnostics: {details} "
                        f"(log: `{failure.get('log')}`)"
                    )
                    continue
                failures_lines.append(
                    f"- `{argv}` returned {failure.get('returncode')} "
                    f"(log: `{failure.get('log')}`)"
                )
    else:
        failures_lines.append(f"# Failures for {version} on {machine_id}\n")
        failures_lines.append("No failures recorded.")

    (evidence_dir / "failures.md").write_text("\n".join(failures_lines) + "\n", encoding="utf8")
    (evidence_dir / "evidence.json").write_text(
        json.dumps(evidence, indent=2, sort_keys=True) + "\n",
        encoding="utf8",
    )
    update_state_evidence(version)
    print(f"Wrote {relpath(evidence_dir / 'evidence.json')}")
    return 1 if evidence["status"] == "fail" else 0


def candidate(args: argparse.Namespace) -> int:
    version = args.version
    sdir = state_dir(version)
    log_dir = sdir / "logs"
    artifact_dir = args.artifact_dir or sdir / "artifacts"

    if args.dry_run:
        print(f"Dry run for release candidate {version}")
    else:
        log_dir.mkdir(parents=True, exist_ok=True)
        artifact_dir.mkdir(parents=True, exist_ok=True)

    state = initial_state(version, args)
    commands = PREFLIGHT_PROFILES[args.profile]
    failures = 0

    for index, argv in enumerate(commands, start=1):
        record = run_command(argv, log_dir=log_dir, index=index, dry_run=args.dry_run)
        state["commands"].append(record)
        if record.get("returncode") not in (0, None):
            failures += 1
            break

    if not args.skip_source:
        source_cmd = [
            sys.executable,
            "tools/release_source_bundle.py",
            version,
            "--output-dir",
            relpath(artifact_dir),
        ]
        record = run_command(
            source_cmd,
            log_dir=log_dir,
            index=len(state["commands"]) + 1,
            dry_run=args.dry_run,
        )
        state["commands"].append(record)
        if record.get("returncode") not in (0, None):
            failures += 1
        elif not args.dry_run:
            archive = artifact_dir / f"datoviz-{version}-source.tar.gz"
            if archive.is_file():
                state["artifacts"].append(artifact_record(archive, "source-bundle"))

    if not args.dry_run:
        state["artifacts"].extend(discover_wheels(args.dist_dir))
        state["artifacts"].extend(discover_release_notes(version))
        if args.conformance_report:
            report_path = (
                args.conformance_report
                if args.conformance_report.is_absolute()
                else ROOT / args.conformance_report
            )
            state["artifacts"].append(artifact_record(report_path, "conformance-report"))
        if getattr(args, "binary_audit", None):
            state["artifacts"].append(artifact_record(args.binary_audit, "binary-audit"))
        state["evidence"] = discover_evidence(version)
        state["updated_at_utc"] = utc_now()
        state["status"] = "fail" if failures else "candidate"
        save_state(version, state)
        print(f"Wrote {relpath(state_path(version))}")
    else:
        print("Dry run did not write release state.")

    return 1 if failures else 0


def render_report_text(analysis: dict[str, Any]) -> str:
    version = analysis["version"]
    state = analysis["state"]
    artifacts = analysis["artifacts"]
    commands = analysis["commands"]
    evidence = analysis["evidence"]
    failed_evidence = analysis["failed_evidence"]
    matrix = analysis["matrix"]
    missing_required = analysis["missing_required"]
    changed = analysis["changed_artifacts"]
    missing = analysis["missing_artifacts"]
    version_mismatch = analysis["version_mismatch_artifacts"]

    lines = [
        f"# Datoviz Release Report: {version}",
        "",
        f"- State: `{relpath(state_path(version))}`",
        f"- Commit: `{state.get('commit', '')}`",
        f"- Branch: `{state.get('branch', '')}`",
        f"- Status: `{state.get('status', 'unknown')}`",
        "",
    ]
    if analysis.get("communication"):
        lines.extend(render_communication_lines(analysis["communication"]))
        lines.append("")
    lines.append("## Identity")
    identity = state.get("identity", {})
    for key in ("requested", "tag", "pyproject", "citation", "c_header", "status"):
        lines.append(f"- {key}: `{identity.get(key, '')}`")
    for mismatch in identity.get("mismatches", []):
        lines.append(f"- mismatch: {mismatch}")

    lines.extend(["", "## Commands"])
    if commands:
        for record in commands:
            argv = " ".join(record.get("argv", []))
            lines.append(f"- `{record.get('status', 'unknown')}` `{argv}`")
    else:
        lines.append("- missing: no command records")

    lines.extend(["", "## Artifacts"])
    if artifacts:
        for artifact in artifacts:
            name = artifact.get("name", "")
            kind = artifact.get("kind", "")
            size = artifact.get("bytes", 0)
            digest = str(artifact.get("sha256", ""))[:16]
            artifact_path = artifact.get("path")
            if artifact_path in missing:
                status = "missing"
            elif artifact_path in changed:
                status = "changed"
            elif artifact_path in version_mismatch:
                status = "version-mismatch"
            elif artifact_path in analysis.get("changed_editorial", []):
                status = "editorial-changed"
            else:
                status = "recorded"
            lines.append(f"- {status}: `{name}` ({kind}, {size} bytes, sha256 {digest}...)")
    else:
        lines.append("- missing: no artifacts recorded")

    lines.extend(["", "## Evidence"])
    if evidence:
        for item in evidence:
            machine = item.get("machine_id", item.get("path", "unknown"))
            profile = item.get("profile", "unknown")
            status = item.get("status", "unknown")
            failures = item.get("failures") or []
            suffix = f", failures={len(failures)}" if failures else ""
            machine_class = evidence_class(item)
            lines.append(f"- `{status}` {machine} class={machine_class} profile={profile}{suffix}")
    else:
        lines.append("- missing: no physical-machine evidence ingested")

    campaign = analysis["conformance_campaign"]
    lines.extend(["", "## Cross-Platform Conformance Campaign"])
    lines.append(f"- status: `{campaign.get('status', 'missing')}`")
    lines.append(f"- detail: {campaign.get('detail', '-')}")
    if campaign.get("wheel_run_id"):
        lines.append(f"- wheel run: `{campaign['wheel_run_id']}`")
        lines.append(f"- wheel commit: `{campaign.get('artifact_commit', '')}`")
        lines.append(f"- validator commit: `{campaign.get('validator_commit', '')}`")
        lines.append(f"- machines: {', '.join(campaign.get('machines', []))}")

    lines.extend(["", "## Legacy Physical Evidence Matrix"])
    if campaign.get("status") == "pass":
        lines.append("- informational only; the accepted campaign above is authoritative for RC gates")
    for row in matrix:
        profiles = ", ".join(row["profiles"]) if row["profiles"] else "-"
        machines = ", ".join(row["machines"]) if row["machines"] else "-"
        lines.append(
            f"- `{row['status']}` {row['class']} required={row['required_for_rc']} "
            f"profiles={profiles} machines={machines}"
        )

    lines.extend(["", "## Gates"])
    for gate in gate_rows(analysis):
        lines.append(f"- `{gate['status']}` {gate['id']}: {gate['detail']}")

    if missing or changed or version_mismatch:
        lines.extend(["", "## Artifact Drift"])
        for path in missing:
            lines.append(f"- missing: `{path}`")
        for path in changed:
            lines.append(f"- changed checksum: `{path}`")
        for path in version_mismatch:
            lines.append(f"- version mismatch: `{path}`")

    if failed_evidence:
        lines.extend(["", "## Evidence Failures"])
        for item in failed_evidence:
            machine = item.get("machine_id", item.get("path", "unknown"))
            for failure in item.get("failures") or []:
                if "message" in failure:
                    lines.append(f"- {machine}: {failure['message']}")
                else:
                    argv = " ".join(failure.get("argv", []))
                    lines.append(f"- {machine}: `{argv}` returned {failure.get('returncode')}")

    if missing_required:
        lines.extend(["", "## Missing Required Machines"])
        for row in missing_required:
            lines.append(f"- {row['class']}: {row['proof']}")

    lines.extend(["", "## Next Actions"])
    for action in next_actions(analysis):
        lines.append(f"- {action}")

    return "\n".join(lines)


def report(args: argparse.Namespace) -> int:
    version = args.version
    analysis = release_analysis(version)
    missing_required = analysis["missing_required"]
    changed = analysis["changed_artifacts"]
    missing = analysis["missing_artifacts"]
    version_mismatch = analysis["version_mismatch_artifacts"]
    failed_evidence = analysis["failed_evidence"]

    output = render_report_text(analysis)
    if args.write_artifacts:
        generated = write_release_artifacts(version, output)
        for artifact in generated:
            print(f"wrote {artifact['kind']}: {artifact['path']}")
    if args.output:
        output_path = args.output
        if not output_path.is_absolute():
            output_path = ROOT / output_path
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(output + "\n", encoding="utf8")
        print(relpath(output_path))
    else:
        print(output)
    strict_matrix_fail = args.strict_matrix and bool(missing_required)
    return 1 if missing or changed or version_mismatch or failed_evidence or strict_matrix_fail else 0


def gates(args: argparse.Namespace) -> int:
    analysis = release_analysis(args.version)
    generated: list[dict[str, Any]] = []
    if args.write_artifacts:
        generated = write_release_artifacts(args.version, render_report_text(analysis))
        analysis = release_analysis(args.version)

    rows = gate_rows(analysis)
    lines = [f"# Datoviz Release Gates: {args.version}", ""]
    for row in rows:
        lines.append(f"- `{row['status']}` {row['id']}: {row['detail']}")

    lines.extend(["", "## Next Actions"])
    for action in next_actions(analysis):
        lines.append(f"- {action}")

    output = "\n".join(lines)
    print(output)
    if generated:
        for artifact in generated:
            print(f"wrote {artifact['kind']}: {artifact['path']}")

    failing = [row for row in rows if row["status"] == "fail"]
    missing_required = [row for row in rows if row["id"] == "machine_matrix" and row["status"] == "missing"]
    return 1 if failing or (args.strict_matrix and missing_required) else 0


def state_artifact_paths(
    state: dict[str, Any], *, kinds: set[str] | None = None, existing_only: bool = True
) -> list[Path]:
    paths = []
    for artifact in state.get("artifacts", []):
        if kinds is not None and artifact.get("kind") not in kinds:
            continue
        path = ROOT / str(artifact.get("path", ""))
        if existing_only and not path.is_file():
            continue
        paths.append(path)
    return paths


def require_rehearsal_ready(version: str, *, allow_incomplete: bool) -> dict[str, Any]:
    analysis = release_analysis(version)
    blockers = rehearsal_blockers(analysis)
    if blockers and not allow_incomplete:
        lines = "\n".join(f"- {blocker}" for blocker in blockers)
        raise RuntimeError(
            "release rehearsal gates are not satisfied; rerun with --allow-incomplete to bypass:\n"
            + lines
        )
    return analysis


def run_checked(argv: list[str], *, dry_run: bool) -> int:
    print("+ " + " ".join(argv))
    if dry_run:
        return 0
    return subprocess.call(argv, cwd=ROOT)


def update_publication_state(version: str, key: str, data: dict[str, Any]) -> None:
    state = state_or_new(version)
    publication = dict(state.get("publication", {}))
    publication[key] = {"updated_at_utc": utc_now(), **data}
    state["publication"] = publication
    state["updated_at_utc"] = utc_now()
    save_state(version, state)


def require_confirmed(action: str, *, confirm: str, dry_run: bool) -> None:
    if not dry_run and confirm != "yes":
        raise RuntimeError(f"refusing {action} without --confirm yes")


def require_release_ready(version: str, *, allow_incomplete: bool) -> dict[str, Any]:
    analysis = release_analysis(version)
    blockers = rehearsal_blockers(analysis)
    if blockers and not allow_incomplete:
        lines = "\n".join(f"- {blocker}" for blocker in blockers)
        raise RuntimeError(
            "release publication gates are not satisfied; rerun with --allow-incomplete to bypass:\n"
            + lines
        )
    return analysis


def require_clean_publication_worktree(*, allow_dirty: bool) -> None:
    if allow_dirty:
        return
    status = git_value(["status", "--short"])
    if status:
        raise RuntimeError("worktree is dirty; rerun with --allow-dirty to bypass:\n" + status)


def require_state_commit(state: dict[str, Any], *, allow_commit_mismatch: bool) -> None:
    if allow_commit_mismatch:
        return
    expected = str(state.get("commit", ""))
    current = git_value(["rev-parse", "HEAD"])
    if expected and current and expected != current:
        raise RuntimeError(f"release state commit {expected} does not match HEAD {current}")


def is_prerelease_version(version: str) -> bool:
    return bool(re.search(r"(a|b|rc|dev)", version))


def require_final_version(version: str, *, allow_prerelease: bool) -> None:
    if is_prerelease_version(version) and not allow_prerelease:
        raise RuntimeError(f"{version} looks like a prerelease; rerun with --allow-prerelease")


def require_publication_state(
    state: dict[str, Any], key: str, allowed_statuses: set[str], *, allow_incomplete: bool
) -> dict[str, Any]:
    publication = state.get("publication", {})
    item = publication.get(key, {})
    status = str(item.get("status", "missing"))
    if status not in allowed_statuses and not allow_incomplete:
        allowed = ", ".join(sorted(allowed_statuses))
        raise RuntimeError(f"publication state {key}={status!r}; expected one of: {allowed}")
    return item


def testpypi(args: argparse.Namespace) -> int:
    require_confirmed("TestPyPI upload", confirm=args.confirm, dry_run=args.dry_run)

    analysis = require_rehearsal_ready(args.version, allow_incomplete=args.allow_incomplete)
    wheels = state_artifact_paths(analysis["state"], kinds={"wheel"})
    if args.dist_dir:
        dist_dir = args.dist_dir if args.dist_dir.is_absolute() else ROOT / args.dist_dir
        wheels.extend(sorted(dist_dir.glob(f"datoviz-{args.version}-*.whl")))
    wheels = sorted({path.resolve() for path in wheels})
    if not wheels:
        raise RuntimeError("no wheel artifacts available for TestPyPI rehearsal")

    if not args.skip_twine_check:
        rc = run_checked([sys.executable, "-m", "twine", "check", *map(os.fspath, wheels)], dry_run=args.dry_run)
        if rc != 0:
            return rc

    upload_cmd = [
        sys.executable,
        "-m",
        "twine",
        "upload",
        "--repository",
        "testpypi",
        *map(os.fspath, wheels),
    ]
    rc = run_checked(upload_cmd, dry_run=args.dry_run)
    if rc != 0:
        return rc

    if not args.dry_run:
        update_publication_state(
            args.version,
            "testpypi",
            {
                "status": "uploaded",
                "artifacts": [relpath(path) for path in wheels],
            },
        )
    return 0


def github_draft(args: argparse.Namespace) -> int:
    require_confirmed("GitHub draft mutation", confirm=args.confirm, dry_run=args.dry_run)

    analysis = require_rehearsal_ready(args.version, allow_incomplete=args.allow_incomplete)
    state = analysis["state"]
    waived = communication_waived(args)
    comm = require_communication_ready(
        state, args.version, COMMUNICATION_ITEMS, allow_incomplete=waived
    )
    tag = state.get("tag", f"v{args.version}")
    approved_release = comm.get("github_release") if comm.get("status") != "missing" else None
    if not args.allow_missing_tag and git_value(["rev-parse", "-q", "--verify", f"refs/tags/{tag}"]) == "":
        raise RuntimeError(f"local tag is missing: {tag}; rerun with --allow-missing-tag to bypass")
    if approved_release and not waived:
        # GitHub ignores --target when the tag exists, so the tag itself must be the target.
        require_tag_at_target(str(tag), str(approved_release["target"]))

    note_paths = state_artifact_paths(state, kinds={"release-notes"})
    report_paths = state_artifact_paths(state, kinds={"release-report"})
    notes_file = args.notes_file
    if notes_file is None and approved_release and approved_release["body"].get("exists"):
        notes_file = Path(approved_release["body"]["path"])
    if notes_file is None:
        notes_file = note_paths[0] if note_paths else report_paths[0] if report_paths else None
    if notes_file is None:
        raise RuntimeError("no release notes or release report artifact available for GitHub draft")
    if not notes_file.is_absolute():
        notes_file = ROOT / notes_file
    if not waived:
        require_github_action_content(comm, draft=True, notes_file=notes_file)
        approved_release = comm["github_release"]

    if approved_release and approved_release["asset_records"]:
        assets = [ROOT / str(asset["path"]) for asset in approved_release["asset_records"]]
    else:
        assets = state_artifact_paths(
            state,
            kinds={"wheel", "source-bundle", "validation-pack", "release-report", "checksum"},
        )
    title = str(tag)
    if approved_release and approved_release["title"]:
        title = str(approved_release["title"])
    prerelease = (
        bool(approved_release["prerelease"])
        if approved_release and isinstance(approved_release["prerelease"], bool)
        else is_prerelease_version(args.version)
    )
    target = ""
    if approved_release and approved_release["target"]:
        target = str(approved_release["target"])
    if not assets:
        raise RuntimeError("no release assets available for GitHub draft")

    if command_exists("gh") is None and not args.dry_run:
        raise RuntimeError("gh is required for GitHub draft release automation")

    existing = (
        github_release_view(str(tag)) if command_exists("gh") and not args.dry_run else None
    )
    require_existing_release_compatible(
        existing,
        {a["name"] for a in approved_release["asset_records"]}
        if approved_release and not waived else None,
    )
    frozen = None
    if not waived:
        # From here on gh reads verified private copies, never the mutable working files.
        frozen = FrozenGithubInputs(
            (notes_file, approved_release["body_sha256"]), approved_release["asset_records"]
        )
    try:
        return _github_draft_commands(args, state, comm, tag, title, target, prerelease, existing,
                                      notes_file, assets, frozen)
    finally:
        if frozen is not None:
            frozen.close()


def _github_draft_commands(args, state, comm, tag, title, target, prerelease, existing,
                           notes_file, assets, frozen) -> int:
    """Run the gh mutations for github_draft on frozen inputs when approval is enforced."""
    source_notes, source_assets = notes_file, assets
    if frozen is not None:
        notes_file, assets = frozen.notes_file, frozen.assets
    if existing is not None:
        edit_cmd = [
            "gh",
            "release",
            "edit",
            str(tag),
            "--draft",
            "--title",
            title,
            "--notes-file",
            os.fspath(notes_file),
        ]
        if target:
            edit_cmd.extend(["--target", target])
        if prerelease:
            edit_cmd.append("--prerelease")
        rc = run_checked(
            edit_cmd,
            dry_run=args.dry_run,
        )
        if rc != 0:
            return rc
    else:
        create_cmd = [
            "gh",
            "release",
            "create",
            str(tag),
            "--draft",
            "--title",
            title,
            "--notes-file",
            os.fspath(notes_file),
        ]
        if target:
            create_cmd.extend(["--target", target])
        if prerelease:
            create_cmd.append("--prerelease")
        rc = run_checked(
            create_cmd,
            dry_run=args.dry_run,
        )
        if rc != 0:
            return rc

    rc = run_checked(
        ["gh", "release", "upload", str(tag), *map(os.fspath, assets), "--clobber"],
        dry_run=args.dry_run,
    )
    if rc != 0:
        return rc

    if not args.dry_run:
        update_publication_state(
            args.version,
            "github_draft",
            {
                "status": "drafted",
                "tag": str(tag),
                "notes_file": relpath(source_notes),
                "assets": [relpath(path) for path in source_assets],
                "communication_content": github_release_content(comm),
            },
        )
    return 0


def create_tag(args: argparse.Namespace) -> int:
    require_confirmed("tag creation", confirm=args.confirm, dry_run=args.dry_run)
    analysis = require_release_ready(args.version, allow_incomplete=args.allow_incomplete)
    state = analysis["state"]
    comm = require_communication_ready(
        state, args.version, COMMUNICATION_ITEMS, allow_incomplete=communication_waived(args)
    )
    require_clean_publication_worktree(allow_dirty=args.allow_dirty)
    require_state_commit(state, allow_commit_mismatch=args.allow_commit_mismatch)

    tag = str(state.get("tag", f"v{args.version}"))
    # Tag the approved target (the frozen source commit), never an unrelated HEAD.
    target = str((comm.get("github_release") or {}).get("target") or state.get("commit") or "")
    tag_exists = git_value(["rev-parse", "-q", "--verify", f"refs/tags/{tag}"]) != ""
    if tag_exists and not args.allow_existing:
        raise RuntimeError(f"tag already exists: {tag}")
    if tag_exists:
        require_tag_at_target(tag, target)
        print(f"tag already exists: {tag}")
        return 0

    tag_cmd = ["git", "tag", "-a", tag, "-m", tag]
    if target:
        tag_cmd.append(target)
    return run_checked(tag_cmd, dry_run=args.dry_run)


def pypi(args: argparse.Namespace) -> int:
    require_confirmed("PyPI upload", confirm=args.confirm, dry_run=args.dry_run)
    require_final_version(args.version, allow_prerelease=args.allow_prerelease)
    analysis = require_release_ready(args.version, allow_incomplete=args.allow_incomplete)
    state = analysis["state"]
    require_communication_ready(
        state, args.version, COMMUNICATION_ITEMS, allow_incomplete=communication_waived(args)
    )
    require_publication_state(
        state,
        "testpypi",
        {"uploaded", "validated"},
        allow_incomplete=args.allow_incomplete,
    )

    artifacts = state_artifact_paths(state, kinds={"wheel"})
    if args.dist_dir:
        dist_dir = args.dist_dir if args.dist_dir.is_absolute() else ROOT / args.dist_dir
        artifacts.extend(sorted(dist_dir.glob(f"datoviz-{args.version}-*.whl")))
        artifacts = sorted({path.resolve() for path in artifacts})
    if not artifacts:
        raise RuntimeError("no wheel artifacts available for PyPI upload")

    if not args.skip_twine_check:
        rc = run_checked([sys.executable, "-m", "twine", "check", *map(os.fspath, artifacts)], dry_run=args.dry_run)
        if rc != 0:
            return rc

    rc = run_checked([sys.executable, "-m", "twine", "upload", *map(os.fspath, artifacts)], dry_run=args.dry_run)
    if rc != 0:
        return rc

    if not args.dry_run:
        update_publication_state(
            args.version,
            "pypi",
            {
                "status": "uploaded",
                "artifacts": [relpath(path) for path in artifacts],
            },
        )
    return 0


def github_publish(args: argparse.Namespace) -> int:
    require_confirmed("GitHub release publication", confirm=args.confirm, dry_run=args.dry_run)
    analysis = require_release_ready(args.version, allow_incomplete=args.allow_incomplete)
    state = analysis["state"]
    waived = communication_waived(args)
    comm = require_communication_ready(
        state, args.version, COMMUNICATION_ITEMS, allow_incomplete=waived
    )
    require_publication_state(
        state,
        "github_draft",
        {"drafted"},
        allow_incomplete=args.allow_incomplete,
    )
    if not waived:
        require_github_action_content(comm, draft=False)
        drafted = state.get("publication", {}).get("github_draft", {}).get("communication_content")
        if drafted != github_release_content(comm):
            raise RuntimeError(
                "the existing GitHub draft was not created from the currently approved title, "
                "tag, target, body, prerelease flag, and assets; rerun github-draft first"
            )

    tag = str(state.get("tag", f"v{args.version}"))
    if command_exists("gh") is None and not args.dry_run:
        raise RuntimeError("gh is required for GitHub release publication")
    if not waived and not args.dry_run:
        approved = comm["github_release"]
        body = verified_bytes(
            ROOT / str(approved["body"]["path"]), approved["body_sha256"], "release body"
        )
        require_remote_draft_matches(
            github_release_view(tag), approved, body.decode("utf8", errors="replace")
        )

    rc = run_checked(["gh", "release", "edit", tag, "--draft=false"], dry_run=args.dry_run)
    if rc != 0:
        return rc

    if not args.dry_run:
        update_publication_state(
            args.version,
            "github_release",
            {
                "status": "published",
                "tag": tag,
                # Evidence that lets these exact identities be recorded as already published.
                "communication_identities": {
                    item["id"]: item["identity"] for item in comm.get("items", [])
                } if not waived else {},
            },
        )
    return 0


def docs_publish(args: argparse.Namespace) -> int:
    require_confirmed("documentation publication", confirm=args.confirm, dry_run=args.dry_run)
    analysis = require_release_ready(args.version, allow_incomplete=args.allow_incomplete)
    del analysis

    if args.docs_command:
        rc = run_checked(args.docs_command, dry_run=args.dry_run)
        if rc != 0:
            return rc
        if not args.dry_run:
            update_publication_state(
                args.version,
                "docs",
                {
                    "status": "published",
                    "command": args.docs_command,
                },
            )
        return 0

    print("No docs publish command configured.")
    print("Pass --command, for example: --command just --command docs-deploy")
    if not args.dry_run:
        raise RuntimeError("refusing docs publication without --command")
    return 0


def run_dry_step(name: str, argv: list[str]) -> dict[str, Any]:
    print(f"== {name}")
    print("+ " + " ".join(argv))
    result = subprocess.run(argv, cwd=ROOT, text=True, capture_output=True, check=False)
    if result.stdout:
        print(result.stdout, end="" if result.stdout.endswith("\n") else "\n")
    if result.stderr:
        print(result.stderr, end="" if result.stderr.endswith("\n") else "\n", file=sys.stderr)
    return {
        "name": name,
        "argv": argv,
        "status": "pass" if result.returncode == 0 else "fail",
        "returncode": result.returncode,
        "stdout": result.stdout,
        "stderr": result.stderr,
    }


def skipped_dry_step(name: str, reason: str) -> dict[str, Any]:
    print(f"== {name}")
    print(f"skip: {reason}")
    return {
        "name": name,
        "argv": [],
        "status": "skip",
        "returncode": None,
        "stdout": "",
        "stderr": reason,
    }


def dry_run_report_text(version: str, steps: list[dict[str, Any]]) -> str:
    lines = [
        f"# Datoviz Release Dry Run: {version}",
        "",
        "## Steps",
    ]
    for step in steps:
        lines.append(f"- `{step['status']}` {step['name']}")
        if step.get("returncode") not in (0, None):
            lines.append(f"  - return code: `{step['returncode']}`")

    failed = [step for step in steps if step["status"] == "fail"]
    skipped = [step for step in steps if step["status"] == "skip"]
    lines.extend(["", "## Next Human Actions"])
    if not state_path(version).is_file():
        lines.append(f"- Create release state with `just release-candidate {version}`.")
    if any(step["name"] == "validation-pack" and step["status"] == "skip" for step in skipped):
        lines.append("- Pass `--wheel <wheel>` or build matching wheels before validation-pack rehearsal.")
    if failed:
        lines.append("- Review failed dry-run steps and satisfy the reported gates or artifacts.")
    if not failed and not skipped:
        lines.append("- Review the dry-run output, then ask for explicit approval before any confirmed action.")
    lines.append("- Never add `--confirm yes` unless the maintainer approves that exact action.")

    if failed:
        lines.extend(["", "## Failed Step Details"])
        for step in failed:
            lines.append(f"### {step['name']}")
            stderr = str(step.get("stderr") or "").strip()
            stdout = str(step.get("stdout") or "").strip()
            if stderr:
                lines.append("```text")
                lines.append(stderr[-3000:])
                lines.append("```")
            elif stdout:
                lines.append("```text")
                lines.append(stdout[-3000:])
                lines.append("```")

    return "\n".join(lines)


def dry_run(args: argparse.Namespace) -> int:
    version = args.version
    script = [sys.executable, "tools/release_automation.py"]
    steps: list[dict[str, Any]] = []

    steps.append(run_dry_step("plan", [*script, "plan", version]))
    steps.append(
        run_dry_step(
            "candidate",
            [*script, "candidate", version, "--dry-run", "--profile", args.profile, "--skip-source"],
        )
    )
    steps.append(run_dry_step("release-notes", [*script, "release-notes", version, "--dry-run"]))
    steps.append(run_dry_step("docs-validate", [*script, "docs-validate", version, "--dry-run"]))

    if args.wheel:
        pack_cmd = [*script, "validation-pack", version, "--dry-run"]
        for wheel in args.wheel:
            pack_cmd.extend(["--wheel", os.fspath(wheel)])
        steps.append(run_dry_step("validation-pack", pack_cmd))
        plan_cmd = [*script, "machine-plan", version]
        for wheel in args.wheel:
            plan_cmd.extend(["--wheel", os.fspath(wheel)])
        steps.append(run_dry_step("machine-plan", plan_cmd))
    else:
        steps.append(skipped_dry_step("validation-pack", "no --wheel argument supplied"))
        steps.append(run_dry_step("machine-plan", [*script, "machine-plan", version]))

    has_state = state_path(version).is_file()
    if has_state:
        steps.append(run_dry_step("report", [*script, "report", version, "--strict-matrix"]))
        steps.append(run_dry_step("gates", [*script, "gates", version, "--strict-matrix"]))

        testpypi_cmd = [
            *script,
            "testpypi",
            version,
            "--dry-run",
            "--allow-incomplete",
            "--skip-twine-check",
        ]
        if args.dist_dir:
            testpypi_cmd.extend(["--dist-dir", os.fspath(args.dist_dir)])
        steps.append(run_dry_step("testpypi", testpypi_cmd))

        steps.append(
            run_dry_step(
                "github-draft",
                [
                    *script,
                    "github-draft",
                    version,
                    "--dry-run",
                    "--allow-incomplete",
                    "--allow-missing-tag",
                ],
            )
        )
        steps.append(
            run_dry_step(
                "create-tag",
                [
                    *script,
                    "create-tag",
                    version,
                    "--dry-run",
                    "--allow-incomplete",
                    "--allow-dirty",
                    "--allow-commit-mismatch",
                    "--allow-existing",
                ],
            )
        )

        pypi_cmd = [
            *script,
            "pypi",
            version,
            "--dry-run",
            "--allow-incomplete",
            "--allow-prerelease",
            "--skip-twine-check",
        ]
        if args.dist_dir:
            pypi_cmd.extend(["--dist-dir", os.fspath(args.dist_dir)])
        steps.append(run_dry_step("pypi", pypi_cmd))
        steps.append(
            run_dry_step(
                "github-publish",
                [*script, "github-publish", version, "--dry-run", "--allow-incomplete"],
            )
        )
        steps.append(
            run_dry_step(
                "docs-publish",
                [*script, "docs-publish", version, "--dry-run", "--allow-incomplete"],
            )
        )
    else:
        for name in (
            "report",
            "gates",
            "testpypi",
            "github-draft",
            "create-tag",
            "pypi",
            "github-publish",
            "docs-publish",
        ):
            steps.append(skipped_dry_step(name, "release state is missing"))

    report_text = dry_run_report_text(version, steps)
    if args.output:
        output = args.output if args.output.is_absolute() else ROOT / args.output
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(report_text + "\n", encoding="utf8")
        print(f"wrote {relpath(output)}")
    elif args.write_report:
        output = state_dir(version) / "dry-run-report.md"
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(report_text + "\n", encoding="utf8")
        print(f"wrote {relpath(output)}")

    failed = [step for step in steps if step["status"] == "fail"]
    return 1 if args.strict and failed else 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)

    plan_parser = subparsers.add_parser("plan", help="Print the release plan for a version")
    plan_parser.add_argument("version")

    dry_parser = subparsers.add_parser("dry-run", help="Run end-to-end release dry-run conductor")
    dry_parser.add_argument("version")
    dry_parser.add_argument("--wheel", type=Path, action="append", default=[])
    dry_parser.add_argument("--dist-dir", type=Path)
    dry_parser.add_argument(
        "--profile",
        choices=sorted(PREFLIGHT_PROFILES),
        default="light",
        help="candidate dry-run preflight profile",
    )
    dry_parser.add_argument("--output", type=Path)
    dry_parser.add_argument("--write-report", action="store_true")
    dry_parser.add_argument(
        "--strict",
        action="store_true",
        help="return nonzero if any dry-run step fails",
    )

    notes_parser = subparsers.add_parser("release-notes", help="Generate draft release notes")
    notes_parser.add_argument("version")
    notes_parser.add_argument("--output", type=Path)
    notes_parser.add_argument("--since-ref")
    notes_parser.add_argument("--max-commits", type=int, default=80)
    notes_parser.add_argument("--dry-run", action="store_true")

    docs_validate_parser = subparsers.add_parser(
        "docs-validate", help="Run documentation validation and record release evidence"
    )
    docs_validate_parser.add_argument("version")
    docs_validate_parser.add_argument("--output", type=Path)
    docs_validate_parser.add_argument("--file", type=Path, action="append", default=[])
    docs_validate_parser.add_argument("--lang", choices=["python", "c", "both"], default="both")
    docs_validate_parser.add_argument("--skip-api", action="store_true")
    docs_validate_parser.add_argument("--skip-doctest", action="store_true")
    docs_validate_parser.add_argument("--dry-run", action="store_true")
    docs_validate_parser.add_argument("--keep-going", action="store_true")

    candidate_parser = subparsers.add_parser(
        "candidate", help="Create local release-candidate state"
    )
    candidate_parser.add_argument("version")
    candidate_parser.add_argument(
        "--profile",
        choices=sorted(PREFLIGHT_PROFILES),
        default="rc1",
        help="local preflight profile to run before source bundle/artifact collection",
    )
    candidate_parser.add_argument("--dry-run", action="store_true")
    candidate_parser.add_argument("--skip-source", action="store_true")
    candidate_parser.add_argument("--dist-dir", type=Path, default=DEFAULT_DIST_DIR)
    candidate_parser.add_argument("--artifact-dir", type=Path)
    candidate_parser.add_argument("--binary-audit", type=Path, help="final-wheel binary audit report.json")
    candidate_parser.add_argument(
        "--conformance-report",
        type=Path,
        help="accepted hosted and physical conformance campaign report",
    )

    pack_parser = subparsers.add_parser(
        "validation-pack", help="Create a portable validation pack for physical machines"
    )
    pack_parser.add_argument("version")
    pack_parser.add_argument("--wheel", type=Path, action="append", default=[])
    pack_parser.add_argument("--output-dir", type=Path)
    pack_parser.add_argument("--dry-run", action="store_true")

    machine_plan_parser = subparsers.add_parser(
        "machine-plan", help="Print physical-machine validation actions"
    )
    machine_plan_parser.add_argument("version")
    machine_plan_parser.add_argument("--wheel", type=Path)

    ingest_parser = subparsers.add_parser(
        "ingest-evidence", help="Copy returned machine evidence into release state"
    )
    ingest_parser.add_argument("version")
    ingest_parser.add_argument("path", type=Path)
    ingest_parser.add_argument("--replace", action="store_true")
    ingest_parser.add_argument("--force", action="store_true")

    gates_parser = subparsers.add_parser("gates", help="Summarize release gates")
    gates_parser.add_argument("version")
    gates_parser.add_argument("--write-artifacts", action="store_true")
    gates_parser.add_argument(
        "--strict-matrix",
        action="store_true",
        help="return nonzero when required machine classes are missing",
    )

    testpypi_parser = subparsers.add_parser(
        "testpypi", help="Run or rehearse TestPyPI upload for release wheels"
    )
    testpypi_parser.add_argument("version")
    testpypi_parser.add_argument("--dist-dir", type=Path)
    testpypi_parser.add_argument("--confirm", default="no")
    testpypi_parser.add_argument("--dry-run", action="store_true")
    testpypi_parser.add_argument("--allow-incomplete", action="store_true")
    testpypi_parser.add_argument("--skip-twine-check", action="store_true")

    github_parser = subparsers.add_parser(
        "github-draft", help="Create or update a draft GitHub release"
    )
    github_parser.add_argument("version")
    github_parser.add_argument("--confirm", default="no")
    github_parser.add_argument("--dry-run", action="store_true")
    github_parser.add_argument("--allow-incomplete", action="store_true")
    github_parser.add_argument("--allow-missing-tag", action="store_true")
    github_parser.add_argument("--notes-file", type=Path)

    tag_parser = subparsers.add_parser("create-tag", help="Create the release tag")
    tag_parser.add_argument("version")
    tag_parser.add_argument("--confirm", default="no")
    tag_parser.add_argument("--dry-run", action="store_true")
    tag_parser.add_argument("--allow-incomplete", action="store_true")
    tag_parser.add_argument("--allow-dirty", action="store_true")
    tag_parser.add_argument("--allow-existing", action="store_true")
    tag_parser.add_argument("--allow-commit-mismatch", action="store_true")

    pypi_parser = subparsers.add_parser("pypi", help="Upload final artifacts to PyPI")
    pypi_parser.add_argument("version")
    pypi_parser.add_argument("--dist-dir", type=Path)
    pypi_parser.add_argument("--confirm", default="no")
    pypi_parser.add_argument("--dry-run", action="store_true")
    pypi_parser.add_argument("--allow-incomplete", action="store_true")
    pypi_parser.add_argument("--allow-prerelease", action="store_true")
    pypi_parser.add_argument("--skip-twine-check", action="store_true")

    github_publish_parser = subparsers.add_parser(
        "github-publish", help="Publish an existing draft GitHub release"
    )
    github_publish_parser.add_argument("version")
    github_publish_parser.add_argument("--confirm", default="no")
    github_publish_parser.add_argument("--dry-run", action="store_true")
    github_publish_parser.add_argument("--allow-incomplete", action="store_true")

    docs_publish_parser = subparsers.add_parser(
        "docs-publish", help="Publish documentation through a maintainer-supplied command"
    )
    docs_publish_parser.add_argument("version")
    docs_publish_parser.add_argument("--confirm", default="no")
    docs_publish_parser.add_argument("--dry-run", action="store_true")
    docs_publish_parser.add_argument("--allow-incomplete", action="store_true")
    docs_publish_parser.add_argument("--command", action="append", default=[], dest="docs_command")

    machine_parser = subparsers.add_parser(
        "machine-validate", help="Validate release artifacts on this machine and write evidence"
    )
    machine_parser.add_argument("version")
    machine_parser.add_argument("--wheel", type=Path)
    machine_parser.add_argument(
        "--profile",
        choices=sorted(VALIDATION_PROFILES),
        default="quick",
        help="machine validation profile",
    )
    machine_parser.add_argument("--machine-id", default="")
    machine_parser.add_argument("--output-dir", type=Path)
    machine_parser.add_argument("--work-dir", type=Path)
    machine_parser.add_argument("--dry-run", action="store_true")
    machine_parser.add_argument("--keep-going", action="store_true")

    comm_parser = subparsers.add_parser(
        "release-communication",
        help="Record, approve, or show the changelog/notes/GitHub release approval manifest",
    )
    comm_parser.add_argument("version")
    comm_parser.add_argument("action", choices=["show", "record", "approve"])
    comm_parser.add_argument("--manifest", type=Path)
    comm_parser.add_argument("--item", choices=COMMUNICATION_ITEMS)
    comm_parser.add_argument(
        "--status", choices=sorted(APPROVAL_RECORD_STATUSES), default="approved"
    )
    comm_parser.add_argument("--approver", default="")
    comm_parser.add_argument(
        "--identity", default="",
        help="exact item identity reviewed (from `show`); required unless --status held",
    )
    comm_parser.add_argument("--confirm", default="no")
    comm_parser.add_argument("--json", action="store_true")

    report_parser = subparsers.add_parser("report", help="Print a release-candidate report")
    report_parser.add_argument("version")
    report_parser.add_argument("--output", type=Path)
    report_parser.add_argument("--write-artifacts", action="store_true")
    report_parser.add_argument(
        "--strict-matrix",
        action="store_true",
        help="return nonzero when required machine classes are missing",
    )

    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.command == "plan":
        print(command_plan(args.version))
        return 0
    if args.command == "dry-run":
        return dry_run(args)
    if args.command == "release-notes":
        return release_notes(args)
    if args.command == "docs-validate":
        return docs_validate(args)
    if args.command == "candidate":
        return candidate(args)
    if args.command == "validation-pack":
        return validation_pack(args)
    if args.command == "machine-plan":
        return machine_plan(args)
    if args.command == "ingest-evidence":
        return ingest_evidence(args)
    if args.command == "gates":
        return gates(args)
    if args.command == "testpypi":
        return testpypi(args)
    if args.command == "github-draft":
        return github_draft(args)
    if args.command == "create-tag":
        return create_tag(args)
    if args.command == "pypi":
        return pypi(args)
    if args.command == "github-publish":
        return github_publish(args)
    if args.command == "docs-publish":
        return docs_publish(args)
    if args.command == "machine-validate":
        return machine_validate(args)
    if args.command == "report":
        return report(args)
    if args.command == "release-communication":
        return release_communication(args)
    raise AssertionError(args.command)


if __name__ == "__main__":
    raise SystemExit(main())
