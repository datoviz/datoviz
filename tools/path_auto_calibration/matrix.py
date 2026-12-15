"""Freeze and run a serial exact-source consumer calibration experiment."""

from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
import shutil
import signal
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WIDTH = float(format(2.7777776718139648, '.9g'))


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_fixture_identity(exe, hashes):
    """Reject stale fixtures before creating or resuming a measurement generation."""
    identity_path = exe.with_name('identity.json')
    identity = json.loads(identity_path.read_text())
    if (
        identity.get('source_sha256') != hashes
        or identity.get('fixture_sha256') != digest(exe.with_name('bench.c'))
        or identity.get('executable_sha256') != digest(exe)
    ):
        raise SystemExit('Fixture source or executable identity changed; rebuild the fixture.')
    if identity.get('private_profile_override') is not False:
        raise SystemExit('Fixed-mode measurement requires a fixture without private profiles.')
    return digest(identity_path)


def specifications():
    configurations = []
    for n in [8192, 40000, 200000, 1000000]:
        for w, h in [(640, 360), (900, 450), (1600, 900)]:
            for phase in ['cached', 'changed', 'update']:
                configurations.append(('training', n, w, h, 1, 'wave', phase))
    for n in [40000, 200000]:
        for phase in ['partial', 'style', 'cpuwarm', 'stylewarm', 'resize', 'reset']:
            configurations.append(('training', n, 900, 450, 1, 'wave', phase))
    for pattern in ['zoom4', 'zoom16']:
        for phase in ['cached', 'changed', 'update']:
            configurations.append(('training', 200000, 900, 450, 1, pattern, phase))
    configurations += [
        ('holdout', 65536, 1100, 600, 1, 'flat', 'cached'),
        ('holdout', 350000, 1280, 720, 1, 'alternating', 'update'),
        ('holdout', 90000, 1000, 500, 4, 'gaps', 'partial'),
        ('holdout', 600000, 1366, 768, 1, 'ramp', 'cpuwarm'),
        ('holdout', 150000, 800, 480, 1, 'steps', 'style'),
        ('holdout', 250000, 1200, 650, 1, 'zoom8', 'changed'),
        ('holdout', 700000, 1400, 800, 1, 'wave', 'reset'),
        ('holdout', 120000, 1100, 600, 1, 'flat', 'stylewarm'),
    ]
    specs = []
    for i, (split, n, w, h, runs, pattern, phase) in enumerate(configurations):
        for gpu in [0, 1]:
            for mode in [0, 2] if i % 2 == 0 else [2, 0]:
                name = f'{split}-g{gpu}-m{mode}-n{n}-w{w}-h{h}-r{runs}-{pattern}-{phase}'
                specs.append(
                    dict(
                        name=name,
                        split=split,
                        route='borrowed',
                        gpu=gpu,
                        mode=mode,
                        rows=n,
                        columns=w,
                        height=h,
                        runs=runs,
                        pattern=pattern,
                        phase=phase,
                        iterations=5,
                        stroke_width=WIDTH,
                    )
                )
    return specs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixture', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--gpu-lock', type=Path, required=True)
    a = parser.parse_args()
    out = a.output.resolve()
    exe = a.fixture.resolve()
    source = exe.with_name('bench.c')
    specs = specifications()
    base_env = os.environ.copy()
    for name in [
        'DVZ_CALIBRATION_WARM_STROKED',
        'DVZ_CALIBRATION_CAPTURE',
        'DVZ_CALIBRATION_VALIDATION',
    ]:
        if name in base_env:
            raise SystemExit(f'Unexpected calibration variable: {name}')
    base_env.update(
        DVZ_CALIBRATION_DESKTOP='1',
        DVZ_CALIBRATION_ATTACHMENTS='1',
        DVZ_CALIBRATION_WIDTH=str(WIDTH),
    )
    env_names = [
        'DISPLAY',
        'WAYLAND_DISPLAY',
        'LD_LIBRARY_PATH',
        'VK_DRIVER_FILES',
        'VK_ICD_FILENAMES',
        'VK_LAYER_PATH',
        'VK_INSTANCE_LAYERS',
        'VK_LOADER_LAYERS_ENABLE',
        'VK_LOADER_LAYERS_DISABLE',
        'VK_LOADER_SETTINGS_PATH',
        'MESA_VK_DEVICE_SELECT',
        'DRI_PRIME',
        '__NV_PRIME_RENDER_OFFLOAD',
        'DVZ_CALIBRATION_DESKTOP',
        'DVZ_CALIBRATION_ATTACHMENTS',
        'DVZ_CALIBRATION_WIDTH',
    ]
    paths = subprocess.check_output(
        ['git', 'ls-files', '-z', '--', 'src', 'include', 'external', 'CMakeLists.txt', 'cmake'],
        cwd=ROOT,
        text=True,
    ).split('\0')
    hashes = {
        p: digest(ROOT / p) for p in paths if p and (ROOT / p).is_file() and '/tests/' not in p
    }
    fixture_identity_sha256 = verify_fixture_identity(exe, hashes)
    out.mkdir(parents=True, exist_ok=True)
    manifest_path = out / 'source-identity.json'
    manifest = {
        'schema': 'datoviz.consumer-calibration.v1',
        'expected_runs': specs,
        'source_sha256': hashes,
        'head': subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
        'probe_sha256': digest(source),
        'executable_sha256': digest(exe),
        'build_identity_sha256': fixture_identity_sha256,
        'runner_sha256': digest(Path(__file__)),
        'timing_objective': 'Completed native borrowed frame with device completion; excludes authoring setters, query/reset work, presentation and readback.',
    }
    if manifest_path.exists():
        previous = json.loads(manifest_path.read_text())
        if previous != manifest:
            raise SystemExit('Exact source/fixture/protocol changed; use a fresh generation.')
    else:
        mem = dict(line.split(':', 1) for line in Path('/proc/meminfo').read_text().splitlines())
        available = int(mem['MemAvailable'].split()[0])
        assert available > 12 * 1024 * 1024
        (out / 'memory-preflight.json').write_text(
            json.dumps(
                {
                    'available_kib': available,
                    'max_samples': 1000000,
                    'process_estimate_gib': 4,
                    'headroom_gib': 8,
                    'serial': True,
                },
                indent=2,
            )
            + '\n'
        )
        manifest_path.write_text(json.dumps(manifest, indent=2) + '\n')
        identity_dir = out / 'fixture-identity'
        identity_dir.mkdir(exist_ok=True)
        shutil.copy2(source, identity_dir / 'bench.c')
        shutil.copy2(exe, identity_dir / 'bench')
        shutil.copy2(exe.with_name('identity.json'), identity_dir / 'identity.json')
        shutil.copy2(Path(__file__), identity_dir / 'matrix.py')
        for p in hashes:
            target = out / 'algorithm-source' / p
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(ROOT / p, target)
    identity = {
        'fixture_sha256': digest(source),
        'executable_sha256': digest(exe),
        'source_manifest_sha256': digest(manifest_path),
        'environment': {k: base_env.get(k) for k in env_names},
    }
    receipt = out / 'runs.json'
    results = []
    if receipt.exists():
        previous = json.loads(receipt.read_text())
        if previous['identity'] != identity:
            raise SystemExit('Environment changed; use a fresh generation.')
        results = previous['runs']
    completed = {r['name']: r for r in results}
    with a.gpu_lock.open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        for i, s in enumerate(specs):
            dest = out / (s['name'] + '.json')
            if s['name'] in completed:
                assert completed[s['name']]['exit_code'] == 0 and completed[s['name']][
                    'data_sha256'
                ] == digest(dest)
                continue
            env = dict(base_env, DVZ_CALIBRATION_HEIGHT=str(s['height']))
            argv = [
                str(exe),
                s['route'],
                str(s['gpu']),
                str(s['mode']),
                str(s['rows']),
                str(s['columns']),
                str(s['runs']),
                s['pattern'],
                s['phase'],
                str(s['iterations']),
                str(dest),
            ]
            start = time.monotonic()
            with (out / (s['name'] + '.log')).open('w') as stream:
                proc = subprocess.Popen(
                    argv, env=env, stdout=stream, stderr=subprocess.STDOUT, start_new_session=True
                )
                try:
                    code = proc.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
                    proc.wait()
                    code = -9
            row = {
                'name': s['name'],
                'split': s['split'],
                'exit_code': code,
                'wall_s': time.monotonic() - start,
            }
            if code == 0:
                data = json.loads(dest.read_text())
                assert len(data['samples']) == 8 and data['validation_errors'] == 0
                assert data['vendor_id'] == (4318 if s['gpu'] == 0 else 32902), 'GPU order changed'
                row['data_sha256'] = digest(dest)
            results.append(row)
            receipt.write_text(
                json.dumps({'identity': identity, 'runs': results}, indent=2) + '\n'
            )
            print(f'{i + 1}/{len(specs)} {s["name"]} {row["wall_s"]:.2f}s', flush=True)
            if code:
                raise SystemExit(f'Failed native run {s["name"]}: {code}')
    print('Completed frozen generation:', len(results))


if __name__ == '__main__':
    main()
