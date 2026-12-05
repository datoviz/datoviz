#!/usr/bin/env python3
"""Prepare the pinned Graphite2 corresponding-source packet without publishing it."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import urllib.request
import zipfile


ROOT = Path(__file__).resolve().parents[2]
SOURCE_NAME = "graphite2-1.3.14-9.el9.src.rpm"
SOURCE_URL = "https://vault.almalinux.org/9/BaseOS/Source/Packages/" + SOURCE_NAME
SOURCE_SHA256 = "3abd95dc60985cbdf5a9702df077f16391e37c881a061897c2dbb6b24b2a2f46"
BUILD_IDS = {
    "x86_64": "0511434c742be039c731fee8ff37466a858566b0",
    "aarch64": "b3d3e1de6e7c07485c9f6a4577730a6a3aea6b51",
}


def prepare(source_rpm: Path, output: Path, *, root: Path = ROOT) -> Path:
    """Reject a different provider source and produce a reproducible ZIP and receipt."""
    data = source_rpm.read_bytes()
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError("Graphite2 source RPM does not match the reviewed provider checksum")
    receipt = {
        "schema": "datoviz.corresponding-source.v1",
        "component": "graphite2",
        "provider": "AlmaLinux 1.3.14-9.el9",
        "source": {"name": SOURCE_NAME, "url": SOURCE_URL, "sha256": SOURCE_SHA256},
        "provider_build_ids": BUILD_IDS,
        "scope": "Provider source, patches and recipe; wheel ELF name/path repair is separate",
        "publication": "not performed by this tool",
    }
    files = {SOURCE_NAME: data, "source.json": (json.dumps(receipt, indent=2) + "\n").encode()}
    for name in ("GRAPHITE2-SOURCE.txt", "graphite2-rpm-COPYING", "graphite2-rpm-LICENSE"):
        files[name] = (root / "licenses/runtime" / name).read_bytes()
    output.mkdir(parents=True, exist_ok=True)
    target = output / "datoviz-graphite2-1.3.14-9.el9-source.zip"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, payload in sorted(files.items()):
            info = zipfile.ZipInfo(name)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            archive.writestr(info, payload)
    receipt["packet"] = {"name": target.name, "sha256": hashlib.sha256(target.read_bytes()).hexdigest()}
    (output / "graphite-source-packet.json").write_text(json.dumps(receipt, indent=2) + "\n")
    return target


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-rpm", type=Path, help="Use an already downloaded source RPM")
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    source = args.source_rpm
    if source is None:
        args.output_dir.mkdir(parents=True, exist_ok=True)
        source = args.output_dir / SOURCE_NAME
        urllib.request.urlretrieve(SOURCE_URL, source)
    print(prepare(source, args.output_dir))


if __name__ == "__main__":
    main()
