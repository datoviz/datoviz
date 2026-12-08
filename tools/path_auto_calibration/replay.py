"""Replay actual AUTO against fixed modes without changing fitted coefficients."""

from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
import signal
import statistics
import subprocess
import time
from pathlib import Path


def cases():
    values = [
        ('cached', 200000, 900, 450, 1, 'wave', 'cached', 1, 2.77777767),
        ('update', 200000, 900, 450, 1, 'wave', 'update', 1, 2.77777767),
        ('large', 1000000, 900, 450, 1, 'wave', 'update', 1, 2.77777767),
        ('pan', 200000, 900, 450, 1, 'wave', 'changed', 1, 2.77777767),
        ('zoom', 200000, 900, 450, 1, 'zoom8', 'changed', 1, 2.77777767),
        ('gaps', 120000, 1100, 600, 4, 'gaps', 'partial', 1, 2.77777767),
        ('style', 160000, 1000, 500, 1, 'steps', 'stylewarm', 1, 2.77777767),
        ('resize', 180000, 1000, 500, 1, 'wave', 'resize', 1, 2.77777767),
        ('width-refusal', 200000, 900, 450, 1, 'wave', 'update', 1, 3.5),
        ('small-refusal', 1024, 900, 450, 1, 'wave', 'cached', 1, 2.77777767),
        ('sharing-refusal', 200000, 900, 450, 1, 'wave', 'update', 2, 2.77777767),
        ('raster-refusal', 200000, 2200, 450, 1, 'wave', 'update', 1, 2.77777767),
        ('sample-refusal', 1000001, 900, 450, 1, 'wave', 'update', 1, 2.77777767),
    ]
    return [
        dict(
            name=name,
            n=n,
            w=w,
            h=h,
            runs=runs,
            pattern=pattern,
            phase=phase,
            attachments=attachments,
            width=width,
        )
        for name, n, w, h, runs, pattern, phase, attachments, width in values
    ]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--fixture', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--gpu-lock', type=Path, required=True)
    a = p.parse_args()
    out = a.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    exe = a.fixture.resolve()

    def sha(p):
        return hashlib.sha256(p.read_bytes()).hexdigest()

    if (out / 'protocol.json').exists():
        raise SystemExit('Replay generation exists; preserve it and use a fresh directory.')
    specs = []
    for case in cases():
        for gpu in [0, 1]:
            for mode, warm in [(0, False), (2, False), (3, False), (3, True)]:
                specs.append(
                    dict(
                        case,
                        gpu=gpu,
                        mode=mode,
                        warm=warm,
                        id=f'{case["name"]}-g{gpu}-m{mode}-warm{int(warm)}',
                    )
                )
    protocol = {
        'fixture_sha256': sha(exe.with_name('bench.c')),
        'executable_sha256': sha(exe),
        'fixture_identity': json.loads(exe.with_name('identity.json').read_text()),
        'runs': specs,
        'captures': 'final completed frame; excluded from timings',
        'timing': 'Completed native borrowed frame; setters/query/reset separately recorded, no timed readback or presentation.',
    }
    (out / 'protocol.json').write_text(json.dumps(protocol, indent=2) + '\n')
    rows = []
    with a.gpu_lock.open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        for i, s in enumerate(specs):
            env = dict(
                os.environ,
                DVZ_CALIBRATION_DESKTOP='1',
                DVZ_CALIBRATION_HEIGHT=str(s['h']),
                DVZ_CALIBRATION_WIDTH=str(s['width']),
                DVZ_CALIBRATION_ATTACHMENTS=str(s['attachments']),
                DVZ_CALIBRATION_CAPTURE='1',
            )
            env.pop('DVZ_CALIBRATION_VALIDATION', None)
            env.pop('DVZ_CALIBRATION_WARM_STROKED', None)
            if s['warm']:
                env['DVZ_CALIBRATION_WARM_STROKED'] = '1'
            dest = out / (s['id'] + '.json')
            argv = [
                str(exe),
                'borrowed',
                str(s['gpu']),
                str(s['mode']),
                str(s['n']),
                str(s['w']),
                str(s['runs']),
                s['pattern'],
                s['phase'],
                '5',
                str(dest),
            ]
            started = time.monotonic()
            with (out / (s['id'] + '.log')).open('w') as stream:
                proc = subprocess.Popen(
                    argv, env=env, stdout=stream, stderr=subprocess.STDOUT, start_new_session=True
                )
                try:
                    code = proc.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
                    proc.wait()
                    code = -9
            row = {'id': s['id'], 'exit_code': code, 'wall_s': time.monotonic() - started}
            if code == 0:
                data = json.loads(dest.read_text())
                samples = data['samples']
                assert len(samples) == 8 and data['validation_errors'] == 0
                assert data['vendor_id'] == (4318 if s['gpu'] == 0 else 32902)
                assert all(
                    x['requested'] == (0 if s['warm'] and x['frame'] < 3 else s['mode'])
                    for x in samples
                )
                if 'refusal' in s['name'] and s['mode'] == 3:
                    assert all(x['effective'] == 0 for x in samples)
                row.update(
                    result_sha256=sha(dest),
                    capture_sha256=sha(dest.with_suffix('.json.rgba')),
                    effective=[x['effective'] for x in samples],
                    reasons=[x['reason'] for x in samples],
                    steady_median_ns=statistics.median(
                        x['end_to_end_wall_ns'] for x in samples[3:]
                    ),
                )
            rows.append(row)
            (out / 'runs.json').write_text(
                json.dumps({'protocol_sha256': sha(out / 'protocol.json'), 'runs': rows}, indent=2)
                + '\n'
            )
            print(f'{i + 1}/{len(specs)} {s["id"]} {row["wall_s"]:.2f}s', flush=True)
            if code:
                raise SystemExit(f'Failed replay {s["id"]}: {code}')
    indexed = {s['id']: s for s in specs}
    by_id = {r['id']: r for r in rows}
    pairs = []
    for row in rows:
        s = indexed[row['id']]
        if s['mode'] != 3:
            continue
        effective = row['effective'][-1]
        peer = by_id[f'{s["name"]}-g{s["gpu"]}-m{effective}-warm0']
        assert row['capture_sha256'] == peer['capture_sha256'], (
            f'Image differs from fixed effective mode: {s["id"]}'
        )
        stroked = by_id[f'{s["name"]}-g{s["gpu"]}-m0-warm0']
        pairs.append(
            dict(
                id=row['id'],
                effective=effective,
                auto_ms=row['steady_median_ns'] / 1e6,
                stroked_ms=stroked['steady_median_ns'] / 1e6,
                ratio=row['steady_median_ns'] / stroked['steady_median_ns'],
                capture_matches_effective=True,
            )
        )
    (out / 'summary.json').write_text(
        json.dumps(
            {'runs': len(rows), 'auto_comparisons': pairs, 'all_capture_pairs_match': True},
            indent=2,
        )
        + '\n'
    )
    print('All actual AUTO captures match the explicit effective mode.')


if __name__ == '__main__':
    main()
