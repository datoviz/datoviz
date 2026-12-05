"""Relocated installed-wheel execution, native module inventory and validation controls."""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import sysconfig
import zipfile
from pathlib import Path

from .config import ROOT


def runtime_audit_identity() -> str:
    """Invalidate runtime evidence when the probe or loading-path checks change."""
    files = [Path(__file__), Path(__file__).with_name('runtime_inventory.py'),
             Path(__file__).with_name('native_formats.py'), Path(__file__).with_name('validate.py'),
             ROOT / 'tools/release_wheels/runtime_policy_probe.c']
    return hashlib.sha256(b''.join(p.read_bytes() for p in files)).hexdigest()


def validation_library_candidates(manifest: Path, name: Path) -> list[Path]:
    """Resolve manifests using SDK-relative paths and standard Linux loader directories."""
    if name.is_absolute():
        return [name]
    candidates = [manifest.parent / name]
    candidates.extend(parent / part / name for parent in manifest.parents for part in ('lib', 'Bin'))
    if sys.platform.startswith('linux') and len(name.parts) == 1:
        multiarch = sysconfig.get_config_var('MULTIARCH')
        for root in (Path('/usr/lib'), Path('/lib')):
            if multiarch:
                candidates.append(root / multiarch / name)
            candidates.append(root / name)
        candidates.extend(Path(root) / name for root in ('/usr/lib64', '/lib64'))
    return candidates


def validation_environment(python: Path, destination: Path) -> dict:
    """Use a copied manifest with an exact external layer path, without adding SDK search paths."""
    if sys.platform == 'win32':
        import ctypes
        if ctypes.windll.shell32.IsUserAnAdmin():
            raise RuntimeError('Vulkan ignores user layer paths in an elevated Windows process; '
                               'run the validation control without elevation')
    env = isolated_environment(python)
    directories = []
    for key in ('VK_LAYER_PATH', 'VK_ADD_LAYER_PATH'):
        directories.extend(Path(p) for p in os.environ.get(key, '').split(os.pathsep) if p)
    sdk = os.environ.get('VULKAN_SDK')
    if sdk:
        directories.extend((Path(sdk) / 'share/vulkan/explicit_layer.d', Path(sdk) / 'Bin'))
    directories.extend((Path('/usr/share/vulkan/explicit_layer.d'), Path('/etc/vulkan/explicit_layer.d')))
    for directory in directories:
        for manifest in sorted(directory.glob('*.json')):
            data = json.loads(manifest.read_text())
            layer = data.get('layer', {})
            if layer.get('name') != 'VK_LAYER_KHRONOS_validation':
                continue
            name = Path(layer['library_path'])
            candidates = validation_library_candidates(manifest, name)
            library = next((p.resolve() for p in candidates if p.is_file()), None)
            if library is None:
                continue
            layer['library_path'] = str(library)
            target = destination / 'validation-layer'
            target.mkdir()
            (target / manifest.name).write_text(json.dumps(data, indent=2) + '\n')
            env['VK_LAYER_PATH'] = str(target)
            return env
    raise RuntimeError('required Khronos validation layer and its library were not found')


def isolated_environment(python: Path) -> dict:
    """Keep Python and OS tools available, removing development binary search paths."""
    from .validate import _venv_env
    env = _venv_env()
    for key in list(env):
        if key.startswith(('VK_', 'VULKAN_', 'LD_', 'DYLD_')):
            del env[key]
    if os.name == 'nt':
        windows = Path(os.environ['SystemRoot'])
        paths = [python.parent, windows / 'System32', windows]
    else:
        paths = [python.parent, Path('/usr/bin'), Path('/bin')]
    env['PATH'] = os.pathsep.join(map(str, paths))
    return env


def verify_modules(paths: list[str], relocation: Path, binary_hashes: dict[str, str], *, render: bool,
                   python_runtime: dict | None = None) -> dict:
    """Require packaged components to load from relocated, byte-identical wheel files."""
    by_name = {Path(p).name.lower(): (p, sha) for p, sha in binary_hashes.items()}
    loaded = []
    seen = set()
    python_base = Path(python_runtime['base_prefix']).resolve() if python_runtime else None
    for text in paths:
        path = Path(text).resolve()
        basename = path.name.lower()
        if (sys.platform == 'win32' and basename in {'vcruntime140.dll', 'vcruntime140_1.dll'} and
                python_base and path.parent in (python_base, python_base / 'DLLs')):
            receipt = next((r for r in python_runtime['modules'] if Path(r['path']).resolve() == path), None)
            if receipt and hashlib.sha256(path.read_bytes()).hexdigest() == receipt['sha256']:
                loaded.append({'path': text, 'sha256': receipt['sha256'], 'class': 'python-runtime'})
                continue
        if basename in by_name:
            relative, sha = by_name[basename]
            expected = (relocation / relative).resolve()
            if path != expected or hashlib.sha256(path.read_bytes()).hexdigest() != sha:
                raise RuntimeError(f'packaged library resolved outside its wheel or changed: {path}')
            loaded.append({'path': text, 'wheel_path': relative, 'sha256': sha, 'class': 'bundled'})
            seen.add(relative)
        else:
            protected = ['datoviz', 'shaderc', 'spirv-tools', 'freetype', 'libpng', 'brotli',
                         'harfbuzz', 'graphite2', 'tinyxml2']
            if sys.platform == 'darwin':
                protected.extend(['moltenvk', 'libvulkan'])
            apple_system = sys.platform == 'darwin' and (str(path).startswith('/System/Library/') or str(path).startswith('/usr/lib/'))
            if not apple_system and any(name in basename for name in protected):
                raise RuntimeError(f'packaged component loaded through an unexpected filename: {path}')
            # Include every external module for inspection, and reject SDK copies of lazy providers.
            if 'vulkansdk' in text.lower() and any(word in basename for word in ('vulkan', 'shaderc', 'molten')):
                raise RuntimeError(f'Vulkan provider resolved from development SDK: {path}')
            loaded.append({'path': text, 'class': 'external'})
    core = next(p for p in binary_hashes if Path(p).name.lower() in ('libdatoviz.so', 'libdatoviz.dylib', 'datoviz.dll'))
    required = {core}
    required.update(p for p in binary_hashes if 'shaderc' in Path(p).name.lower())
    if render and sys.platform == 'darwin':
        required.update(p for p in binary_hashes if Path(p).name in ('libvulkan.1.dylib', 'libMoltenVK.dylib'))
    missing = required - seen
    if missing:
        raise RuntimeError(f'required lazy-loaded components were not observed: {sorted(missing)}')
    return {'loaded_modules': loaded, 'not_exercised': sorted(set(binary_hashes) - seen)}


def audit_runtime(python: Path, work: Path, wheel: Path, *, render: bool, validation: bool) -> None:
    """Run strict installed-artifact controls; unavailable capability is a failure."""
    from .validate import _PYTHON_RENDER_EXAMPLE
    from .native_formats import native_format
    destination = work / 'runtime-audit'
    destination.mkdir()
    relocation = destination / 'relocated wheel with spaces'
    relocation.mkdir()
    result = {'schema': 'datoviz.wheel-runtime-audit.v1', 'wheel': {'name': wheel.name,
              'sha256': hashlib.sha256(wheel.read_bytes()).hexdigest()}, 'status': 'fail',
              'auditor_sha256': runtime_audit_identity(),
              'gates': {'relocation_and_loader_paths': 'pending', 'release_validation_default_off': 'pending',
                        'render_without_layers': 'pending' if render else 'not-run',
                        'validation_positive_control': 'pending' if validation else 'not-run'}}
    def run(name, args, env):
        p = subprocess.run(list(map(str, args)), env=env, cwd=destination, text=True, capture_output=True)
        (destination / (name + '.log')).write_text(p.stdout + '\nSTDERR:\n' + p.stderr)
        if p.returncode:
            raise RuntimeError(f'{name} failed ({p.returncode}); see {destination / (name + ".log")}')
        return p
    try:
        positive_env = validation_environment(python, destination) if validation else None
        hashes = {}
        with zipfile.ZipFile(wheel) as archive:
            for name in archive.namelist():
                if (not name.startswith(('datoviz/', 'datoviz.libs/')) and
                    '.dist-info/licenses/' not in name) or name.endswith('/'):
                    continue
                if '..' in Path(name).parts or '\\' in name:
                    raise ValueError(f'unsafe wheel path: {name}')
                data = archive.read(name)
                path = relocation / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                if native_format(data):
                    hashes[name] = hashlib.sha256(data).hexdigest()
        env = isolated_environment(python)
        # An empty layer path plus loader disable control proves the normal render needs no layers.
        layer_dir = destination / 'empty-layers'
        layer_dir.mkdir()
        env.update(VK_LAYER_PATH=str(layer_dir), VK_LOADER_LAYERS_DISABLE='~all~')
        source = destination / 'consumer'
        source.mkdir()
        shutil.copy2(ROOT / 'tools/release_wheels/runtime_policy_probe.c', source / 'main.c')
        (source / 'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.21)\nproject(runtime_policy C)\nfind_package(datoviz REQUIRED)\nadd_executable(probe main.c)\ntarget_link_libraries(probe PRIVATE datoviz::datoviz ${CMAKE_DL_LIBS})\ndatoviz_copy_runtime_dlls(probe)\n')
        build = source / 'build'
        run('configure', ['cmake', '-S', source, '-B', build, '-GNinja', '-DCMAKE_BUILD_TYPE=Release',
            '-Ddatoviz_DIR=' + str(relocation / 'datoviz/lib/cmake/datoviz')], os.environ.copy())
        run('build', ['cmake', '--build', build], os.environ.copy())
        executable = build / ('probe.exe' if os.name == 'nt' else 'probe')
        if os.name == 'nt':
            env['PATH'] = str(relocation / 'datoviz') + os.pathsep + env['PATH']
        run('default-policy', [executable, 'default'], env)
        result['gates']['release_validation_default_off'] = 'pass'
        script = destination / 'probe.py'
        inventory = Path(__file__).with_name('runtime_inventory.py').read_text()
        code = 'import sys,json,ctypes\nfrom pathlib import Path\nsys.path.insert(0,' + repr(str(relocation)) + ')\n'
        # Snapshot Python's own CRT files before any wheel code can load additional libraries.
        code += inventory.replace('from __future__ import annotations', '')
        code += '\npython_runtime=python_runtime_modules()\n'
        code += 'import datoviz,datoviz.raw as d\nassert Path(datoviz.__file__).resolve().is_relative_to(Path(' + repr(str(relocation)) + '))\n'
        code += 'request=d.DvzShaderCompileRequest(stage=d.DVZ_SHADER_STAGE_VERTEX,profile=d.DVZ_SHADER_PROFILE_GRAPHICS,source=b"#version 450\\nvoid main(){gl_Position=vec4(0);}",source_size=0,source_name=b"audit.vert",entry_point=b"main")\nrequest.source_size=len(request.source)\nresult=d.DvzShaderCompileResult()\nassert d.dvz_shader_compile(ctypes.byref(request),ctypes.byref(result))==d.DVZ_SHADER_COMPILE_SUCCESS\nassert result.spirv_size>0\nd.dvz_shader_compile_result_destroy(ctypes.byref(result))\n'
        if render:
            code += _PYTHON_RENDER_EXAMPLE + '\n'
        code += '\nPath("loaded-modules.json").write_text(json.dumps(loaded_modules()))\n'
        code += '\nPath("python-runtime.json").write_text(json.dumps(python_runtime))\n'
        script.write_text(code)
        run('relocated-runtime', [python, '-I', script], env)
        modules = json.loads((destination / 'loaded-modules.json').read_text())
        python_runtime = json.loads((destination / 'python-runtime.json').read_text())
        result['python_runtime'] = python_runtime
        result.update(verify_modules(modules, relocation, hashes, render=render, python_runtime=python_runtime))
        result['gates']['relocation_and_loader_paths'] = 'pass'
        if render:
            if not (destination / 'python_render_example.png').is_file():
                raise RuntimeError('required no-layer render did not produce a capture')
            result['gates']['render_without_layers'] = 'pass'
        if validation:
            if os.name == 'nt':
                positive_env['PATH'] = str(relocation / 'datoviz') + os.pathsep + positive_env['PATH']
            loader = str(relocation / 'datoviz/libvulkan.1.dylib') if sys.platform == 'darwin' else 'vulkan-1.dll' if os.name == 'nt' else 'libvulkan.so.1'
            p = run('validation-control', [executable, 'validation', loader], positive_env)
            if not any(marker in p.stderr + p.stdout for marker in ('SYNC-HAZARD-WRITE-AFTER-WRITE', 'WRITE_AFTER_WRITE')):
                raise RuntimeError('validation counter increased without the expected synchronization diagnostic')
            result['gates']['validation_positive_control'] = 'pass'
        result['status'] = 'pass'
    except Exception as exc:
        result['error'] = str(exc)
        raise
    finally:
        result['logs'] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                          for p in sorted(destination.glob('*.log'))}
        (destination / 'report.json').write_text(json.dumps(result, indent=2) + '\n')
