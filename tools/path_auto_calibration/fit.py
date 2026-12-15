#!/usr/bin/env python3
"""Private CP4 proposal generator. Never edits production or tunes on held-out runs.

Requires numpy/scipy already installed. See fit-accounting.md for the model and gates.
"""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
import math
from collections import Counter, defaultdict
from pathlib import Path

import numpy as np
from scipy.optimize import linprog

KEY_FIELDS = (
    'executor',
    'regime',
    'vendor_id',
    'device_id',
    'driver_version',
    'api_version',
    'validation',
    'memory_layout',
    'device_settings',
)
U64_KEYS = {'memory_layout', 'device_settings'}
E_NAMES = (
    'draw_fixed',
    'draw_instance',
    'view_fixed',
    'scan_sample',
    'slot',
    'resolve_check',
    'pass',
    'upload_byte',
    'alloc_fixed',
    'alloc_byte',
    'prepare_sample',
    'style_sample',
    'setup_fixed',
)
S_NAMES = (
    'stroke_fixed',
    'stroke_segment',
    'stroke_rebuild_sample',
    'stroke_upload_byte',
    'stroke_alloc_fixed',
    'stroke_alloc_byte',
)
PHASES = (
    'cached',
    'changed',
    'update',
    'partial',
    'style',
    'cpuwarm',
    'stylewarm',
    'resize',
    'reset',
)
HOLDOUTS = (
    (8192, 256, 1, 'flat', 'cached'),
    (65536, 256, 1, 'offscreen', 'changed'),
    (250000, 384, 1, 'alternating', 'update'),
    (250000, 384, 1, 'gaps', 'partial'),
    (75000, 256, 4, 'gaps', 'style'),
    (75000, 256, 4, 'steps', 'resize'),
    (150000, 384, 1, 'ramp', 'cpuwarm'),
    (150000, 384, 1, 'flat', 'stylewarm'),
)
LIMITS = {
    'max_span_samples': 'span_samples',
    'max_slots': 'slots',
    'max_windows': 'windows',
    'max_segments': 'stroke_segments',
    'max_capacity': 'capacity',
    'max_prepare_samples': 'prepare_samples',
    'max_style_samples': 'style_samples',
    'max_upload_bytes': 'cold_bytes',
    'max_allocation_bytes': 'allocation_bytes',
    'max_stroke_rebuild_samples': 'stroke_rebuild_samples',
    'max_stroke_upload_bytes': 'stroke_upload_bytes',
    'max_stroke_allocation_bytes': 'stroke_allocation_bytes',
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def read_json(path):
    return json.loads(Path(path).read_text())


def json_out(path, value):
    Path(path).write_text(json.dumps(value, indent=2, allow_nan=False) + '\n')


def expected_runs():
    configs = [
        ('training', n, c, 1, 'wave', phase)
        for n in (4096, 32768, 100000, 500000)
        for c in (128, 512)
        for phase in PHASES
    ]
    configs += [('holdout', *h) for h in HOLDOUTS]
    expected = {}
    for ordinal, (split, n, columns, runs, pattern, phase) in enumerate(configs):
        modes = [0, 2] + ([1] if ordinal % 16 == 0 or split == 'holdout' else [])
        for route in ('borrowed', 'owned'):
            for gpu in (0, 1):
                for mode in modes:
                    name = (
                        f'{split}-{route}-g{gpu}-m{mode}-n{n}-c{columns}-r{runs}-{pattern}-{phase}'
                    )
                    expected[name] = (split, route, gpu, mode, n, columns, runs, pattern, phase)
    return expected


def key_tuple(key):
    require(set(key) == set(KEY_FIELDS), 'execution key must contain all nine fields')
    values = tuple(int(key[k]) for k in KEY_FIELDS)
    require(
        values[0] == 1
        and values[1] in (1, 2)
        and values[6] == 1
        and values[7] > 0
        and values[8] > 0,
        f'unknown/unqualified execution context: {key}',
    )
    require(
        all(
            0 <= v <= ((1 << 64) - 1 if k in U64_KEYS else (1 << 32) - 1)
            for k, v in zip(KEY_FIELDS, values, strict=True)
        ),
        'key integer out of range',
    )
    return values


def key_json(key):
    return {k: str(v) if k in U64_KEYS else v for k, v in zip(KEY_FIELDS, key, strict=True)}


def render_tuple(r):
    # Footprint/width are numerical domains. The engine's signature retains ordered draws.
    return tuple(
        r[k]
        for k in (
            'draws',
            'flags',
            'pass_mask',
            'sample_mask',
            'depth_compare_mask',
            'max_color_attachments',
            'settings_signature',
            'tuple_signature',
            'styled',
        )
    ) + (tuple(sorted(r['colors'])), tuple(sorted(r['depths'])))


def e_features(a):
    miss = int(not a['cache_hit'])
    draws, slots, windows = a['render']['draws'], a['slots'], a['windows']
    return np.asarray(
        [
            draws,
            draws * 4 * slots,
            miss,
            miss * 2 * a['span_samples'],
            miss * slots,
            miss * 8 * slots * windows,
            miss * (3 * windows + 2),
            a['cold_bytes'],
            a['allocation_count'],
            a['allocation_bytes'],
            a['prepare_samples'],
            a['style_samples'],
            a['setup_draws'],
        ],
        float,
    )


def s_features(a):
    return np.asarray(
        [
            a['render']['draws'],
            a['render']['draws'] * a['stroke_segments'],
            a['stroke_rebuild_samples'],
            a['stroke_upload_bytes'],
            a['stroke_allocation_count'],
            a['stroke_allocation_bytes'],
        ],
        float,
    )


def baseline_stroke(header, sample, segments, bytes_per_segment):
    # Explicit STROKED owns its own warmed bundle. ENV-history counterfactual facts must not
    # be substituted here. Fixed ABI sizes are reconstructed, not physical allocation probes.
    allocation = sample['frame'] == 0 or header['phase'] == 'reset'
    upload = bool(sample['stroke_rebuilt'] or allocation)
    return np.asarray(
        [
            1,
            segments,
            header['rows'] if sample['stroke_rebuilt'] else 0,
            bytes_per_segment * segments if upload else 0,
            9 if allocation else 0,
            bytes_per_segment * segments if allocation else 0,
        ],
        float,
    )


DIM_FIELDS = ('raster_width_min', 'raster_width_max', 'raster_height_min', 'raster_height_max')
DIM_LIMIT = 1 << 24
MODEL_COST_TAIL_SHA256 = 'fc753535bfc66e74bac439c8798d8fe9eb32603f20250e0ad8f42d3e352b571b'


def source_compatibility(matrix, manifest, root):
    """Accept only freshly measured exact source; never normalize historical changes."""
    required = (
        'src/scene/visuals/path/auto_core.h',
        'src/scene/visuals/path/auto_core.c',
        'src/scene/visuals/path/envelope_plan.c',
        'src/scene/visuals/stroke/internal.h',
        'src/scene/visuals/path/line_mode.c',
    )
    hashes = manifest['source_sha256']
    require(all(p in hashes for p in required), 'missing pricing/ABI identities')
    require(any(p.startswith('src/vklite/') for p in hashes), 'missing backend identities')
    for path, expected in hashes.items():
        relative = Path(path)
        require(
            not relative.is_absolute() and '..' not in relative.parts,
            'source identity path must remain inside the checkout',
        )
        saved = matrix / 'algorithm-source' / relative
        require(digest(saved) == expected, f'frozen source changed: {path}')
        require(digest(root / relative) == expected, f'engine changed since measurement: {path}')
    model = (root / required[1]).read_text()
    start = model.index('_path_auto_decide(')
    opening = model.index('{', start)
    level, end = 1, opening + 1
    while level:
        level += (model[end] == '{') - (model[end] == '}')
        end += 1
    tail = model[model.index('// §6 work counts', start) : end]
    require(
        hashlib.sha256(tail.encode()).hexdigest() == MODEL_COST_TAIL_SHA256,
        'native cost equations changed; audit the fitter before using new measurements',
    )
    abi = (root / required[3]).read_text()
    return {
        'status': 'EXACT_FRESH_SOURCE',
        'verified_files': len(hashes),
        'scope': 'all declared native source and headers, no compatibility exceptions',
        'final_actual_auto_replay_required': True,
    }, abi


def declared_specs(manifest):
    require('expected_runs' in manifest, 'a frozen declared protocol is required')
    required = {
        'name',
        'split',
        'route',
        'gpu',
        'mode',
        'rows',
        'columns',
        'height',
        'runs',
        'pattern',
        'phase',
        'iterations',
    }
    specs = {}
    require(
        isinstance(manifest['expected_runs'], list) and manifest['expected_runs'],
        'empty declared run protocol',
    )
    for value in manifest['expected_runs']:
        require(
            isinstance(value, dict) and required <= set(value) <= required | {'stroke_width'},
            'invalid expected run spec fields',
        )
        v = dict(value, stroke_width=value.get('stroke_width', 1.5))
        require(
            v['name'] not in specs
            and Path(v['name']).name == v['name']
            and v['name'] not in ('', '.', '..'),
            'duplicate or unsafe run name',
        )
        require(
            v['split'] in ('training', 'holdout')
            and v['route'] in ('owned', 'borrowed')
            and v['mode'] in (0, 1, 2),
            'unqualified declared split/route/mode',
        )
        require(
            all(
                isinstance(v[k], int) and not isinstance(v[k], bool)
                for k in ('gpu', 'mode', 'rows', 'columns', 'height', 'runs', 'iterations')
            ),
            'integer protocol fields required',
        )
        require(
            v['gpu'] >= 0
            and v['rows'] >= 2
            and 0 < v['columns'] <= DIM_LIMIT
            and 0 < v['height'] <= DIM_LIMIT
            and 0 < v['runs'] <= v['rows'] // 2
            and 1 <= v['iterations'] <= 100
            and isinstance(v['stroke_width'], (int, float))
            and not isinstance(v['stroke_width'], bool)
            and math.isfinite(v['stroke_width'])
            and 0 < v['stroke_width'] <= 16,
            'declared run outside bounded protocol',
        )
        require(
            isinstance(v['pattern'], str) and isinstance(v['phase'], str),
            'declared pattern/phase must be strings',
        )
        specs[v['name']] = v
    groups = defaultdict(set)
    for v in specs.values():
        groups[
            tuple(
                v[k]
                for k in (
                    'split',
                    'route',
                    'gpu',
                    'rows',
                    'columns',
                    'height',
                    'runs',
                    'pattern',
                    'phase',
                    'iterations',
                )
            )
        ].add(v['mode'])
    require(
        all({0, 2} <= modes for modes in groups.values()),
        'each declared workload needs both explicit STROKED and ENVELOPE',
    )
    return specs, 'MANIFEST_DECLARED'


def dimension_facts(a, header, sample):
    r = a['render']
    present = [k in r for k in DIM_FIELDS]
    require(all(present) or not any(present), 'partial dimension facts cannot be reconstructed')
    if not any(present):
        # Only the frozen full-panel, one-draw legacy protocol supports this reconstruction.
        width, height = sample['frame_width'], header['height']
        require(
            r['draws'] == 1
            and sample['attachments'] == 1
            and r['raster_pixels'] == width * height,
            'legacy full-panel dimensions are not proven by header/area',
        )
        r.update(dict(zip(DIM_FIELDS, (width, width, height, height), strict=True)))
        provenance = 'VERIFIED_LEGACY_FULL_PANEL_HEADER_AND_AREA'
    else:
        provenance = 'ACTUAL_INTERSECTION_EXTREMA'
    values = [r[k] for k in DIM_FIELDS]
    require(
        all(
            isinstance(v, (int, float))
            and not isinstance(v, bool)
            and math.isfinite(v)
            and 0 < v <= DIM_LIMIT
            and int(v) == v
            for v in values
        ),
        'invalid canonical raster dimensions',
    )
    require(values[0] <= values[1] and values[2] <= values[3], 'reversed raster dimension extrema')
    require(
        r['draws'] == 1
        and values[0] == values[1]
        and values[2] == values[3]
        and r['raster_pixels'] == values[0] * values[2],
        'single-draw intersection area mismatch',
    )
    return provenance


def attachment_facts(a, sample, fixture_hash):
    require(
        isinstance(sample['attachments'], int)
        and not isinstance(sample['attachments'], bool)
        and sample['attachments'] == 1,
        'only a measured single-attachment workload is qualified',
    )
    require(
        isinstance(a['attachment_count'], int)
        and not isinstance(a['attachment_count'], bool)
        and a['attachment_count'] == 1,
        'actual scene-wide attachment count is not qualified',
    )
    return 'ACTUAL_SCENE_WIDE_ATTACHMENT_COUNT'


def load_pairs(matrix, allow_incomplete):
    receipt_bytes = (matrix / 'runs.json').read_bytes()
    receipt = json.loads(receipt_bytes)
    manifest_path = matrix / 'source-identity.json'
    manifest = read_json(manifest_path)
    require(
        receipt['identity']['fixture_sha256'] == manifest['probe_sha256'],
        'fixture manifest mismatch',
    )
    require(
        receipt['identity']['executable_sha256'] == manifest['executable_sha256'],
        'binary manifest mismatch',
    )
    if 'expected_runs' in manifest:
        require(
            receipt['identity'].get('source_manifest_sha256') == digest(manifest_path),
            'declared source manifest identity mismatch',
        )
    if 'build_identity_sha256' in manifest:
        build_path = matrix / 'fixture-identity/identity.json'
        require(digest(build_path) == manifest['build_identity_sha256'], 'build identity changed')
        build = read_json(build_path)
        require(
            build.get('source_sha256') == manifest['source_sha256']
            and build.get('fixture_sha256') == manifest['probe_sha256']
            and build.get('executable_sha256') == manifest['executable_sha256']
            and build.get('private_profile_override') is False,
            'build/source manifest mismatch',
        )
        require(
            digest(matrix / 'fixture-identity/matrix.py') == manifest['runner_sha256'],
            'measurement runner changed',
        )
    root = Path(__file__).resolve().parent
    while not (root / 'src/scene/visuals/path/auto_core.c').exists() and root != root.parent:
        root = root.parent
    compatibility, abi = source_compatibility(matrix, manifest, root)
    require(
        '#define DVZ_PATH_VERTEX_DATA_FLOATS 9u' in abi
        and '#define DVZ_PATH_VERTEX_WIDTH_FLOATS 6u' in abi,
        'unsupported stroke ABI',
    )
    stroke_bytes = 4 * (4 * 12 + 4 + 6 * 4 + 4 + 9 * 4) + 6 * 4
    expected, protocol = declared_specs(manifest)
    require(
        digest(matrix / 'fixture-identity/bench.c') == manifest['probe_sha256'],
        'fixture snapshot mismatch',
    )
    runs = {run['name']: run for run in receipt['runs']}
    require(len(runs) == len(receipt['runs']), 'duplicate run names')
    require(not (set(runs) - set(expected)), 'unexpected run protocol/configuration')
    missing = sorted(set(expected) - set(runs))
    require(
        allow_incomplete or not missing,
        f'matrix incomplete: {len(runs)}/{len(expected)} runs; diagnostics require --allow-incomplete',
    )
    files, diagnostics, dimension_provenance, attachment_provenance = {}, [], Counter(), Counter()
    for name, run in runs.items():
        require(run['exit_code'] == 0, f'failed matrix run: {name}')
        file = matrix / (name + '.json')
        require(digest(file) == run['data_sha256'], f'raw file changed: {name}')
        h = read_json(file)
        spec = expected[name]
        fields = ('route', 'gpu', 'mode', 'rows', 'columns', 'height', 'runs', 'pattern', 'phase')
        require(
            all(h[k] == spec[k] for k in fields) and run['split'] == spec['split'],
            f'header/protocol mismatch: {name}',
        )
        mode = spec['mode']
        require(
            h['stroke_width'] == spec['stroke_width']
            and not h['validation']
            and h['validation_errors'] == 0
            and h['measurement_method'] == 'completed_frame_wall_clock',
            f'scope mismatch: {name}',
        )
        require(len(h['samples']) == spec['iterations'] + 3, f'sample count: {name}')
        for frame, x in enumerate(h['samples']):
            require(
                x['frame'] == frame
                and x['attachments'] == 1
                and x['requested'] == mode
                and x['effective'] == mode,
                f'mode/frame/attachment mismatch: {name}',
            )
            require(
                math.isfinite(x['end_to_end_wall_ns']) and x['end_to_end_wall_ns'] > 0,
                'invalid timing',
            )
            key_tuple(x['execution_key'])
            if mode == 2:
                require(
                    x['planner_observations'] == 1
                    and len(x['auto_inputs']) == 1
                    and x['auto_input'] == x['auto_inputs'][0],
                    f'missing/ambiguous observer: {name}',
                )
                a = copy.deepcopy(x['auto_input'])
                require(
                    a['reason'] == 0
                    and a['work_known']
                    and a['render']['known']
                    and a['render']['draws'] == 1
                    and a['windows'] == 1
                    and a['render']['width_px'] == float(np.float32(h['stroke_width']))
                    and a['render']['sample_mask'] == 1
                    and int(a['render']['tuple_signature']) > 0,
                    f'outside bounded model domain: {name}',
                )
                if protocol != 'STRICT_LEGACY_692':
                    require(
                        all(k in a['render'] for k in DIM_FIELDS),
                        'new generations require actual raster dimensions',
                    )
                provenance = dimension_facts(a, h, x)
                dimension_provenance[provenance] += 1
                sharing = attachment_facts(a, x, manifest['probe_sha256'])
                attachment_provenance[sharing] += 1
                x['normalized_input'] = a
                x['dimension_provenance'] = provenance
                x['attachment_provenance'] = sharing
            else:
                require(
                    x['planner_observations'] == 0 and x['auto_input'] is None,
                    'invented baseline inputs',
                )
        cfg = tuple(
            spec[k]
            for k in (
                'split',
                'route',
                'gpu',
                'mode',
                'rows',
                'columns',
                'height',
                'runs',
                'pattern',
                'phase',
                'iterations',
            )
        )
        require(cfg not in files, 'duplicate workload spec')
        files[cfg] = h
        if mode == 1:
            diagnostics.append(
                {
                    'run': name,
                    'mode': 'THIN',
                    'median_steady_ns': float(
                        np.median([x['end_to_end_wall_ns'] for x in h['samples'][3:]])
                    ),
                }
            )
    pairs = []
    for cfg, h in files.items():
        split, route, gpu, mode, n, columns, height, count, pattern, phase, iterations = cfg
        if mode != 2:
            continue
        s_cfg = (split, route, gpu, 0, n, columns, height, count, pattern, phase, iterations)
        if s_cfg not in files:
            continue
        s_header = files[s_cfg]
        for e, s in zip(h['samples'], s_header['samples'], strict=True):
            key = key_tuple(e['execution_key'])
            require(
                key == key_tuple(s['execution_key']), 'paired modes have different actual scopes'
            )
            require(e['frame_width'] == s['frame_width'], 'paired physical target mismatch')
            a = e['normalized_input']
            require(
                s['submitted_segments'] == a['stroke_segments'],
                'paired finite-edge count mismatch',
            )
            actual_s = baseline_stroke(s_header, s, a['stroke_segments'], stroke_bytes)
            group = f'n{n}-c{columns}-h{height}'
            config = f'{split}-{route}-g{gpu}-n{n}-c{columns}-h{height}-r{count}-{pattern}-{phase}'
            pairs.append(
                {
                    'key': key,
                    'split': split,
                    'phase': phase,
                    'group': group,
                    'config': config,
                    'frame': e['frame'],
                    'warmup': e['warmup'],
                    'rows': n,
                    'height': height,
                    'frame_width': e['frame_width'],
                    'input': a,
                    'e': e_features(a),
                    's': actual_s,
                    'prospective_s': s_features(a),
                    'y_e': float(e['end_to_end_wall_ns']),
                    'y_s': float(s['end_to_end_wall_ns']),
                    'preframe_reset_ns': e['preframe_reset_ns'],
                    'dimension_provenance': e['dimension_provenance'],
                    'attachment_provenance': e['attachment_provenance'],
                }
            )
    context_count = len({(v['route'], v['gpu']) for v in expected.values()})
    require(
        allow_incomplete or len({p['key'] for p in pairs}) == context_count,
        'actual execution contexts do not match declared protocol',
    )
    return pairs, {
        'complete': not missing,
        'observed_runs': len(runs),
        'expected_runs': len(expected),
        'protocol': protocol,
        'expected_contexts': context_count,
        'missing_runs': missing,
        'identity': receipt['identity'],
        'runs_sha256': hashlib.sha256(receipt_bytes).hexdigest(),
        'source_manifest_sha256': digest(manifest_path),
        'stroke_bytes_per_segment': stroke_bytes,
        'thin_diagnostics': diagnostics,
        'source_compatibility': compatibility,
        'dimension_provenance': dict(dimension_provenance),
        'attachment_provenance': dict(attachment_provenance),
    }


def design(x, names):
    """Deterministic independent representatives; no separate claims for null directions."""
    scales = np.max(np.abs(x), axis=0)
    nonzero = [i for i, scale in enumerate(scales) if scale > 0]
    z = x[:, nonzero] / scales[nonzero]
    numerical_rank = int(np.linalg.matrix_rank(z, tol=1e-9))
    rank = int(np.linalg.matrix_rank(z, tol=1e-4))
    chosen = []
    for i in nonzero:
        indices = chosen + [i]
        candidate = x[:, indices] / scales[indices]
        if np.linalg.matrix_rank(candidate, tol=1e-4) > len(chosen):
            chosen.append(i)
    require(len(chosen) == rank, 'unstable design rank')
    basis = x[:, chosen] / scales[chosen]
    aliases = []
    for i in range(len(names)):
        if i in chosen:
            continue
        if scales[i] == 0:
            aliases.append({'field': names[i], 'kind': 'unobserved', 'coefficient': 0.0})
        else:
            weights = np.linalg.lstsq(basis, x[:, i] / scales[i], rcond=1e-9)[0]
            residual = float(np.max(np.abs(basis @ weights - x[:, i] / scales[i])))
            aliases.append(
                {
                    'field': names[i],
                    'kind': 'combined_not_independently_identified',
                    'normalized_relation': {
                        names[j]: float(w)
                        for j, w in zip(chosen, weights, strict=True)
                        if abs(w) > 1e-8
                    },
                    'raw_relation': {
                        names[j]: float(w * scales[i] / scales[j])
                        for j, w in zip(chosen, weights, strict=True)
                        if abs(w) > 1e-8
                    },
                    'max_normalized_residual': residual,
                    'coefficient': 0.0,
                }
            )
    return (
        chosen,
        scales,
        {
            'rank': rank,
            'numerical_rank': numerical_rank,
            'normalized_rank_tolerance': 1e-4,
            'columns': len(names),
            'representatives': [names[i] for i in chosen],
            'aliases': aliases,
            'condition_number': float(np.linalg.cond(basis)),
        },
    )


def bounded_fit(x, y, names, upper):
    chosen, scales, report = design(x, names)
    z = x[:, chosen] / scales[chosen]
    # The row objective minimizes mean bounds on this balanced protocol; the hard
    # inequalities retain EVERY raw frame, including startup/reset/transient samples.
    objective = np.mean(z, axis=0)
    result = linprog(
        objective if upper else -objective,
        A_ub=-z if upper else z,
        b_ub=-y / 1e6 if upper else y / 1e6,
        bounds=(0, None),
        method='highs',
    )
    require(
        result.success, f'nonnegative {"upper" if upper else "lower"} fit failed: {result.message}'
    )
    coefficients = np.zeros(len(names))
    coefficients[chosen] = np.maximum(result.x, 0) * 1e6 / scales[chosen]
    prediction = x @ coefficients
    tolerance = max(1.0, float(np.max(y)) * 1e-7)
    require(np.max(y - prediction if upper else prediction - y) <= tolerance, 'LP bound violation')
    report.update(
        {
            'coefficients': dict(zip(names, map(float, coefficients), strict=True)),
            'representative_note': 'Only combined prediction on the measured design is identified. Numerical rank uses1e-9; practical representatives use1e-4 on max-normalized columns to avoid resolving one-row offsets through noisy timings. Zero aliases are not measured zero physical work costs.',
            'training_bound_max_violation_ns': float(
                max(0, np.max(y - prediction if upper else prediction - y))
            ),
        }
    )
    return coefficients, report


def errors(y, prediction):
    ratio = prediction / y
    return {
        'samples': len(y),
        'median_prediction_ratio': float(np.median(ratio)),
        'min_prediction_ratio': float(np.min(ratio)),
        'max_prediction_ratio': float(np.max(ratio)),
        'median_abs_relative_error': float(np.median(np.abs(ratio - 1))),
        'max_abs_relative_error': float(np.max(np.abs(ratio - 1))),
    }


def entry_thresholds(row_groups, ratio_error, entry_policy):
    """Use training OOF errors only; positive log error is optimistic underprediction."""
    groups = sorted(set(row_groups))
    require(entry_policy in ('two-sided', 'one-sided'), 'unknown entry margin policy')
    require(
        len(row_groups) == len(ratio_error)
        and len(row_groups) > 0
        and np.all(np.isfinite(ratio_error))
        and np.all(np.asarray(ratio_error) > 0),
        'invalid OOF ratio errors',
    )
    stay_margin = max(1.0, float(np.max(ratio_error)))
    if entry_policy == 'two-sided':
        grouped = [
            float(
                np.median(
                    [
                        math.log(float(ratio_error[i]))
                        for i, g in enumerate(row_groups)
                        if g == group
                    ]
                )
            )
            for group in groups
        ]
        center = float(np.median(grouped))
        spread = float(np.quantile(np.abs(np.asarray(grouped) - center), 0.95))
        margin_method = '95th percentile centered grouped log-error spread'
    else:
        grouped = [
            max(
                0.0,
                max(
                    math.log(float(ratio_error[i])) for i, g in enumerate(row_groups) if g == group
                ),
            )
            for group in groups
        ]
        spread = float(np.quantile(grouped, 0.95))
        margin_method = '95th percentile grouped maximum positive log(actual/predicted cost ratio)'
    uncertainty = math.exp(spread)
    enter_margin = stay_margin * uncertainty
    enter, stay = 1 / enter_margin, 1 / stay_margin
    require(0 < enter <= stay <= 1, 'invalid measured hysteresis')
    return (
        enter,
        stay,
        {
            'entry_policy': entry_policy,
            'enter_ratio_error_margin': enter_margin,
            'stay_ratio_error_margin': stay_margin,
            'entry_uncertainty_factor': uncertainty,
            'entry_log_error_margin': spread,
            'entry_margin_method': margin_method,
            'method': 'STAY: maximum out-of-group actual/predicted cost-ratio error; ENTER: STAY times exp('
            + margin_method
            + '); both <= cost parity',
        },
    )


def cross_validate(rows, entry_policy='two-sided'):
    groups = sorted({p['group'] for p in rows})
    require(len(groups) >= 2, 'at least two independent source/column groups are required')
    folds = min(4, len(groups))
    assignment = {group: i % folds for i, group in enumerate(groups)}
    oof_e = np.zeros(len(rows))
    oof_s = np.zeros(len(rows))
    fold_reports = []
    for fold in range(folds):
        train = [i for i, p in enumerate(rows) if assignment[p['group']] != fold]
        test = [i for i, p in enumerate(rows) if assignment[p['group']] == fold]
        e, e_report = bounded_fit(
            np.asarray([rows[i]['e'] for i in train]),
            np.asarray([rows[i]['y_e'] for i in train]),
            E_NAMES,
            True,
        )
        s, s_report = bounded_fit(
            np.asarray([rows[i]['s'] for i in train]),
            np.asarray([rows[i]['y_s'] for i in train]),
            S_NAMES,
            False,
        )
        oof_e[test] = np.asarray([rows[i]['e'] for i in test]) @ e
        oof_s[test] = np.asarray([rows[i]['s'] for i in test]) @ s
        fold_reports.append(
            {
                'fold': fold,
                'held_out_groups': [g for g in groups if assignment[g] == fold],
                'train_samples': len(train),
                'validation_samples': len(test),
                'envelope_rank': e_report['rank'],
                'stroke_rank': s_report['rank'],
            }
        )
    require(
        np.all(oof_e > 0) and np.all(oof_s > 0),
        'cross-validation produced zero bounds; cost ratio is not calibrated',
    )
    actual = np.asarray([p['y_e'] / p['y_s'] for p in rows])
    predicted = oof_e / oof_s
    ratio_error = actual / predicted
    enter, stay, margin = entry_thresholds([p['group'] for p in rows], ratio_error, entry_policy)
    return (
        enter,
        stay,
        {
            'folds': fold_reports,
            'envelope': errors(np.asarray([p['y_e'] for p in rows]), oof_e),
            'stroke': errors(np.asarray([p['y_s'] for p in rows]), oof_s),
            **margin,
        },
    )


def domain(rows):
    inputs = [p['input'] for p in rows]
    require(
        all(a['attachment_count'] == 1 for a in inputs),
        'shared-attachment measurements are outside this model',
    )
    signatures = {render_tuple(a['render']) for a in inputs}
    require(len(signatures) == 1, 'one exact categorical tuple per context is required')
    render = copy.deepcopy(inputs[0]['render'])
    render['raster_pixels'] = max(a['render']['raster_pixels'] for a in inputs)
    render['color_count'] = len(render['colors'])
    render['depth_count'] = len(render['depths'])
    result = {limit: max(int(a[field]) for a in inputs) for limit, field in LIMITS.items()}
    result.update(
        {
            'render': render,
            'exact_render': True,
            'max_attachments': 1,
            'min_width_px': min(a['render']['width_px'] for a in inputs),
            'max_width_px': max(a['render']['width_px'] for a in inputs),
            'min_span_samples': min(int(a['span_samples']) for a in inputs),
            'min_raster_width': min(a['render']['raster_width_min'] for a in inputs),
            'max_raster_width': max(a['render']['raster_width_max'] for a in inputs),
            'min_raster_height': min(a['render']['raster_height_min'] for a in inputs),
            'max_raster_height': max(a['render']['raster_height_max'] for a in inputs),
        }
    )
    return result


def in_domain(a, d):
    return (
        a['reason'] == 0
        and a['work_known']
        and a['render']['known']
        and 0 < a.get('attachment_count', 0) <= d['max_attachments']
        and render_tuple(a['render']) == render_tuple(d['render'])
        and a['render']['raster_pixels'] <= d['render']['raster_pixels']
        and d['min_width_px'] <= a['render']['width_px'] <= d['max_width_px']
        and all(int(a[field]) <= d[limit] for limit, field in LIMITS.items())
        and a['span_samples'] >= d['min_span_samples']
        and d['min_raster_width']
        <= a['render']['raster_width_min']
        <= a['render']['raster_width_max']
        <= d['max_raster_width']
        and d['min_raster_height']
        <= a['render']['raster_height_min']
        <= a['render']['raster_height_max']
        <= d['max_raster_height']
        and 0 < a['slots'] <= a['capacity']
    )


def warning_boundary(rows, budget_ms):
    if budget_ms is None:
        return 0.0, {'reason': 'No warning frame-budget objective supplied; no boundary invented.'}
    groups = defaultdict(list)
    for p in rows:
        if p['phase'] == 'cached' and p['frame'] >= 3:
            groups[p['config']].append(p)
    points = [
        {
            'density': g[0]['rows'] / g[0]['frame_width'],
            'lower_observed_ns': min(p['y_s'] for p in g),
        }
        for g in groups.values()
    ]
    slow = [p['density'] for p in points if p['lower_observed_ns'] >= budget_ms * 1e6]
    fast = [p['density'] for p in points if p['lower_observed_ns'] < budget_ms * 1e6]
    if not slow or (fast and max(fast) >= min(slow)):
        return 0.0, {
            'budget_ms': budget_ms,
            'reason': 'No separated monotone cached-STROKED density/budget boundary.',
            'observations': points,
        }
    return min(slow), {
        'budget_ms': budget_ms,
        'method': 'minimum measured slow density, requiring strict separation from all observed faster densities',
        'observations': points,
    }


def evaluate(rows, e, s, d, enter, stay):
    details = []
    for p in rows:
        a = p['input']
        pe, actual_ps, prospective_ps = (
            float(p['e'] @ e),
            float(p['s'] @ s),
            float(p['prospective_s'] @ s),
        )
        threshold = stay if a['committed_envelope'] else enter
        smaller = 4 * a['slots'] < a['stroke_segments']
        supported = in_domain(a, d)
        chooses = supported and smaller and pe <= threshold * prospective_ps
        comparable = bool(np.array_equal(p['s'], p['prospective_s']))
        details.append(
            {
                'config': p['config'],
                'phase': p['phase'],
                'frame': p['frame'],
                'initial_setup': p['frame'] == 0,
                'warmup': p['warmup'],
                'in_domain': supported,
                'output_smaller': smaller,
                'chooses_envelope': chooses,
                'measured_envelope_ns': p['y_e'],
                'measured_stroke_ns': p['y_s'],
                'envelope_upper_ns': pe,
                'baseline_stroke_lower_ns': actual_ps,
                'prospective_stroke_lower_ns': prospective_ps,
                'threshold': threshold,
                'measured_pair_winner': 'ENVELOPE' if p['y_e'] < p['y_s'] else 'STROKED',
                'counterfactual_state_comparable': comparable,
                'comparable_false_envelope_win': comparable and chooses and p['y_e'] > p['y_s'],
                'baseline_pair_classification_correct': (pe <= threshold * actual_ps)
                == (p['y_e'] <= p['y_s']),
                'preframe_reset_ns': p['preframe_reset_ns'],
            }
        )
    summary = {
        'samples': len(details),
        'in_domain_samples': sum(p['in_domain'] for p in details),
        'envelope_selections': sum(p['chooses_envelope'] for p in details),
        'comparable_counterfactual_samples': sum(
            p['counterfactual_state_comparable'] for p in details
        ),
        'comparable_false_envelope_wins': sum(p['comparable_false_envelope_win'] for p in details),
        'envelope_upper_bound_misses': sum(
            p['envelope_upper_ns'] < p['measured_envelope_ns'] for p in details
        ),
        'stroke_lower_bound_misses': sum(
            p['baseline_stroke_lower_ns'] > p['measured_stroke_ns'] for p in details
        ),
        'baseline_pair_correct_classifications': sum(
            p['baseline_pair_classification_correct'] for p in details
        ),
    }
    if rows:
        summary['envelope_error'] = errors(
            np.asarray([p['y_e'] for p in rows]),
            np.asarray([p['envelope_upper_ns'] for p in details]),
        )
        summary['stroke_error'] = errors(
            np.asarray([p['y_s'] for p in rows]),
            np.asarray([p['baseline_stroke_lower_ns'] for p in details]),
        )
        summary['by_phase'] = {
            phase: {
                'samples': len(g := [p for p in details if p['phase'] == phase]),
                'envelope_selections': sum(p['chooses_envelope'] for p in g),
                'initial_setup_samples': sum(p['initial_setup'] for p in g),
            }
            for phase in sorted({p['phase'] for p in details})
        }
    return {'summary': summary, 'samples': details}


def fit_context(key, rows, complete, budget_ms, entry_policy='two-sided'):
    training = [p for p in rows if p['split'] == 'training']
    holdout = [p for p in rows if p['split'] == 'holdout']
    # The holdout is not passed into design selection, fitting, CV, limits, warning or thresholds.
    e, er = bounded_fit(
        np.asarray([p['e'] for p in training]),
        np.asarray([p['y_e'] for p in training]),
        E_NAMES,
        True,
    )
    s, sr = bounded_fit(
        np.asarray([p['s'] for p in training]),
        np.asarray([p['y_s'] for p in training]),
        S_NAMES,
        False,
    )
    enter, stay, cv = cross_validate(training, entry_policy)
    d = domain(training)
    warn, warning = warning_boundary(training, budget_ms)
    profile = {
        'key': key_json(key),
        **d,
        **dict(zip(E_NAMES, map(float, e), strict=True)),
        **dict(zip(S_NAMES, map(float, s), strict=True)),
        'cold_measured': True,
        'setup_measured': True,
        'stroke_cold_measured': True,
        'enter': enter,
        'stay': stay,
        't_warn': warn,
    }
    train_eval = evaluate(training, e, s, d, enter, stay)
    held_eval = evaluate(holdout, e, s, d, enter, stay)
    streaming = sum(
        x['chooses_envelope']
        and x['frame'] > 0
        and x['phase'] in ('update', 'partial', 'style', 'cpuwarm', 'stylewarm')
        for x in train_eval['samples']
    )
    blockers = []
    if not complete:
        blockers.append('matrix incomplete; diagnostic coefficients only')
    if s[S_NAMES.index('stroke_segment')] <= 0:
        blockers.append('no strictly positive identified stroke_segment representative')
    if streaming == 0:
        blockers.append(
            'no meaningful qualified streaming ENVELOPE selection; do not emit an always-STROKED production row'
        )
    if held_eval['summary']['comparable_false_envelope_wins']:
        blockers.append(
            'untouched holdout has state-comparable false ENVELOPE wins; collect new training generation rather than tune on holdout'
        )
    return {
        'proposal_status': 'REJECTED' if blockers else 'REVIEW_REQUIRED',
        'blockers': blockers,
        'key': key_json(key),
        'profile': profile,
        'training_configurations': len({p['config'] for p in training}),
        'holdout_configurations': len({p['config'] for p in holdout}),
        'envelope_fit': er,
        'stroke_fit': sr,
        'adoption_gates': [
            'actual AUTO/image/latency holdouts on this exact key',
            'review all held-out bound misses and state-mismatched baseline comparisons',
            'lower-tail and missing-data/work-combination applicability checks',
        ],
        'cross_validation': cv,
        'warning': warning,
        'meaningful_streaming_selections': streaming,
        'measured_min_rows': min(p['rows'] for p in training),
        'source_guard_note': 'Single attachment and training-derived work/render domains; fresh exact-source completed-frame measurements. Actual cold/warm AUTO replay remains required.',
        'training': train_eval,
        'holdout': held_eval,
    }


def c_number(value, u64=False):
    return f'UINT64_C({int(value)})' if u64 else format(float(value), '.17g')


def c_initializer(contexts):
    if not any(c['proposal_status'] == 'REVIEW_REQUIRED' for c in contexts):
        return (
            '/* No qualifying initializer proposals; inspect proposal.json rejection reasons. */\n'
        )
    lines = [
        '/* Private proposal only: single attachment, measured numeric guards; requires fresh exact-source AUTO replay. */',
        'static const DvzPathAutoProfile PATH_AUTO_MEASURED_PROPOSAL[] = {',
    ]
    for context in contexts:
        if context['proposal_status'] != 'REVIEW_REQUIRED':
            continue
        p = context['profile']
        summary = context['holdout']['summary']
        lines += [
            f'    /* Held-out timing bound misses E/S: {summary["envelope_upper_bound_misses"]}/{summary["stroke_lower_bound_misses"]}; adoption gates remain open. */',
            '    {',
            '        .key = {',
        ]
        for k in KEY_FIELDS:
            lines.append(f'            .{k} = {c_number(p["key"][k], k in U64_KEYS)},')
        lines += ['        },']
        lines.append(f'        .max_attachments = {int(p["max_attachments"])},')
        for k in ('min_span_samples', *LIMITS):
            lines.append(f'        .{k} = {c_number(p[k], True)},')
        r = p['render']
        lines.append('        .render = {')
        for k in ('known', 'styled'):
            lines.append(f'            .{k} = {"true" if r[k] else "false"},')
        for k in (
            'draws',
            'flags',
            'pass_mask',
            'sample_mask',
            'depth_compare_mask',
            'max_color_attachments',
            'color_count',
            'depth_count',
        ):
            lines.append(f'            .{k} = {int(r[k])},')
        for k in ('settings_signature', 'tuple_signature', 'raster_pixels'):
            lines.append(f'            .{k} = {c_number(r[k], True)},')
        for k in ('colors', 'depths'):
            lines.append(f'            .{k} = {{{", ".join(map(str, r[k])) or "0"}}},')
        for k in DIM_FIELDS:
            lines.append(f'            .{k} = {c_number(r[k])},')
        lines += [
            f'            .width_px = {c_number(r["width_px"])},',
            '        },',
            '        .exact_render = true,',
        ]
        for k in (
            'min_width_px',
            'max_width_px',
            'min_raster_width',
            'max_raster_width',
            'min_raster_height',
            'max_raster_height',
            *E_NAMES,
            *S_NAMES,
            'enter',
            'stay',
            't_warn',
        ):
            lines.append(f'        .{k} = {c_number(p[k])},')
        lines += [
            '        .cold_measured = true, .setup_measured = true, .stroke_cold_measured = true,',
            '    },',
        ]
    return '\n'.join(lines + ['};', ''])


def report_markdown(proposal):
    text = [
        '# Native consumer AUTO fit proposal',
        '',
        f'Status: **{proposal["status"]}**. The fitter did not install these rows.',
        '',
        'The objective is instrumented completed-frame wall time, excluding declared setters/preframe queries/reset teardown. Every generation retains its exact nine-field keys; no headless/desktop/WSI key aliases are authorized. All raw startup/reset/transient samples are included. THIN is diagnostic only.',
        '',
        'Every row requires one scene-wide attachment of the path, including hidden bindings. These measurements contain actual attachment counts and exact source snapshots. No historical-source normalization is accepted. Fitted rows still need actual cold and warm AUTO replay on the candidate source.',
        '',
        'Fits use nonnegative deterministic independent representatives. ENVELOPE bounds every training observation from above; STROKED bounds every training observation from below. Zero dependent fields are representatives of combined costs, not independent zero physical costs. Grouped training CV holds out whole (source rows, columns, height) workloads and all their phases; STAY uses its maximum cost-ratio error margin. ENTER uses the explicitly selected training-only uncertainty policy; every context records its exact definition. Held-out configurations are evaluated only after parameters/domains/thresholds are fixed.',
        '',
        'Actual STROKED feature provenance: rebuild is recorded; nine-buffer requested upload/allocation sizes are reconstructed from the frozen 488-byte/finite-edge ABI and initial/reset state. These are not physical allocator operation measurements. ENVELOPE-history prospective STROKED work is separate: its absent stroke bundle must not be confused with a warmed explicit STROKED run. State-mismatched warm-baseline comparisons are diagnostics, not counterfactual regret proof.',
        '',
        '| Context | Status | E practical rank | S practical rank | ENTER | STAY | Streaming selections | Held-out E/S bound misses |',
        '|---|---|---:|---:|---:|---:|---:|---:|',
    ]
    for c in proposal.get('contexts', []):
        if 'profile' not in c:
            text.append(f'| {c["key"]} | ERROR: {c.get("error")} | | | | | | |')
            continue
        p = c['profile']
        k = c['key']
        text.append(
            f'| vendor {k["vendor_id"]}, regime {k["regime"]}, settings {k["device_settings"]} | {c["proposal_status"]} | {c["envelope_fit"]["rank"]}/{len(E_NAMES)} | {c["stroke_fit"]["rank"]}/{len(S_NAMES)} | {p["enter"]:.6g} | {p["stay"]:.6g} | {c["meaningful_streaming_selections"]} | {c["holdout"]["summary"]["envelope_upper_bound_misses"]}/{c["holdout"]["summary"]["stroke_lower_bound_misses"]} |'
        )
    text += [
        '',
        'Inspect proposal.json for every raw-phase classification/error, exact bounds/signatures, rank/null relations, uncertainty margins and rejection reasons. Bound labels are training guarantees, not guarantees over unseen timings. Some held-out timings violate individual fitted bounds; those remain explicit adoption gates even when state-comparable decisions are correct. Holdout errors must be reviewed even when counterfactual states differ. Do not repair failed holdouts by retuning these coefficients on them; use a new training generation and new untouched holdouts.',
        '',
        'T_warn defaults to zero because no UX frame-budget target was supplied. --warning-budget-ms permits a boundary only when cached STROKED observations strictly separate fast and slow submitted-row densities; otherwise it stays zero.',
        '',
        'C initializers are review proposals, never approval or automatic integration. The guards do not assert that every shape family or missing-data distribution inside the measured numeric box has identical timing. Rows now bound min/max visible span and each actual intersection width/height. A same-area256x384 viewport is rejected by a height192-only row; numeric dimensions remain outside categorical/setup identity. Fresh exact-source AUTO replay still needs to check relevant unseen work combinations. W>1, style widths and categorical tuples outside the measured row, raster extents outside its numeric bounds, unknown execution keys and multi-attachment sums remain unqualified. Headless rows cannot qualify default desktop apps whose device_settings differs; desktop rows require their own complete measured generation.',
        '',
    ]
    return '\n'.join(text)


def self_test():
    a = {
        'cache_hit': False,
        'render': {'draws': 1},
        'slots': 10,
        'windows': 1,
        'span_samples': 100,
        'cold_bytes': 200,
        'allocation_count': 2,
        'allocation_bytes': 300,
        'prepare_samples': 100,
        'style_samples': 50,
        'setup_draws': 1,
    }
    require(
        list(e_features(a)) == [1, 40, 1, 200, 10, 80, 5, 200, 2, 300, 100, 50, 1],
        'engine work count parity',
    )
    x = np.asarray([[1, 1, 2], [1, 2, 4], [1, 4, 8], [1, 8, 16]], float)
    y = np.asarray([3, 5, 9, 17], float)
    for upper in (True, False):
        b, d = bounded_fit(x, y, ('fixed', 'slope', 'duplicate'), upper)
        require(
            d['rank'] == 2 and b[2] == 0 and np.allclose(x @ b, y), 'combined representative fit'
        )
    cold = baseline_stroke(
        {'rows': 100, 'phase': 'cached'}, {'frame': 0, 'stroke_rebuilt': True}, 99, 488
    )
    warm = baseline_stroke(
        {'rows': 100, 'phase': 'cached'}, {'frame': 3, 'stroke_rebuilt': False}, 99, 488
    )
    require(
        cold.tolist() == [1, 99, 100, 488 * 99, 9, 488 * 99]
        and warm.tolist() == [1, 99, 0, 0, 0, 0],
        'actual baseline history',
    )
    require(len(expected_runs()) == 692, 'protocol completeness')
    groups = ['a', 'a', 'b', 'b']
    conservative = np.asarray([0.01, 0.1, 0.5, 0.9])
    one_enter, one_stay, _ = entry_thresholds(groups, conservative, 'one-sided')
    two_enter, _, _ = entry_thresholds(groups, conservative, 'two-sided')
    require(
        one_enter == one_stay == 1 and two_enter < one_enter,
        'harmless conservative overprediction must not add one-sided entry penalty',
    )
    enter, stay, margin = entry_thresholds(groups, np.asarray([0.1, 1.5, 0.2, 0.8]), 'one-sided')
    require(
        0 < enter <= stay == 1 / 1.5 and margin['entry_uncertainty_factor'] > 1,
        'one-sided entry must penalize optimistic underprediction',
    )
    render = {
        'known': True,
        'styled': True,
        'draws': 1,
        'flags': 0,
        'pass_mask': 1,
        'sample_mask': 1,
        'depth_compare_mask': 0,
        'max_color_attachments': 1,
        'settings_signature': '1',
        'tuple_signature': '2',
        'colors': [37],
        'depths': [],
        'width_px': 1.5,
        'raster_pixels': 128 * 192,
    }
    original = {'render': copy.deepcopy(render)}
    require(
        dimension_facts(original, {'height': 192}, {'frame_width': 128, 'attachments': 1})
        == 'VERIFIED_LEGACY_FULL_PANEL_HEADER_AND_AREA',
        'legacy dimension proof',
    )
    a1 = {field: 1 for field in LIMITS.values()}
    a1.update(
        {
            'reason': 0,
            'work_known': True,
            'attachment_count': 1,
            'span_samples': 1000,
            'render': original['render'],
        }
    )
    a2 = copy.deepcopy(a1)
    a2['span_samples'] = 2000
    a2['render'].update(raster_width_min=512, raster_width_max=512, raster_pixels=512 * 192)
    bounds = domain([{'input': a1}, {'input': a2}])
    outside = copy.deepcopy(a1)
    outside['span_samples'] = 1500
    outside['render'].update(
        raster_width_min=256,
        raster_width_max=256,
        raster_height_min=384,
        raster_height_max=384,
        raster_pixels=512 * 192,
    )
    require(
        render_tuple(outside['render']) == render_tuple(a1['render'])
        and not in_domain(outside, bounds),
        'same-area viewport must fail numeric domain only',
    )
    below = copy.deepcopy(a1)
    below['span_samples'] = 999
    require(not in_domain(below, bounds), 'minimum measured span')
    shared = copy.deepcopy(a1)
    shared['attachment_count'] = 2
    require(
        bounds['max_attachments'] == 1 and not in_domain(shared, bounds),
        'single-attachment restriction',
    )
    shared['attachment_count'] = 0
    require(not in_domain(shared, bounds), 'unknown attachment count is unqualified')
    for value in (0, float('nan'), float('inf'), 1.5, DIM_LIMIT + 1, True):
        bad = copy.deepcopy(original)
        bad['render']['raster_height_min'] = value
        try:
            dimension_facts(bad, {'height': 192}, {'frame_width': 128, 'attachments': 1})
            raise AssertionError('invalid dimensions accepted')
        except ValueError:
            pass
    bad = {'render': copy.deepcopy(render)}
    bad['render']['raster_pixels'] += 1
    try:
        dimension_facts(bad, {'height': 192}, {'frame_width': 128, 'attachments': 1})
        raise AssertionError('unproven legacy dimensions accepted')
    except ValueError:
        pass
    warning_rows = [
        {
            'phase': 'cached',
            'frame': 3,
            'config': 'fast',
            'rows': 100,
            'frame_width': 100,
            'y_s': 1e6,
        },
        {
            'phase': 'cached',
            'frame': 3,
            'config': 'slow',
            'rows': 1000,
            'frame_width': 100,
            'y_s': 20e6,
        },
    ]
    require(
        warning_boundary(warning_rows, None)[0] == 0
        and warning_boundary(warning_rows, 10)[0] == 10,
        'warning requires measured budget separation',
    )
    warning_rows.append(
        {
            'phase': 'cached',
            'frame': 3,
            'config': 'nonmonotone',
            'rows': 2000,
            'frame_width': 100,
            'y_s': 1e6,
        }
    )
    require(warning_boundary(warning_rows, 10)[0] == 0, 'unjustified warning must remain disabled')
    print(
        'self-test: PASS (engine work counts, independent representative, baseline histories, protocol count, numeric/sharing guards, measured warning boundary, entry-margin directionality)'
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        '--matrix',
        type=Path,
        action='append',
        help='repeat for disjoint complete exact-context generations',
    )
    parser.add_argument(
        '--output', type=Path, default=Path(__file__).resolve().parent / 'headless-fit-proposal'
    )
    parser.add_argument(
        '--allow-incomplete', action='store_true', help='diagnostics only; never emits C proposals'
    )
    parser.add_argument('--warning-budget-ms', type=float)
    parser.add_argument('--self-test', action='store_true')
    parser.add_argument(
        '--entry-margin-policy',
        choices=('two-sided', 'one-sided'),
        default='two-sided',
        help='private exploratory policy; never changes fit coefficients or STAY',
    )
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return
    require(
        args.warning_budget_ms is None
        or math.isfinite(args.warning_budget_ms)
        and args.warning_budget_ms > 0,
        'positive finite warning budget required',
    )
    pairs, receipts, seen_keys = [], [], set()
    matrices = args.matrix or [Path(__file__).resolve().parent / 'accounting-matrix-v1']
    for matrix in matrices:
        generation_pairs, receipt = load_pairs(matrix, args.allow_incomplete)
        generation_keys = {p['key'] for p in generation_pairs}
        require(
            not (generation_keys & seen_keys),
            'generation keys overlap; do not pool repeated protocols without a declared independent experiment',
        )
        require(
            args.allow_incomplete or len(generation_keys) == receipt['expected_contexts'],
            'execution context count differs from the declared generation',
        )
        seen_keys |= generation_keys
        receipt['directory'] = str(matrix)
        receipts.append(receipt)
        pairs.extend(generation_pairs)
    complete = all(r['complete'] for r in receipts)
    grouped = defaultdict(list)
    for pair in pairs:
        grouped[pair['key']].append(pair)
    contexts = []
    for key, rows in sorted(grouped.items()):
        try:
            contexts.append(
                fit_context(key, rows, complete, args.warning_budget_ms, args.entry_margin_policy)
            )
        except ValueError as exc:
            contexts.append(
                {'key': key_json(key), 'proposal_status': 'REJECTED', 'error': str(exc)}
            )
    proposal = {
        'schema_version': 3,
        'status': 'INCOMPLETE_DIAGNOSTIC' if not complete else 'PRIVATE_REVIEW_REQUIRED',
        'fitter_sha256': digest(__file__),
        'measurements': receipts,
        'contexts': contexts,
        'production_edits': False,
        'unknown_context_behavior': 'UNCALIBRATED; no key aliases',
        'warning_budget_ms': args.warning_budget_ms,
        'entry_margin_policy': args.entry_margin_policy,
    }
    args.output.mkdir(parents=True, exist_ok=True)
    json_out(args.output / 'proposal.json', proposal)
    (args.output / 'report.md').write_text(report_markdown(proposal))
    c_path = args.output / 'proposal.c.inc'
    if complete:
        c_path.write_text(c_initializer(contexts))
    elif c_path.exists():
        c_path.unlink()
    print(
        json.dumps(
            {
                'status': proposal['status'],
                'contexts': [
                    {
                        'key': c['key'],
                        'status': c['proposal_status'],
                        'blockers': c.get('blockers', [c.get('error')]),
                    }
                    for c in contexts
                ],
                'output': str(args.output),
            }
        )
    )


if __name__ == '__main__':
    try:
        main()
    except (ValueError, KeyError, OSError, json.JSONDecodeError) as exc:
        raise SystemExit(f'path_auto_fit: {exc}') from exc
