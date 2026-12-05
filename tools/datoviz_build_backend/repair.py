"""Platform repair and native dependency inspection helpers."""

from __future__ import annotations

import base64
import csv
import hashlib
import io
import json
import os
import platform
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

from .tags import wheel_tags
from .native_formats import native_format


def repair_wheel(
    wheel: Path, *, skip: bool = False, platform_tag: str | None = None
) -> Path:
    """Repair a wheel with the platform tool when required."""

    if skip:
        return wheel
    system = platform.system()
    if system == "Darwin":
        return _repair_macos(wheel)
    if system == "Linux":
        return _repair_linux(wheel, platform_tag=platform_tag)
    if system == "Windows":
        return _repair_windows(wheel)
    return wheel


def inspect_native_deps(wheel: Path) -> None:
    """Print native dependency inspection using the host platform tool."""

    system = platform.system()
    if system == "Linux":
        _run_optional(["auditwheel", "show", str(wheel)])
    elif system == "Darwin":
        _run_optional(["delocate-listdeps", str(wheel)])
    elif system == "Windows":
        _run_optional([sys.executable, "-m", "delvewheel", "show",
                       "--analyze-existing", "--ignore-existing", str(wheel)])


def _repair_macos(wheel: Path) -> Path:
    delocate = shutil.which("delocate-wheel")
    if delocate is None:
        raise RuntimeError("delocate-wheel is required to repair macOS wheels")
    platform_tag = _platform_tag_from_wheel_name(wheel)
    repaired_dir = wheel.parent / ".repaired"
    if repaired_dir.exists():
        shutil.rmtree(repaired_dir)
    repaired_dir.mkdir(parents=True)
    subprocess.run([delocate, "-w", str(repaired_dir), str(wheel)], check=True)
    repaired = _single_wheel(repaired_dir)
    _validate_macos_deployment_target(repaired, platform_tag)
    wheel.unlink()
    target = wheel.parent / wheel.name
    repaired.replace(target)
    shutil.rmtree(repaired_dir)
    _retag_wheel(target, platform_tag)
    _normalize_macos_install_names(target)
    _refresh_manifest_for_repair(target)
    return target


def _validate_macos_deployment_target(wheel: Path, platform_tag: str) -> None:
    """Reject provider libraries whose minimum macOS exceeds the requested wheel tag."""
    from .native_formats import read_binary

    parts = platform_tag.split('_')
    target = (int(parts[1]), int(parts[2]), 0)
    with zipfile.ZipFile(wheel) as archive:
        for name in archive.namelist():
            data = archive.read(name)
            if native_format(data) != 'macho':
                continue
            for record in read_binary(data, 'macho'):
                minimum = record.get('minimum')
                if minimum and tuple(minimum) > target:
                    raise RuntimeError(f'{name} requires macOS {minimum}; requested wheel target '
                                       f'is {target}. Rebuild dependencies for that baseline.')


def _normalize_macos_install_names(wheel: Path) -> None:
    """Remove builder-specific dylib IDs and renew signatures after changing Mach-O bytes."""
    import tempfile
    from .native_formats import native_format

    with zipfile.ZipFile(wheel) as archive:
        files = {info.filename: archive.read(info.filename) for info in archive.infolist()
                 if not info.is_dir()}
    with tempfile.TemporaryDirectory(prefix="datoviz-install-names-") as tmp:
        for name, data in list(files.items()):
            if native_format(data) != "macho":
                continue
            binary = Path(tmp) / Path(name).name
            binary.write_bytes(data)
            subprocess.run(["install_name_tool", "-id", "@rpath/" + binary.name, str(binary)], check=True)
            subprocess.run(["codesign", "--force", "--sign", "-", str(binary)], check=True)
            subprocess.run(["codesign", "--verify", "--strict", str(binary)], check=True)
            files[name] = binary.read_bytes()
    records = [name for name in files if name.endswith(".dist-info/RECORD")]
    if len(records) != 1:
        raise RuntimeError("expected one wheel RECORD")
    files[records[0]] = _record_bytes(files, records[0])
    _write_wheel_files(wheel, files)


def _repair_linux(wheel: Path, *, platform_tag: str | None = None) -> Path:
    auditwheel = shutil.which("auditwheel")
    if auditwheel is None:
        raise RuntimeError("auditwheel is required to repair Linux wheels")
    subprocess.run([auditwheel, "show", str(wheel)], check=True)
    repaired_dir = wheel.parent / ".repaired"
    if repaired_dir.exists():
        shutil.rmtree(repaired_dir)
    repaired_dir.mkdir(parents=True)
    command = [auditwheel, "repair"]
    if platform_tag and platform_tag.startswith("manylinux_"):
        command.extend(["--plat", platform_tag])
    command.extend(["-w", str(repaired_dir), str(wheel)])
    subprocess.run(command, check=True)
    repaired = _single_wheel(repaired_dir)
    if platform_tag and platform_tag.startswith("manylinux_"):
        expected = {f"py3-none-{platform_tag}"}
        actual = wheel_tags(repaired)
        if actual != expected:
            raise RuntimeError(
                f"auditwheel produced tags {sorted(actual)!r}, expected {sorted(expected)!r}"
            )
    wheel.unlink()
    target = wheel.parent / repaired.name
    repaired.replace(target)
    shutil.rmtree(repaired_dir)
    _refresh_manifest_for_repair(target)
    return target


def _repair_windows(wheel: Path) -> Path:
    from .windows_crt import SHARED_VCRUNTIME_NAMES, prune_unused_dlls, resolve_crt, verify_crt_payload

    with zipfile.ZipFile(wheel) as archive:
        files = {info.filename: archive.read(info.filename) for info in archive.infolist()
                 if not info.is_dir()}
    root = os.environ.get("VCToolsRedistDir")
    removed = prune_unused_dlls(files)
    directory, receipts = resolve_crt(
        files, _platform_tag_from_wheel_name(wheel), Path(root) if root else None
    )
    manifest_name = "datoviz/_wheel_payload.json"
    if receipts or removed:
        manifest = json.loads(files[manifest_name])
        manifest.setdefault("metadata", {})["windows_crt"] = receipts
        manifest['metadata']['windows_removed_unused_payload'] = removed
        manifest['entries'] = [entry for entry in manifest['entries']
                               if entry['wheel_path'] not in removed]
        files[manifest_name] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode()
        record = next(name for name in files if name.endswith(".dist-info/RECORD"))
        files[record] = _record_bytes(files, record)
        _write_wheel_files(wheel, files)
        _refresh_manifest_for_repair(wheel)

    options = ["--analyze-existing", "--ignore-existing"]
    if directory:
        options.extend(["--add-path", str(directory)])
    try:
        subprocess.run([sys.executable, "-m", "delvewheel", "show", *options, str(wheel)], check=True)
    except ModuleNotFoundError as exc:  # pragma: no cover - depends on environment.
        raise RuntimeError("delvewheel is required to repair Windows wheels") from exc
    repaired_dir = wheel.parent / ".repaired"
    if repaired_dir.exists():
        shutil.rmtree(repaired_dir)
    repaired_dir.mkdir(parents=True)
    subprocess.run(
        [sys.executable, "-m", "delvewheel", "repair", *options, "--with-mangle",
         "--no-mangle", os.pathsep.join(sorted(SHARED_VCRUNTIME_NAMES)),
         "-w", str(repaired_dir), str(wheel)],
        check=True,
    )
    repaired = _single_wheel(repaired_dir)
    with zipfile.ZipFile(repaired) as archive:
        verify_crt_payload({name: archive.read(name) for name in archive.namelist()
                            if name.lower().endswith('.dll') or name == manifest_name})
    wheel.unlink()
    target = wheel.parent / repaired.name
    repaired.replace(target)
    shutil.rmtree(repaired_dir)
    _refresh_manifest_for_repair(target)
    return target


def _single_wheel(path: Path) -> Path:
    wheels = sorted(path.glob("datoviz-*.whl"))
    if len(wheels) != 1:
        raise RuntimeError(f"expected one wheel in {path}, found: {wheels}")
    return wheels[0]


def _platform_tag_from_wheel_name(wheel: Path) -> str:
    name = wheel.name
    if not name.endswith(".whl"):
        raise RuntimeError(f"expected wheel filename, got: {name}")
    parts = name[:-4].split("-")
    if len(parts) < 5:
        raise RuntimeError(f"cannot parse wheel platform tag from: {name}")
    return parts[-1]


def _retag_wheel(wheel: Path, platform_tag: str) -> None:
    """Restore the requested wheel platform tag after a repair tool rewrites it."""

    with zipfile.ZipFile(wheel) as zf:
        files = {
            info.filename: zf.read(info.filename)
            for info in zf.infolist()
            if not info.filename.endswith("/")
        }
    wheel_names = [name for name in files if name.endswith(".dist-info/WHEEL")]
    if len(wheel_names) != 1:
        raise RuntimeError(f"{wheel}: expected one WHEEL metadata file, found {wheel_names}")
    wheel_name = wheel_names[0]
    lines = files[wheel_name].decode("utf8").splitlines()
    lines = [f"Tag: py3-none-{platform_tag}" if line.startswith("Tag: ") else line for line in lines]
    if not any(line.startswith("Tag: ") for line in lines):
        lines.append(f"Tag: py3-none-{platform_tag}")
    files[wheel_name] = ("\n".join(lines) + "\n").encode("utf8")
    record_names = [name for name in files if name.endswith(".dist-info/RECORD")]
    if len(record_names) == 1:
        files[record_names[0]] = _record_bytes(files, record_names[0])
    _write_wheel_files(wheel, files)


def _run_optional(cmd: list[str]) -> None:
    try:
        subprocess.run(cmd, check=False)
    except FileNotFoundError:
        print(f"wheel inspection command not found: {cmd[0]}", file=sys.stderr)


def _refresh_manifest_for_repair(wheel: Path) -> None:
    """Record repair-added runtime files in the payload manifest and RECORD."""

    manifest_name = "datoviz/_wheel_payload.json"
    with zipfile.ZipFile(wheel) as zf:
        files = {
            info.filename: zf.read(info.filename)
            for info in zf.infolist()
            if not info.filename.endswith("/")
        }
    if manifest_name not in files:
        return

    manifest = json.loads(files[manifest_name].decode("utf8"))
    entries = manifest.setdefault("entries", [])
    known = {entry.get("wheel_path") for entry in entries}
    for name in sorted(files):
        if not name.startswith(("datoviz/", "datoviz.libs/")) or name in known:
            continue
        if native_format(files[name]) is None:
            continue
        entries.append(
            {
                "source": "",
                "wheel_path": name,
                "kind": "runtime",
                "required": True,
                "reason": "platform-repair",
                "repair_status": "added-by-repair",
            }
        )
        known.add(name)

    files[manifest_name] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode("utf8")
    dist_infos = sorted({name.split("/", 1)[0] for name in files if ".dist-info/" in name})
    if len(dist_infos) != 1:
        raise RuntimeError(f"{wheel}: expected one .dist-info directory, found {dist_infos}")
    record_name = f"{dist_infos[0]}/RECORD"
    files[record_name] = _record_bytes(files, record_name)

    _write_wheel_files(wheel, files)


def _record_bytes(files: dict[str, bytes], record_name: str) -> bytes:
    rows: list[tuple[str, str, str]] = []
    for name, data in sorted(files.items()):
        if name == record_name:
            continue
        digest = base64.urlsafe_b64encode(hashlib.sha256(data).digest()).rstrip(b"=").decode("ascii")
        rows.append((name, f"sha256={digest}", str(len(data))))
    rows.append((record_name, "", ""))
    stream = io.StringIO(newline="")
    writer = csv.writer(stream)
    writer.writerows(rows)
    return stream.getvalue().encode("utf8")


def _write_wheel_files(wheel: Path, files: dict[str, bytes]) -> None:
    tmp = wheel.with_suffix(".tmp.whl")
    with zipfile.ZipFile(tmp, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            zf.writestr(info, data)
    tmp.replace(wheel)
