"""Resolve the matching MSVC Release runtime for wheel repair."""

from __future__ import annotations

import hashlib
from pathlib import Path


CRT_NAMES = {"msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"}


def prune_unused_dlls(files: dict[str, bytes]) -> list[str]:
    """Keep the public DLL, explicit lazy providers and their transitive import closure."""
    dlls = {Path(name).name.lower(): name for name in files if name.lower().endswith('.dll')}
    if len(dlls) != sum(name.lower().endswith('.dll') for name in files):
        raise RuntimeError('ambiguous Windows DLL basenames in wheel')
    roots = [name for name in dlls if name in {'datoviz.dll', 'libdatoviz.dll'} or
             'shaderc' in name or 'qtbridge' in name]
    if not roots:
        raise RuntimeError('Windows wheel has no public Datoviz DLL')
    pending = list(roots)
    reachable = set()
    while pending:
        name = pending.pop()
        if name in reachable:
            continue
        reachable.add(name)
        pending.extend((pe_metadata(files[dlls[name]])['imports'] & dlls.keys()) - reachable)
    removed = []
    for name in sorted(dlls.keys() - reachable):
        path = dlls[name]
        for candidate in (path, Path(path).with_suffix('.lib').as_posix()):
            if candidate in files:
                del files[candidate]
                removed.append(candidate)
    return removed


def pe_metadata(data: bytes) -> dict:
    """Read runtime imports and toolset version without loading a DLL."""
    import pefile

    pe = pefile.PE(data=data)
    try:
        return {
            "architecture": pe.FILE_HEADER.Machine,
            "linker": (pe.OPTIONAL_HEADER.MajorLinkerVersion, pe.OPTIONAL_HEADER.MinorLinkerVersion),
            "imports": {item.dll.decode("ascii").lower()
                        for item in getattr(pe, "DIRECTORY_ENTRY_IMPORT", [])} |
                       {item.dll.decode("ascii").lower()
                        for item in getattr(pe, "DIRECTORY_ENTRY_DELAY_IMPORT", [])},
        }
    finally:
        pe.close()


def resolve_crt(
    files: dict[str, bytes], platform_tag: str, redist_root: Path | None
) -> tuple[Path | None, list[dict]]:
    """Resolve CRT imports only from the active toolchain's architecture-specific Release folder."""
    arch, machine = {"win_amd64": ("x64", 0x8664), "win_arm64": ("arm64", 0xAA64)}[platform_tag]
    required: dict[str, tuple[int, int]] = {}
    for name, data in files.items():
        if not name.lower().endswith(".dll"):
            continue
        info = pe_metadata(data)
        if info["architecture"] != machine:
            raise RuntimeError(f"{name}: incorrect architecture for {platform_tag}")
        for dependency in info["imports"] & CRT_NAMES:
            required[dependency] = max(required.get(dependency, (0, 0)), info["linker"])
    if not required:
        return None, []
    if redist_root is None:
        raise RuntimeError("VCToolsRedistDir is required to bundle MSVC Release runtime DLLs; "
                           "activate the build toolchain's Visual Studio developer environment")
    directories = list((redist_root / arch).glob("Microsoft.VC*.CRT"))
    if len(directories) != 1:
        raise RuntimeError(f"expected one MSVC Release CRT directory for {arch}")
    directory = directories[0]
    receipts = []
    pending = list(required)
    while pending:
        name = pending.pop()
        destination = "datoviz/" + name
        source = directory / name
        data = source.read_bytes()
        info = pe_metadata(data)
        if info["architecture"] != machine:
            raise RuntimeError(f"{name}: incorrect MSVC runtime architecture for {platform_tag}")
        if info["linker"] < required[name]:
            raise RuntimeError(f"{name}: MSVC Release runtime {info['linker']} is older than "
                               f"the wheel toolset {required[name]}")
        if destination in files and files[destination] != data:
            raise RuntimeError(f"{name}: staged runtime differs from the active toolchain")
        receipts.append({"original_name": name, "source_sha256": hashlib.sha256(data).hexdigest(),
                         "toolset": redist_root.name, "linker": info["linker"],
                         "required_linker": required[name], "architecture": arch})
        for dependency in info["imports"] & CRT_NAMES:
            if dependency not in required:
                required[dependency] = info["linker"]
                pending.append(dependency)
    return directory, receipts
