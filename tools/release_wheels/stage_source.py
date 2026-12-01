#!/usr/bin/env python3
"""Record or verify and stage the shared release source bundle."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import tarfile
from pathlib import Path, PurePosixPath


def source_record(archive: Path, commit: str, version: str) -> dict:
    """Identify the exact archive distributed to every platform builder."""
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("expected a full source commit SHA")
    if not re.fullmatch(r"[0-9A-Za-z.+-]+", version):
        raise ValueError("invalid source version")
    return {
        "schema": "datoviz.release-source.v1",
        "commit": commit,
        "version": version,
        "archive": archive.name,
        "sha512": hashlib.sha512(archive.read_bytes()).hexdigest(),
        "bytes": archive.stat().st_size,
    }


def stage_source(manifest: Path, destination: Path, commit: str) -> dict:
    """Verify identity and extract regular source files into an empty directory."""
    record = json.loads(manifest.read_text(encoding="utf8"))
    name = record["archive"]
    if Path(name).name != name or any(char in name for char in "/\\:"):
        raise ValueError("archive must be a basename")
    archive = manifest.parent / name
    expected = source_record(archive, commit, record["version"])
    if record != expected:
        raise ValueError("source manifest, commit, size or checksum mismatch")
    if destination.exists():
        raise ValueError("source destination must not already exist")
    root = f"datoviz-{record['version']}"
    with tarfile.open(archive, "r:gz") as tar:
        members = tar.getmembers()
        paths = []
        for member in members:
            path = PurePosixPath(member.name)
            if (
                not member.isfile()
                or path.is_absolute()
                or len(path.parts) < 2
                or path.parts[0] != root
                or any(part in {"..", ".git"} or ":" in part or "\\" in part for part in path.parts)
            ):
                raise ValueError(f"unsupported source archive member: {member.name}")
            paths.append(Path(*path.parts[1:]))
        if len(set(paths)) != len(paths):
            raise ValueError("duplicate source archive members")
        required = {
            Path("pyproject.toml"), Path("CMakeLists.txt"),
            Path("datoviz/_ctypes.py"), Path("datoviz/_array_facade.py"),
            Path("external/glfw/CMakeLists.txt"),
            Path("external/msdf-atlas-gen/msdfgen/CMakeLists.txt"),
        }
        if not required.issubset(paths):
            raise ValueError("source archive is missing release inputs")
        metadata = tar.extractfile(members[paths.index(Path("pyproject.toml"))])
        assert metadata is not None
        version = re.search(r'^version\s*=\s*"([^"]+)"', metadata.read().decode(), re.MULTILINE)
        if version is None or version.group(1) != record["version"]:
            raise ValueError("archive version does not match manifest")
        for member, path in zip(members, paths):
            target = destination / path
            target.parent.mkdir(parents=True, exist_ok=True)
            data = tar.extractfile(member)
            assert data is not None
            with target.open("wb") as output:
                shutil.copyfileobj(data, output)
            target.chmod(member.mode & 0o777)
    provenance = destination / "build/release-source.json"
    provenance.parent.mkdir(parents=True, exist_ok=True)
    provenance.write_text(json.dumps(record, indent=2) + "\n", encoding="utf8")
    return record


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--version")
    parser.add_argument("--destination", type=Path)
    args = parser.parse_args()
    if args.archive is not None:
        if not args.version or args.destination is not None:
            parser.error("recording requires --version and excludes --destination")
        record = source_record(args.archive, args.commit, args.version)
        if args.archive.parent.resolve() != args.manifest.parent.resolve():
            parser.error("archive and manifest must share a directory")
        args.manifest.write_text(json.dumps(record, indent=2) + "\n", encoding="utf8")
    else:
        if args.destination is None:
            parser.error("staging requires --destination")
        record = stage_source(args.manifest, args.destination, args.commit)
    print(json.dumps(record, indent=2))


if __name__ == "__main__":
    main()
