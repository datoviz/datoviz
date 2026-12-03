"""Bind every bundled native component to reviewed license and notice payloads."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from zipfile import ZipFile

from .config import ROOT
from .license_payload import third_party_license_paths


INVENTORY = Path("licenses/RUNTIME_LICENSES.json")


def license_inventory(root: Path = ROOT) -> dict:
    """Validate the authority bytes and ensure the package manifest includes each one."""
    data = json.loads((root / INVENTORY).read_text())
    listed = set(third_party_license_paths(root))
    known = {"LICENSE"}
    if INVENTORY not in listed:
        raise ValueError("runtime license inventory is missing from package license manifest")
    for authority in data["authorities"]:
        path = Path(authority["path"])
        if path not in listed:
            raise ValueError(f"runtime license authority missing from package manifest: {path}")
        content = (root / path).read_bytes()
        if not content.strip() or hashlib.sha256(content).hexdigest() != authority["sha256"]:
            raise ValueError(f"runtime license authority changed without inventory review: {path}")
        known.add(path.as_posix())
    for component, paths in data["components"].items():
        if not paths or set(paths) - known:
            raise ValueError(f"missing runtime license authority for component {component}")
    return data


def audit_license_coverage(archive: ZipFile, binaries: dict, tag: str, policy: dict) -> dict:
    """Require exact authority texts for native binaries and the static shader compiler."""
    inventory = license_inventory()
    roots = [name for name in archive.namelist() if name.endswith(".dist-info/licenses/LICENSE")]
    if len(roots) != 1:
        raise ValueError("expected one wheel license payload root")
    prefix = roots[0].removesuffix("LICENSE")
    authorities = {entry["path"]: entry for entry in inventory["authorities"]}
    result = {"binaries": {}, "static_components": {}, "scope": inventory["scope"]}

    def require(component: str) -> list[dict]:
        if component not in inventory["components"]:
            raise ValueError(f"unmapped runtime license component: {component}")
        records = []
        for path in inventory["components"][component]:
            data = archive.read(prefix + path)
            expected = (ROOT / path).read_bytes()
            if data != expected:
                raise ValueError(f"wheel license authority differs from reviewed source: {path}")
            record = {"path": prefix + path, "sha256": hashlib.sha256(data).hexdigest()}
            if authorities.get(path, {}).get("notice_only"):
                record["notice_only"] = True
            records.append(record)
        return records

    if archive.read(prefix + INVENTORY.as_posix()) != (ROOT / INVENTORY).read_bytes():
        raise ValueError("wheel runtime license inventory differs from reviewed source")
    for binary in binaries:
        basename = Path(binary).name.lower()
        component = next((key for key in policy["components"] if key in basename), None)
        if component is None:
            raise ValueError(f"unmapped native license payload: {binary}")
        result["binaries"][binary] = require(component)
    if tag in inventory["static_shaderc_platforms"]:
        result["static_components"]["shaderc"] = require("shaderc")
    return result
