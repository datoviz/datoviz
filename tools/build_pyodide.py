"""
Build the experimental scene-only side module for Pyodide 314.0.8.

Run with the bindings Python environment and an activated Emscripten 5.0.3 SDK.
Use a dedicated build directory. Never point this at a native or standalone WASM build.
"""

# Commands below are fixed SDK tools from the activated build environment.
# ruff: noqa: S603, S607

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DISABLE = (
    'BUILD_VK',
    'BUILD_CANVAS',
    'BUILD_APP',
    'BUILD_GUI',
    'BUILD_TESTING',
    'WITH_FREETYPE',
    'WITH_MSDF_ATLAS',
    'ENABLE_KVAZAAR',
    'WITH_GLFW',
)


def main() -> None:
    """Build and link a side module using the activated SDK."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('--glslc', default=shutil.which('glslc'))
    parser.add_argument('--jobs', default=4, type=int)
    args = parser.parse_args()
    version = subprocess.check_output(['emcc', '--version'], text=True).splitlines()[0]
    if not re.search(r'\b5\.0\.3\b', version):
        parser.error(f'Expected Emscripten 5.0.3, got {version}')
    if not args.glslc or args.jobs < 1:
        parser.error('Supply --glslc and a positive job count')
    build = args.build.resolve()
    marker = build / '.pyodide-build'
    if build.exists() and any(build.iterdir()) and not marker.exists():
        parser.error('Choose an empty directory or reuse a previous Pyodide build')
    build.mkdir(parents=True, exist_ok=True)
    marker.touch()
    flags = '-O1 -DNDEBUG -fPIC'
    subprocess.run(
        [
            'emcmake',
            'cmake',
            '-S',
            str(ROOT),
            '-B',
            str(build),
            f'-DDVZ_GLSLC_EXECUTABLE={args.glslc}',
            '-DCMAKE_POSITION_INDEPENDENT_CODE=ON',
            '-DCMAKE_BUILD_TYPE=Release',
            f'-DCMAKE_C_FLAGS_RELEASE={flags}',
            f'-DCMAKE_CXX_FLAGS_RELEASE={flags}',
            '-DCMAKE_SKIP_INSTALL_RULES=ON',
            f'-DPython3_EXECUTABLE={sys.executable}',
            '-DDVZ_WITH_ZLIB=ON',
            *(f'-DDVZ_{feature}=OFF' for feature in DISABLE),
        ],
        check=True,
    )
    subprocess.run(
        [
            'cmake',
            '--build',
            str(build),
            '--target',
            'datoviz',
            'datoviz_shader',
            '--parallel',
            str(args.jobs),
        ],
        check=True,
    )
    # Export only actual definitions requested by the generated Python API.
    # In particular don't turn missing desktop functions into WASM imports.
    archives = ['src/libdatoviz.a', 'src/shader/libdatoviz_shader.a']
    nm = subprocess.check_output(
        ['llvm-nm', '--defined-only', '--extern-only', *archives], text=True, cwd=build
    )
    bindings = (ROOT / 'datoviz/_ctypes.py').read_text(encoding='utf8')
    available = set(re.findall(r'= dvz\.(dvz_\w+)', bindings)) & set(nm.split())
    if not {'dvz_scene', 'dvz_figure_emit_frame'} <= available:
        raise RuntimeError('Scene exports missing. Check generated bindings and build options.')
    (build / 'exports.json').write_text(json.dumps(['_' + n for n in sorted(available)]))
    subprocess.run(
        [
            'em++',
            '-O1',
            '-sSIDE_MODULE=2',
            '-sEXPORTED_FUNCTIONS=@exports.json',
            *archives,
            '-o',
            'libdatoviz.so',
        ],
        cwd=build,
        check=True,
    )
    print(f'Built {build / "libdatoviz.so"} ({len(available)} scene and support exports)')


if __name__ == '__main__':
    main()
