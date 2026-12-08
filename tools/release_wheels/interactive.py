#!/usr/bin/env python3
"""Prepare and run an exact-wheel interactive release batch on the local desktop."""

from __future__ import annotations

import argparse
import copy
import ctypes
import hashlib
import html
import importlib.util
import json
import os
import runpy
import shutil
import subprocess
import sys
import types
import venv
from datetime import datetime, timezone
from pathlib import Path

# The first scene also covers quickstart; the last reopens it after the other demos.
SCENES = {
    'scatter-panzoom': (
        'panzoom',
        ('exact-wheel-quickstart', 'scatter-panzoom'),
        'Drag and zoom the points. Resize, then close the window.',
    ),
    'arcball-3d': (
        'controller_arcball',
        ('arcball-3d',),
        'Rotate and zoom the cube. Check responsiveness, then close.',
    ),
    'text-resize': (
        'text_block',
        ('text-resize',),
        'Resize small/large and maximize/restore. Inspect the text, then close.',
    ),
    'image-probe': (
        'image_probe',
        ('image-probe',),
        'Move and click over the image. Check probe feedback, then close.',
    ),
    'textured-mesh': (
        'mesh_texture',
        ('textured-mesh',),
        'Inspect the texture and geometry. Resize, then close.',
    ),
    'picking': (
        'picking',
        ('picking',),
        'Hover over markers and click. Check highlighting and selection, then close.',
    ),
    'close-reopen': (
        'panzoom',
        ('close-reopen',),
        'The first scene has reopened. Check it responds and closes cleanly.',
    ),
}
SCRUB = (
    'VULKAN_SDK',
    'VK_LAYER_PATH',
    'VK_ADD_LAYER_PATH',
    'VK_INSTANCE_LAYERS',
    'VK_ICD_FILENAMES',
    'VK_DRIVER_FILES',
    'PYTHONPATH',
    'DATOVIZ_LIBRARY',
    'DATOVIZ_DEV_ROOT',
    'DVZ_VULKAN_LOADER_LIBRARY',
    'LD_LIBRARY_PATH',
    'DYLD_LIBRARY_PATH',
    'DYLD_FALLBACK_LIBRARY_PATH',
    'DVZ_PYTHON_GALLERY_SMOKE',
    'DVZ_PYTHON_GALLERY_SMOKE_FRAMES',
    'DVZ_PYTHON_GALLERY_CAPTURE',
)


def now():
    """Return an explicit UTC timestamp."""
    return datetime.now(timezone.utc).isoformat()


def digest(path):
    """Hash the exact file bytes."""
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def read(path):
    """Read a UTF-8 evidence record."""
    return json.loads(Path(path).read_text(encoding='utf8'))


def write(path, value):
    """Atomically replace a local evidence record."""
    path = Path(path)
    temporary = path.with_suffix(path.suffix + '.tmp')
    temporary.write_text(json.dumps(value, indent=2) + '\n', encoding='utf8')
    temporary.replace(path)


def python_path(batch):
    """Locate the batch interpreter without resolving its venv symlink."""
    return batch / 'venv' / ('Scripts/python.exe' if os.name == 'nt' else 'bin/python')


def binding(evidence):
    """Select the immutable physical candidate identity."""
    return {
        key: evidence[key]
        for key in ('version', 'campaign', 'machine_id', 'mode', 'artifact_checksums')
    }


def load_batch(batch, evidence_dir=None):
    """Verify the candidate, operator and pinned demo identities."""
    manifest = read(batch / 'batch.json')
    if digest(batch / 'interactive.py') != manifest['runner_sha256']:
        raise ValueError('interactive runner changed; prepare a new batch')
    if digest(batch / 'wheel' / manifest['wheel']['name']) != manifest['wheel']['sha256']:
        raise ValueError('selected wheel changed')
    if (
        binding(read((evidence_dir or Path(manifest['evidence_dir'])) / 'evidence.json'))
        != manifest['evidence']
    ):
        raise ValueError('physical evidence belongs to a different candidate or machine')
    for name, sha in manifest['demo_sha256'].items():
        if '\\' in name or ':' in name or Path(name).is_absolute() or '..' in Path(name).parts:
            raise ValueError('demo receipt paths must be portable relative paths')
        if digest(batch / 'source' / name) != sha:
            raise ValueError(f'pinned demo source changed: {name}')
    return manifest


def prepare(args):
    # The automated physical report supplies the authoritative candidate and wheel identity.
    """Stage matching inputs and install a wheel without opening native windows."""
    evidence = read(args.evidence_dir / 'evidence.json')
    wheel = evidence['artifact_checksums']['wheel']
    source = read(args.source_manifest)
    if evidence['mode'] != 'physical' or evidence['status'] != 'pass':
        raise ValueError('prepare requires passing automated physical evidence')
    if (
        source['commit'] != evidence['campaign']['artifact_commit']
        or source['version'] != evidence['version']
    ):
        raise ValueError('source archive and physical evidence identity mismatch')
    if args.wheel.name != wheel['name'] or digest(args.wheel) != wheel['sha256']:
        raise ValueError('wheel does not match the physical evidence')
    batch = args.output_dir.resolve()
    if batch.exists():
        raise ValueError('batch destination already exists; choose a fresh directory')
    # Validate the archive through the same staging entry point used by release builders.
    adjacent = Path(__file__).with_name('stage_source.py')
    if adjacent.is_file():
        spec = importlib.util.spec_from_file_location('release_stage_source', adjacent)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        stage_source = module.stage_source
    else:
        from tools.release_wheels.stage_source import stage_source
    stage_source(args.source_manifest, batch / 'source', source['commit'])
    (batch / 'wheel').mkdir()
    shutil.copyfile(args.wheel, batch / 'wheel' / wheel['name'])
    shutil.copyfile(__file__, batch / 'interactive.py')
    demo_files = sorted((batch / 'source/examples/python/gallery').rglob('*.py'))
    if not demo_files:
        raise ValueError('source archive contains no Python gallery demos')
    for module, _, _ in SCENES.values():
        if not (batch / f'source/examples/python/gallery/features/{module}.py').is_file():
            raise ValueError(f'source archive is missing demo {module}')
    manual_ids = {item['id'] for item in evidence['manual']['scenarios']}
    if manual_ids != {i for _, ids, _ in SCENES.values() for i in ids}:
        raise ValueError('manual scenario contract changed; update the interactive batch')
    manifest = {
        'schema': 'datoviz.interactive-batch.v1',
        'created_at_utc': now(),
        'source': source,
        'wheel': wheel,
        'evidence': binding(evidence),
        'evidence_dir': str(args.evidence_dir.resolve()),
        'runner_sha256': digest(batch / 'interactive.py'),
        'demo_sha256': {p.relative_to(batch / 'source').as_posix(): digest(p) for p in demo_files},
    }
    gpu = read(args.gpu_selection) if getattr(args, 'gpu_selection', None) else None
    if gpu is not None:
        validate_gpu_selection(gpu)
        manifest['gpu_selection'] = gpu
    write(batch / 'batch.json', manifest)
    manual = copy.deepcopy(evidence['manual'])
    manual.update(state='pending', approved_by='', approved_at_utc='')
    for item in manual['scenarios']:
        item.update(status='pending', observation='')
    manual['batch_identity'] = {
        'source_commit': source['commit'],
        'wheel_sha256': wheel['sha256'],
        'machine_id': evidence['machine_id'],
    }
    if gpu is not None:
        manual['batch_identity']['gpu_selection'] = gpu
    write(batch / 'observations.json', manual)
    venv.EnvBuilder(with_pip=True).create(batch / 'venv')
    with (batch / 'install.log').open('w', encoding='utf8') as log:
        subprocess.run(  # noqa: S603 - configured operator argv
            [
                str(python_path(batch)),
                '-I',
                '-m',
                'pip',
                'install',  # noqa: S603, S607 - controlled operator argv
                '--disable-pip-version-check',
                str(batch / 'wheel' / wheel['name']),
            ],
            stdout=log,
            stderr=subprocess.STDOUT,
            check=True,
            env=clean_environment(),
        )
    # Launchers use the local venv and copied runner, without requiring the checkout or just.
    (batch / 'start.sh').write_text(
        '#!/bin/sh\nset -eu\ncd -- "$(dirname -- "$0")"\n'
        'exec ./venv/bin/python -I ./interactive.py run --batch . "$@"\n',
        encoding='utf8',
    )
    (batch / 'start.cmd').write_text(
        '@echo off\n"%~dp0venv\\Scripts\\python.exe" -I "%~dp0interactive.py" run '
        '--batch "%~dp0." %*\n',
        encoding='utf8',
    )
    subprocess.run(  # noqa: S603 - configured operator argv
        [
            str(python_path(batch)),
            '-I',
            str(batch / 'interactive.py'),  # noqa: S603, S607 - controlled operator argv
            'worker',
            '--batch',
            str(batch),
            '--check-only',
        ],
        check=True,
        env=clean_environment(),
    )
    report(batch, {'attempts': []})
    print(f'Prepared {batch}; the coordinator can start the attended batch when ready.')
    return 0


def clean_environment():
    """Remove development library, driver and smoke-mode overrides."""
    env = os.environ.copy()
    for key in SCRUB:
        env.pop(key, None)
    return env


def verify_installed(batch, manifest):
    """Compare the installed package and bindings with the selected artifacts."""
    import zipfile

    spec = importlib.util.find_spec('datoviz')
    if spec is None or spec.origin is None:
        raise ValueError('Datoviz is not installed')
    package = Path(spec.origin).resolve().parent
    if not package.is_relative_to((batch / 'venv').resolve()):
        raise ValueError('Datoviz import is outside the batch environment')
    verified = 0
    with zipfile.ZipFile(batch / 'wheel' / manifest['wheel']['name']) as z:
        for name in z.namelist():
            if name.startswith(('datoviz/', 'datoviz.libs/')) and not name.endswith('/'):
                if (package.parent / name).read_bytes() != z.read(name):
                    raise ValueError(f'installed wheel payload changed: {name}')
                verified += 1
    if verified == 0:
        raise ValueError('wheel has no Datoviz payload')
    # Prevent an unrelated wheel from being paired with matching-looking demo metadata.
    for name in ['_ctypes.py', '_array_facade.py']:
        if (package / name).read_bytes() != (batch / 'source/datoviz' / name).read_bytes():
            raise ValueError('wheel bindings do not match the identified source')
    return package, verified


def validate_gpu_selection(gpu):
    """Require an explicit, checksummed Windows driver and stable hardware IDs."""
    if set(gpu) != {'icd_manifest', 'icd_sha256', 'vendor_id', 'device_id', 'name'}:
        raise ValueError('invalid GPU selection fields')
    if not gpu['icd_manifest'] or not gpu['name']:
        raise ValueError('GPU selection requires a driver and adapter name')
    if len(gpu['icd_sha256']) != 64 or any(c not in '0123456789abcdef' for c in gpu['icd_sha256']):
        raise ValueError('invalid ICD checksum')
    for key in ['vendor_id', 'device_id']:
        if type(gpu[key]) is not int or not 0 <= gpu[key] <= 0xFFFFFFFF:
            raise ValueError('invalid GPU hardware ID')


def selected_gpu_environment(gpu):
    """Apply a private per-process driver restriction before loading Vulkan."""
    validate_gpu_selection(gpu)
    if sys.platform != 'win32':
        raise ValueError('explicit ICD selection is currently Windows-only')
    driver = Path(gpu['icd_manifest']).resolve()
    if digest(driver) != gpu['icd_sha256']:
        raise ValueError('selected Vulkan driver manifest changed')
    # Windows loader resolves relative DLL entries using native path separators.
    os.environ['VK_DRIVER_FILES'] = str(driver)
    os.environ['VK_ICD_FILENAMES'] = str(driver)


def adapter_info(instance, loader=None):
    """Query the app's own Vulkan instance, rejecting ambiguous adapter selection."""
    if not instance:
        raise ValueError('app has no Vulkan instance')
    loader = loader or ctypes.WinDLL('vulkan-1.dll')
    get_proc = loader.vkGetInstanceProcAddr
    get_proc.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    get_proc.restype = ctypes.c_void_p
    call = getattr(ctypes, 'WINFUNCTYPE', ctypes.CFUNCTYPE)

    def proc(name, *args):
        address = get_proc(instance, name)
        if not address:
            raise ValueError('Vulkan adapter query unavailable')
        return call(*args)(address)

    enumerate_devices = proc(
        b'vkEnumeratePhysicalDevices',
        ctypes.c_int32,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_void_p),
    )
    count = ctypes.c_uint32()
    if enumerate_devices(instance, ctypes.byref(count), None) != 0 or count.value != 1:
        raise ValueError('GPU-pinned app must enumerate exactly one physical device')
    devices = (ctypes.c_void_p * 1)()
    if enumerate_devices(instance, ctypes.byref(count), devices) != 0 or count.value != 1:
        raise ValueError('GPU enumeration changed')
    properties = proc(b'vkGetPhysicalDeviceProperties', None, ctypes.c_void_p, ctypes.c_void_p)
    # VkPhysicalDeviceProperties is a frozen Vulkan 1.0 ABI (824 bytes on Windows x64).
    # Keep ample aligned storage; only read its five uint32 fields and deviceName prefix.
    storage = (ctypes.c_uint64 * 512)()
    properties(devices[0], ctypes.byref(storage))
    prefix = ctypes.string_at(ctypes.addressof(storage), 276)
    import struct

    api, driver, vendor, device, device_type = struct.unpack_from('=5I', prefix)
    return {
        'name': prefix[20:276].split(b'\0', 1)[0].decode('utf8'),
        'vendor_id': vendor,
        'device_id': device,
        'api_version': api,
        'driver_version': driver,
        'device_type': device_type,
        'physical_device_count': 1,
    }


def check_adapter(gpu, actual):
    """Reject requested-versus-observed mismatches before opening a view."""
    if actual.get('physical_device_count') != 1 or any(
        actual.get(key) != gpu[key] for key in ['vendor_id', 'device_id', 'name']
    ):
        raise ValueError('app GPU does not match the selected adapter')


def gpu_receipts(log, gpu):
    """Recover actual app identities from the retained worker log."""
    receipts = []
    for line in log.splitlines():
        if line.startswith('{"selected_app_gpu":'):
            actual = json.loads(line)['selected_app_gpu']
            check_adapter(gpu, actual)
            receipts.append(actual)
    if not receipts:
        raise ValueError('worker did not record its actual app GPU')
    return receipts


def worker(args):
    """Run one pinned demo with imports isolated to the installed wheel."""
    if not sys.flags.isolated:
        raise ValueError('workers require python -I')
    batch = args.batch.resolve()
    manifest = load_batch(batch)
    package, verified = verify_installed(batch, manifest)
    print(
        json.dumps(
            {
                'wheel_sha256': manifest['wheel']['sha256'],
                'source_commit': manifest['source']['commit'],
                'installed_package': str(package),
                'verified_files': verified,
            }
        ),
        flush=True,
    )
    if args.check_only:
        return 0
    gpu = manifest.get('gpu_selection')
    if gpu:
        selected_gpu_environment(gpu)
    handles = []
    if os.name == 'nt':
        for directory in [package, package / 'lib', package.parent / 'datoviz.libs']:
            if directory.is_dir():
                handles.append(os.add_dll_directory(str(directory)))
    import datoviz

    if Path(datoviz.__file__).resolve().parent != package:
        raise ValueError('unexpected Datoviz import')
    examples = types.ModuleType('examples')
    examples.__path__ = [str(batch / 'source/examples')]
    sys.modules['examples'] = examples
    if args.preflight:
        os.environ['DVZ_PYTHON_GALLERY_SMOKE'] = '1'
        os.environ['DVZ_PYTHON_GALLERY_SMOKE_FRAMES'] = '3'
        os.environ['DVZ_PYTHON_GALLERY_CAPTURE'] = str(
            batch / 'preflight-captures' / (args.scene + '.png')
        )
    from examples.python.gallery import common

    if gpu:
        original_app = datoviz.dvz_app

        def pinned_app(scene):
            app = original_app(scene)
            if not app:
                raise ValueError('selected GPU app creation failed')
            try:
                actual = adapter_info(datoviz.dvz_app_vk_instance(app))
                check_adapter(gpu, actual)
                print(json.dumps({'selected_app_gpu': actual}), flush=True)
            except BaseException:
                datoviz.dvz_app_destroy(app)
                raise
            return app

        datoviz.dvz_app = pinned_app

    original_view = common._view

    def titled_view(app, figure, title):
        return original_view(app, figure, 'Release check: ' + args.scene + ' | Close to continue')

    common._view = titled_view
    runpy.run_module(
        'examples.python.gallery.features.' + SCENES[args.scene][0], run_name='__main__'
    )
    return 0


def report(batch, result):
    """Write a dark report that keeps human observations pending."""
    instructions = (
        '<ol>'
        + ''.join(
            '<li><b>' + html.escape(scene) + '</b>: ' + html.escape(item[2]) + '</li>'
            for scene, item in SCENES.items()
        )
        + '</ol>'
    )
    rows = ''.join(
        '<tr><td>'
        + html.escape(r['scene'])
        + '</td><td>'
        + html.escape(r['status'])
        + '</td><td><a href="'
        + r['log']
        + '">log</a></td></tr>'
        for r in result['attempts']
    )
    (batch / 'index.html').write_text(
        '<!doctype html><html lang="en"><meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width">'
        '<title>Interactive release batch</title>'
        '<style>html{color-scheme:dark}body{background:#10151d;color:#e8edf5;max-width:900px;'
        'margin:auto;padding:24px;font:16px/1.6 system-ui;overflow-wrap:anywhere}'
        'a{color:#8ac7ff}table{width:100%;border-collapse:collapse}td,th{padding:10px;'
        'border:1px solid #455469}</style><h1>Interactive release batch</h1>'
        '<p>Human observations remain pending. A clean process exit is an automated result.</p>'
        '<p>After the whole batch, send your feedback to the coordinator. '
        'Ask the coordinator to replay a scene when needed.</p>'
        + instructions
        + '<table><tr><th>Scene</th><th>Process result</th><th>Evidence</th></tr>'
        + rows
        + '</table></html>',
        encoding='utf8',
    )


def run_batch(args):
    """Launch scenes sequentially and retain every execution attempt."""
    batch = args.batch.resolve()
    manifest = load_batch(batch)
    # Preparation may use another Python; always launch workers inside the selected wheel venv.
    path = batch / ('preflight.json' if args.preflight else 'session.json')
    result = (
        read(path)
        if path.exists()
        else {
            'schema': 'datoviz.interactive-session.v1',
            'wheel': manifest['wheel'],
            'source': manifest['source'],
            'runner_sha256': manifest['runner_sha256'],
            'human_observations': 'pending',
            'mode': 'preflight' if args.preflight else 'interactive',
            'attempts': [],
        }
    )
    if (
        result['wheel'] != manifest['wheel']
        or result['source'] != manifest['source']
        or result['runner_sha256'] != manifest['runner_sha256']
    ):
        raise ValueError('session belongs to a different batch')
    if manifest.get('gpu_selection') != result.get('gpu_selection') and path.exists():
        raise ValueError('session belongs to a different GPU selection')
    if manifest.get('gpu_selection'):
        result['gpu_selection'] = manifest['gpu_selection']
    (batch / 'logs').mkdir(exist_ok=True)
    scenes = args.scene or list(SCENES)
    for index, scene in enumerate(scenes, 1):
        print(f'\n{index}/{len(scenes)}: {scene}\n{SCENES[scene][2]}', flush=True)
        number = len(result['attempts']) + 1
        rel = f'logs/{"preflight" if args.preflight else "interactive"}-{number:03}-{scene}.log'
        row = {'scene': scene, 'started_at_utc': now(), 'status': 'running', 'log': rel}
        result['attempts'].append(row)
        write(path, result)
        cmd = [
            str(python_path(batch)),
            '-I',
            str(batch / 'interactive.py'),
            'worker',
            '--batch',
            str(batch),
            '--scene',
            scene,
        ]
        if args.preflight:
            cmd.append('--preflight')
        with (batch / rel).open('w', encoding='utf8') as log:
            child = subprocess.Popen(  # noqa: S603 - configured operator argv
                cmd,
                stdout=log,
                stderr=subprocess.STDOUT,  # noqa: S603, S607 - controlled operator argv
                env=clean_environment(),
                cwd=batch,
            )
            try:
                code = child.wait(timeout=90 if args.preflight else None)
            except (KeyboardInterrupt, subprocess.TimeoutExpired):
                child.terminate()
                try:
                    child.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
                row.update(
                    status='interrupted', finished_at_utc=now(), returncode=child.returncode
                )
                write(path, result)
                if not args.preflight:
                    report(batch, result)
                return 130
        if code == 0 and manifest.get('gpu_selection'):
            try:
                row['actual_app_gpus'] = gpu_receipts(
                    (batch / rel).read_text(encoding='utf8'), manifest['gpu_selection']
                )
            except ValueError as exc:
                row['gpu_error'] = str(exc)
                code = 1
        row.update(
            status='completed' if code == 0 else 'failed',
            returncode=code,
            finished_at_utc=now(),
            log_sha256=digest(batch / rel),
        )
        write(path, result)
        print(f'{scene}: {row["status"]}', flush=True)
    if not args.preflight:
        report(batch, result)
        print(
            '\nBatch finished. Send feedback after reviewing all scenes. '
            'Human approval is pending.'
        )
    return 1 if any(r['returncode'] != 0 for r in result['attempts'][-len(scenes) :]) else 0


def record(args):
    """Import explicit owner observations into the existing conformance gate."""
    batch = args.batch.resolve()
    evidence_dir = args.evidence_dir.resolve() if args.evidence_dir else None
    manifest = load_batch(batch, evidence_dir)
    observations = read(args.observations or batch / 'observations.json')
    identity = {
        'source_commit': manifest['source']['commit'],
        'wheel_sha256': manifest['wheel']['sha256'],
        'machine_id': manifest['evidence']['machine_id'],
    }
    if manifest.get('gpu_selection'):
        identity['gpu_selection'] = manifest['gpu_selection']
    if observations.get('batch_identity') != identity:
        raise ValueError('feedback belongs to a different candidate or machine')
    expected = {i for _, ids, _ in SCENES.values() for i in ids}
    ids = [r['id'] for r in observations['scenarios']]
    if len(ids) != len(expected) or set(ids) != expected:
        raise ValueError('observations must cover the exact manual scenario set once')
    if not args.approved_by.strip():
        raise ValueError('an explicit observer identity is required')
    session = read(batch / 'session.json')
    if session.get('mode') != 'interactive':
        raise ValueError('offscreen preflight cannot support human approval')
    if (
        session['wheel'] != manifest['wheel']
        or session['source'] != manifest['source']
        or session['runner_sha256'] != manifest['runner_sha256']
    ):
        raise ValueError('interactive session identity mismatch')
    if session.get('gpu_selection') != manifest.get('gpu_selection'):
        raise ValueError('interactive GPU selection mismatch')
    passed = {r['id'] for r in observations['scenarios'] if r['status'] == 'pass'}
    for scene, (_, covered, _) in SCENES.items():
        if passed.intersection(covered):
            attempts = [r for r in session['attempts'] if r['scene'] == scene]
            if not attempts or attempts[-1]['status'] != 'completed':
                raise ValueError(f'no successful interactive execution for {scene}')
            if digest(batch / attempts[-1]['log']) != attempts[-1]['log_sha256']:
                raise ValueError(f'interactive log changed: {scene}')
            if manifest.get('gpu_selection'):
                actual = gpu_receipts(
                    (batch / attempts[-1]['log']).read_text(encoding='utf8'),
                    manifest['gpu_selection'],
                )
                if actual != attempts[-1].get('actual_app_gpus'):
                    raise ValueError('interactive adapter receipt mismatch')
    # Delegate approval and rejection to the existing release conformance gate.
    cmd = [
        sys.executable,
        str(batch / 'source/tools/release_wheels/conformance.py'),
        'approve',
        '--evidence-dir',
        str(evidence_dir or manifest['evidence_dir']),
        '--approved-by',
        args.approved_by,
    ]
    for item in observations['scenarios']:
        cmd += ['--result', f'{item["id"]}={item["status"]}:{item["observation"]}']
    return subprocess.run(cmd, check=False).returncode  # noqa: S603, S607 - controlled operator argv


def main(argv=None):
    """Dispatch the requested local release operation."""
    parser = argparse.ArgumentParser(description=__doc__)
    subs = parser.add_subparsers(dest='command', required=True)
    p = subs.add_parser(
        'prepare', help='install the selected wheel and stage matching demo sources'
    )
    for name in ['wheel', 'source-manifest', 'evidence-dir', 'output-dir']:
        p.add_argument('--' + name, type=Path, required=True)
    p.add_argument('--gpu-selection', type=Path, help='private driver and adapter identity JSON')
    for command in ['run', 'worker', 'record']:
        p = subs.add_parser(command)
        p.add_argument('--batch', type=Path, required=True)
        if command in ['run', 'worker']:
            p.add_argument(
                '--scene', choices=SCENES, action='append' if command == 'run' else 'store'
            )
            p.add_argument(
                '--preflight',
                action='store_true',
                help='offscreen only; never records human execution',
            )
        if command == 'worker':
            p.add_argument('--check-only', action='store_true')
        if command == 'record':
            p.add_argument('--observations', type=Path)
            p.add_argument('--approved-by', required=True)
            p.add_argument('--evidence-dir', type=Path, help='central physical evidence location')
    args = parser.parse_args(argv)
    if args.command == 'prepare':
        # Standalone copies only use run/worker/record; preparation runs from the checkout.
        sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
        return prepare(args)
    return {'run': run_batch, 'worker': worker, 'record': record}[args.command](args)


if __name__ == '__main__':
    raise SystemExit(main())
