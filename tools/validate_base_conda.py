#!/usr/bin/env python3
"""Build and validate base conda outputs from a verified release source archive."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import traceback
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def build_environment(env: dict[str, str]) -> dict[str, str]:
    """Leave room for conda's compiler activation within cmd.exe's PATH limit."""
    env = env.copy()
    if os.name != "nt":
        return env
    path_key = next((key for key in env if key.upper() == "PATH"), "PATH")
    paths = [Path(sys.executable).parent / part for part in ("", "Scripts", "Library/bin")]
    for tool in ("git", "cmake", "ninja", "cl", "link", "rc"):
        executable = shutil.which(tool, path=env.get(path_key, ""))
        if executable:
            paths.append(Path(executable).parent)
    windows = Path(env[next(key for key in env if key.upper() == "SYSTEMROOT")])
    paths.extend((windows / "System32", windows))
    env[path_key] = os.pathsep.join(dict.fromkeys(map(str, paths)))
    # vcvarsall can restore the original, oversized hosted-runner PATH from this variable.
    for key in list(env):
        if key.upper() == "__VSCMD_PREINIT_PATH":
            del env[key]
    return env


def clean_environment(prefix: Path) -> dict[str, str]:
    """Remove development overrides and prefer the installed prefix's binaries."""
    env = os.environ.copy()
    for key in (
        "VULKAN_SDK", "VK_LAYER_PATH", "VK_ICD_FILENAMES", "VK_DRIVER_FILES",
        "PYTHONPATH", "DATOVIZ_LIBRARY", "DATOVIZ_DEV_ROOT", "DVZ_VULKAN_LOADER_LIBRARY",
        "LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH", "DYLD_FALLBACK_LIBRARY_PATH",
    ):
        env.pop(key, None)
    env["PYTHONNOUSERSITE"] = "1"
    bins = [prefix / "Library/bin", prefix, prefix / "Scripts"] if os.name == "nt" else [prefix / "bin"]
    env["PATH"] = os.pathsep.join(map(str, bins)) + os.pathsep + env.get("PATH", "")
    if sys.platform == "darwin":
        icds = list((prefix / "share/vulkan/icd.d").glob("*olten*.json"))
        if len(icds) != 1:
            raise RuntimeError("expected one conda-owned MoltenVK ICD manifest")
        env["VK_DRIVER_FILES"] = str(icds[0])
    return env


def prepare_recipe(source_manifest: Path, source: Path, work: Path) -> dict:
    """Record both source and effective recipe identities, excluding only the Qt output."""
    record = json.loads(source_manifest.read_text())
    if json.loads((source / "build/release-source.json").read_text()) != record:
        raise ValueError("staged source receipt does not match the archive manifest")
    archive = source_manifest.parent / record["archive"]
    if hashlib.sha512(archive.read_bytes()).hexdigest() != record["sha512"]:
        raise ValueError("source archive checksum changed")
    recipe = work / "recipe"
    shutil.copytree(ROOT / "conda-recipe", recipe)
    meta = recipe / "meta.yaml"
    text = meta.read_text()
    start = text.index("  - name: datoviz-qtbridge\n")
    end = text.index("\nabout:", start)
    meta.write_text(text[:start] + text[end:])
    result = {
        "source": record,
        "validator_commit": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "validator_dirty": bool(subprocess.check_output(
            ["git", "status", "--porcelain", "--untracked-files=no", "--", "conda-recipe",
             "tools/validate_base_conda.py", ".github/workflows/package-validation.yml"], cwd=ROOT, text=True)),
        "recipe_sha256": {str(p.relative_to(recipe)): hashlib.sha256(p.read_bytes()).hexdigest()
                          for p in sorted(recipe.rglob("*")) if p.is_file()},
        "recipe_scope": "Current validator recipe, excluding only the deferred Qt bridge output",
        "render_required": sys.platform == "darwin",
        "status": "prepared",
    }
    (work / "provenance.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


def run(command: list[str], work: Path, env: dict | None = None) -> None:
    """Execute a required command without converting failures into skips."""
    print("+", subprocess.list2cmdline(command), flush=True)
    subprocess.run(command, cwd=work, env=env, check=True)


def validate_prefix(prefix: Path, work: Path, version: str) -> None:
    """Check isolated imports, shaderc and a prefix-owned Vulkan/CMake consumer."""
    sys.path.insert(0, str(ROOT / "tools"))
    from datoviz_build_backend import validate

    work.mkdir(parents=True, exist_ok=True)
    packages = [json.loads(p.read_text()) for p in (prefix / "conda-meta").glob("*.json")]
    if not packages or any(any(word in p["name"].lower() for word in ("qt", "pyside")) for p in packages):
        raise RuntimeError("expected a clean Qt-free conda prefix")
    (work / "prefix-packages.json").write_text(json.dumps(packages, indent=2) + "\n")
    python = prefix / ("python.exe" if os.name == "nt" else "bin/python")
    env = clean_environment(prefix)
    script = """import json,sys,os
from pathlib import Path
import datoviz,datoviz.raw as d
import datoviz._ctypes as b
prefix=Path(sys.prefix).resolve()
for path in (Path(datoviz.__file__),Path(b.dvz._name)):
    assert path.resolve().is_relative_to(prefix),path
assert d.dvz_version().decode()==sys.argv[1]
scene=d.dvz_scene();assert scene;d.dvz_scene_destroy(scene)
Path('environment.json').write_text(json.dumps(dict(prefix=str(prefix),package=datoviz.__file__,native=b.dvz._name,managed_icd=os.environ.get('VK_DRIVER_FILES'))))
"""
    run([str(python), "-I", "-c", script, version], work, env)
    # Existing shaderc and render checks launch fresh installed-Python processes.
    previous = os.environ.copy()
    try:
        os.environ.clear()
        os.environ.update(env)
        validate._release_build_smoke(python, work)
        validate._shaderc_smoke(python, work)
        if sys.platform == "darwin":
            validate._render_smoke(python, work)
            if not (work / "python_render_example.png").is_file():
                raise RuntimeError("required macOS managed-runtime render did not run")
    finally:
        os.environ.clear()
        os.environ.update(previous)
    native = prefix / "Library" if os.name == "nt" else prefix
    libraries = [native / "lib/vulkan-1.lib"] if os.name == "nt" else [native / "lib/libvulkan.dylib", native / "lib/libvulkan.so"]
    loader = next((p for p in libraries if p.is_file()), None)
    if loader is None or not (native / "include/vulkan/vulkan.h").is_file():
        raise RuntimeError("prefix-owned Vulkan development files are missing")
    consumer = work / "consumer"
    consumer.mkdir()
    (consumer / "main.c").write_text(
        '#include <datoviz.h>\n'
        'int main(void){DvzScene* s=dvz_scene();if(!s)return 1;dvz_scene_destroy(s);return 0;}\n'
    )
    (consumer / "loader.c").write_text(
        '#include <vulkan/vulkan.h>\n'
        'int main(void){uint32_t v=0;return vkEnumerateInstanceVersion(&v)!=VK_SUCCESS;}\n'
    )
    (consumer / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.21)\nproject(installed_consumer C)\n'
        'find_package(datoviz REQUIRED)\nfind_package(Vulkan REQUIRED)\n'
        'add_executable(consumer main.c)\n'
        'target_link_libraries(consumer PRIVATE datoviz::datoviz)\n'
        'add_executable(loader_probe loader.c)\n'
        'target_link_libraries(loader_probe PRIVATE Vulkan::Vulkan)\n'
    )
    build = consumer / "build"
    run(["cmake", "-S", str(consumer), "-B", str(build), "-GNinja",
         f"-DCMAKE_PREFIX_PATH={native}", f"-DVulkan_LIBRARY={loader}",
         f"-DVulkan_INCLUDE_DIR={native / 'include'}", "-DCMAKE_BUILD_TYPE=Release"], work, env)
    run(["cmake", "--build", str(build)], work, env)
    run([str(build / ("consumer.exe" if os.name == "nt" else "consumer"))], work, env)
    run([str(build / ("loader_probe.exe" if os.name == "nt" else "loader_probe"))], work, env)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-manifest", type=Path, required=True)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--croot", type=Path, required=True)
    parser.add_argument("--prepare-only", action="store_true")
    args = parser.parse_args()
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    result = prepare_recipe(args.source_manifest.resolve(), args.source.resolve(), work)
    if args.prepare_only:
        return
    try:
        env = build_environment(os.environ.copy())
        archive = args.source_manifest.resolve().parent / result["source"]["archive"]
        env.update(DATOVIZ_CONDA_VERSION=result["source"]["version"],
                   DATOVIZ_CONDA_SOURCE_URL=archive.as_uri(),
                   DATOVIZ_CONDA_SOURCE_SHA512=result["source"]["sha512"])
        packages = work / "packages"
        run([sys.executable, "-m", "conda", "build", str(work / "recipe"),
             "--croot", str(args.croot.resolve()), "--output-folder", str(packages),
             "--no-anaconda-upload", "--override-channels", "-c", "conda-forge", "--python", "3.13"], work, env)
        outputs = sorted(packages.rglob("*.conda")) + sorted(packages.rglob("*.tar.bz2"))
        names = {p.name.rsplit("-", 2)[0] for p in outputs}
        if names != {"datoviz", "libdatoviz"} or len(outputs) != 2:
            raise RuntimeError(f"expected exactly two base outputs, found {outputs}")
        run([sys.executable, "-m", "conda", "index", str(packages)], work)
        prefix = work / "prefix"
        run([sys.executable, "-m", "conda", "create", "-y", "-p", str(prefix),
             "--override-channels", "-c", packages.as_uri(), "-c", "conda-forge",
             "python=3.13", f"datoviz={result['source']['version']}",
             f"libdatoviz={result['source']['version']}"], work)
        validate_prefix(prefix, work / "installed", result["source"]["version"])
        result.update(status="pass", artifacts=[{"name": p.name, "sha256": hashlib.sha256(p.read_bytes()).hexdigest()} for p in outputs])
    except Exception:
        result.update(status="fail", error=traceback.format_exc())
        raise
    finally:
        (work / "result.json").write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()
