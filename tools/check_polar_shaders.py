#!/usr/bin/env python3
"""Check the polar clip fragment variants (ARCH-POLAR-1, audit PA1/PA5).

- The registry key list (`_scene_builtin_shader_polar_clip`) and `DVZ_POLAR_CLIP_FRAGMENTS` in
  CMakeLists.txt name the same fragments.
- Every listed GLSL fragment carries `DVZ_POLAR_CLIP_FRAGMENT()` once, as the last statement of
  `main()`, with no `return` in `main()`. So the clip `discard` comes after every derivative and
  implicit-LOD sample (PA5).
- Every listed fragment with a WGSL source has the `//#polar` hook. Its polar and default WGSL
  variants are built like the runtime does (one embed-time include level, then the runtime
  preprocessor) and validated with naga.

Usage: check_polar_shaders.py [--naga PATH] [--no-naga] [--dump DIR]
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GLSL_DIR = ROOT / "src" / "scene" / "shaders" / "glsl"
WGSL_DIR = ROOT / "src" / "scene" / "shaders" / "wgsl"
REGISTRY = ROOT / "src" / "scene" / "shaders" / "registry.c"
CMAKE = ROOT / "CMakeLists.txt"

# Listed fragments without a WGSL source at all (no browser route exists for them).
NO_WGSL = {"gbuffer_normal.frag", "marker_item_state.frag", "scene_occlusion_depth.frag"}

POLAR = "//#polar "
POLAR_DECL = "//#polar-decl "
POLAR_INCLUDE = '//#polar-include "'
EMBED_INCLUDE = re.compile(r'#include[ \t]+"([^"]+)"')


def registry_keys() -> list[str]:
    text = REGISTRY.read_text(encoding="utf8")
    start = text.index("bool _scene_builtin_shader_polar_clip(")
    body = text[start : text.index("};", start)]
    return re.findall(r'"([a-z0-9_]+_frag)"', body)


def cmake_fragments() -> list[str]:
    text = CMAKE.read_text(encoding="utf8")
    match = re.search(r"set\(DVZ_POLAR_CLIP_FRAGMENTS\s+([^)]*)\)", text)
    if match is None:
        return []
    return match.group(1).split()


def key_to_glsl(key: str) -> str:
    return key[: -len("_frag")] + ".frag"


def glsl_with_includes(path: Path, seen: frozenset[Path] = frozenset()) -> str:
    text = path.read_text(encoding="utf8")
    out = []
    for line in text.splitlines():
        match = re.match(r'\s*#include\s+"([^"]+)"', line)
        inc = GLSL_DIR / match.group(1) if match else None
        if inc is not None and inc.exists() and inc not in seen:
            out.append(glsl_with_includes(inc, seen | {path}))
        else:
            out.append(line)
    return "\n".join(out)


def main_body(text: str) -> str | None:
    start = text.find("void main()")
    if start < 0:
        return None
    brace = text.index("{", start)
    depth = 0
    for pos in range(brace, len(text)):
        if text[pos] == "{":
            depth += 1
        elif text[pos] == "}":
            depth -= 1
            if depth == 0:
                return text[brace + 1 : pos]
    return None


def check_glsl(name: str) -> list[str]:
    path = GLSL_DIR / name
    if not path.exists():
        return [f"{name}: listed polar fragment has no GLSL source"]
    body = main_body(glsl_with_includes(path))
    if body is None:
        return [f"{name}: no main()"]
    failures = []
    if body.count("DVZ_POLAR_CLIP_FRAGMENT()") != 1:
        failures.append(f"{name}: main() must call DVZ_POLAR_CLIP_FRAGMENT() exactly once")
    if re.search(r"\breturn\b", body):
        failures.append(f"{name}: main() returns early, which would skip the polar clip")
    statements = [
        line.strip()
        for line in body.splitlines()
        if line.strip() and not line.strip().startswith(("//", "#"))
    ]
    if not statements or not statements[-1].startswith("DVZ_POLAR_CLIP_FRAGMENT()"):
        failures.append(f"{name}: DVZ_POLAR_CLIP_FRAGMENT() is not the last statement of main()")
    return failures


def wgsl_embedded(name: str) -> str:
    """Return a WGSL resource as the build embeds it: its own includes expanded once."""
    path = WGSL_DIR / name
    text = path.read_text(encoding="utf8")
    for stmt in dict.fromkeys(m.group(0) for m in EMBED_INCLUDE.finditer(text)):
        inc = WGSL_DIR / EMBED_INCLUDE.match(stmt).group(1)
        if inc.exists():
            text = text.replace(stmt, inc.read_text(encoding="utf8"))
    return text


def wgsl_preprocess(text: str, polar: bool, state: dict, depth: int = 0) -> str:
    """Mirror _shader_wgsl_preprocess_into() in registry.c."""
    if depth > 8:
        raise RuntimeError("WGSL include depth exceeded")
    out = []
    for line in text.splitlines(keepends=True):
        polar_include = False
        if line.startswith(POLAR_INCLUDE):
            if not polar:
                continue
            polar_include = True
        if line.startswith(POLAR_DECL):
            if polar and not state["common"]:
                out.append(line[len(POLAR_DECL) :])
            continue
        if line.startswith(POLAR):
            if not polar:
                continue
            line = line[len(POLAR) :]
        if polar_include or line.startswith('#include "'):
            prefix = POLAR_INCLUDE if polar_include else '#include "'
            inc = line[len(prefix) :].split('"', 1)[0]
            if inc == "common.wgsl":
                state["common"] = True
            out.append(wgsl_preprocess(wgsl_embedded(inc), polar, state, depth + 1))
        else:
            out.append(line)
    return "".join(out)


def wgsl_variant(name: str, polar: bool, legacy: bool = False, alpha_one: bool = False) -> str:
    prefix = (
        f"const DVZ_LEGACY_SRGB_BLEND: bool = {'true' if legacy else 'false'};\n"
        f"const DVZ_OPAQUE_ALPHA_ONE: bool = {'true' if alpha_one else 'false'};\n"
    )
    text = wgsl_embedded(name)
    # Mirror registry.c: the build inlines the resource's own includes, so an inlined
    # common.wgsl already declares the Viewport.
    common = text.startswith("struct Viewport {") or "\nstruct Viewport {" in text
    return prefix + wgsl_preprocess(text, polar, {"common": common})


def find_naga(explicit: str | None) -> str | None:
    for candidate in (explicit, os.environ.get("NAGA"), shutil.which("naga")):
        if candidate and Path(candidate).exists():
            return candidate
    cargo = Path.home() / ".cargo" / "bin" / "naga"
    return str(cargo) if cargo.exists() else None


def naga_validate(naga: str, source: str, label: str, dump: Path | None) -> str | None:
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / f"{label}.wgsl"
        path.write_text(source, encoding="utf8")
        if dump is not None:
            shutil.copy(path, dump / path.name)
        result = subprocess.run([naga, str(path)], capture_output=True, text=True, check=False)
        if result.returncode != 0:
            return (result.stderr or result.stdout).strip()[-1200:]
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--naga", help="path to naga (default: NAGA, PATH, ~/.cargo/bin)")
    parser.add_argument("--no-naga", action="store_true", help="skip WGSL compile validation")
    parser.add_argument("--dump", type=Path, help="write the validated WGSL variants here")
    parser.add_argument(
        "--runtime-dir",
        type=Path,
        help="runtime variants dumped by scene/polar/wgsl_variants (DVZ_POLAR_WGSL_DUMP): "
        "compare them with this emulation and validate them with naga",
    )
    args = parser.parse_args()

    failures: list[str] = []
    keys = registry_keys()
    listed = sorted({key_to_glsl(k) for k in keys})
    cmake = sorted(set(cmake_fragments()))
    # marker_item_state.frag is compiled for the polar variant, but the MARKER_ITEM_STATE
    # built-in draws marker.frag, so its registry key resolves to marker_frag.
    if set(listed) - set(cmake):
        failures.append(f"registry keys missing from CMake: {sorted(set(listed) - set(cmake))}")
    if set(cmake) - set(listed):
        failures.append(f"CMake fragments missing from registry: {sorted(set(cmake) - set(listed))}")

    for name in cmake:
        failures += check_glsl(name)

    naga = None if args.no_naga else find_naga(args.naga)
    if not args.no_naga and naga is None:
        failures.append("naga not found: install it or pass --no-naga")
    if args.dump is not None:
        args.dump.mkdir(parents=True, exist_ok=True)
    validated = 0
    for name in cmake:
        wgsl = f"{name}.wgsl"
        if name in NO_WGSL:
            if (WGSL_DIR / wgsl).exists():
                failures.append(f"{wgsl} exists: remove {name} from NO_WGSL")
            continue
        if not (WGSL_DIR / wgsl).exists():
            failures.append(f"{name}: listed polar fragment has no WGSL source {wgsl}")
            continue
        polar = wgsl_variant(wgsl, True)
        default = wgsl_variant(wgsl, False)
        # The call, not the function definition the include brings in.
        if "!dvz_polar_inside(" not in polar or "discard" not in polar:
            failures.append(f"{wgsl}: polar variant has no polar clip test")
        if "dvz_polar" in default or "polar_affine" in default:
            failures.append(f"{wgsl}: default variant contains polar code")
        if args.runtime_dir is not None:
            key = name.replace(".frag", "_frag")
            pairs = {
                "polar": polar,
                "default": default,
                "polar_legacy_alpha1": wgsl_variant(wgsl, True, legacy=True, alpha_one=True),
                "default_legacy_alpha1": wgsl_variant(wgsl, False, legacy=True, alpha_one=True),
            }
            for tag, emulated in pairs.items():
                dumped = args.runtime_dir / f"{key}.{tag}.wgsl"
                if not dumped.exists():
                    # marker_item_state.frag: the MARKER_ITEM_STATE built-in draws marker.frag.
                    if name != "marker_item_state.frag":
                        failures.append(f"{dumped.name}: missing from the runtime dump")
                    continue
                runtime = dumped.read_text(encoding="utf8")
                if runtime != emulated:
                    failures.append(f"{dumped.name}: runtime variant differs from the emulation")
                if naga is not None:
                    error = naga_validate(naga, runtime, f"runtime.{key}.{tag}", args.dump)
                    if error is not None:
                        failures.append(f"{dumped.name} [runtime]: naga: {error}")
                    validated += 1
        if naga is None:
            continue
        variants = {
            "polar": polar,
            "default": default,
            "polar_legacy_alpha1": wgsl_variant(wgsl, True, legacy=True, alpha_one=True),
        }
        for tag, source in variants.items():
            error = naga_validate(naga, source, f"{name}.{tag}", args.dump)
            if error is not None:
                failures.append(f"{wgsl} [{tag}]: naga: {error}")
            validated += 1

    for failure in failures:
        print(f"polar shaders: {failure}", file=sys.stderr)
    print(
        f"polar shaders: {len(cmake)} GLSL fragments checked, {validated} WGSL variants "
        f"validated{' with ' + naga if naga else ''}, {len(failures)} failure(s)"
    )
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
