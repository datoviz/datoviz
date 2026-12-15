"""Safety checks for the fresh-source native calibration tools."""

from __future__ import annotations

import copy
import hashlib
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

if any(importlib.util.find_spec(name) is None for name in ('numpy', 'scipy')):
    raise unittest.SkipTest('Native calibration tools require optional NumPy/SciPy dependencies')

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    'path_auto_fit', ROOT / 'tools/path_auto_calibration/fit.py'
)
fit = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fit)
SPEC = importlib.util.spec_from_file_location(
    'path_auto_matrix', ROOT / 'tools/path_auto_calibration/matrix.py'
)
matrix = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(matrix)


class CalibrationTests(unittest.TestCase):
    """Keep fitting and protocol safety independent from expensive GPU runs."""

    def test_numeric_model_invariants(self):
        """Known baseline history and uncertainty direction must retain the intended policy."""
        fit.self_test()

    def test_fit_rejects_replaced_build_receipt(self):
        """A matrix cannot quietly substitute the fixture's recorded build provenance."""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            frozen = root / 'fixture-identity'
            frozen.mkdir()
            (frozen / 'identity.json').write_text('{}')
            manifest = {
                'probe_sha256': 'fixture',
                'executable_sha256': 'binary',
                'build_identity_sha256': 'original receipt hash',
            }
            (root / 'source-identity.json').write_text(json.dumps(manifest))
            (root / 'runs.json').write_text(
                json.dumps(
                    {'identity': {'fixture_sha256': 'fixture', 'executable_sha256': 'binary'}}
                )
            )
            with self.assertRaisesRegex(ValueError, 'build identity changed'):
                fit.load_pairs(root, False)

    def test_complete_pairs_and_reserved_workloads(self):
        """Every frozen workload has both representations and a distinct reserved split."""
        specs = matrix.specifications()
        declared, protocol = fit.declared_specs({'expected_runs': specs})
        self.assertEqual(protocol, 'MANIFEST_DECLARED')
        self.assertEqual(len(declared), 248)
        self.assertEqual(sum(s['split'] == 'holdout' for s in specs), 32)
        self.assertEqual(
            {s['rows'] for s in specs if s['split'] == 'training'}, {8192, 40000, 200000, 1000000}
        )
        bad = copy.deepcopy(specs)
        bad[0]['name'] = '../escape'
        with self.assertRaises(ValueError):
            fit.declared_specs({'expected_runs': bad})
        bad = [
            s for s in specs if not (s['split'] == 'holdout' and s['gpu'] == 0 and s['mode'] == 2)
        ]
        with self.assertRaises(ValueError):
            fit.declared_specs({'expected_runs': bad})

    def test_width_bounds_come_from_measurement(self):
        """A consumer row must preserve its measured physical stroke width."""
        render = {
            'known': True,
            'styled': True,
            'draws': 1,
            'flags': 10,
            'pass_mask': 1,
            'sample_mask': 1,
            'depth_compare_mask': 8,
            'max_color_attachments': 1,
            'settings_signature': '11',
            'tuple_signature': '22',
            'colors': [37],
            'depths': [126],
            'width_px': 2.7777776718139648,
            'raster_pixels': 900 * 450,
            'raster_width_min': 900,
            'raster_width_max': 900,
            'raster_height_min': 450,
            'raster_height_max': 450,
        }
        a = {field: 1 for field in fit.LIMITS.values()}
        a.update(attachment_count=1, span_samples=200000, reason=0, work_known=True, render=render)
        domain = fit.domain([{'input': a}])
        self.assertEqual(domain['min_width_px'], render['width_px'])
        self.assertEqual(domain['max_width_px'], render['width_px'])
        self.assertTrue(fit.in_domain(a, domain))
        changed = copy.deepcopy(a)
        changed['render']['width_px'] = 3.0
        self.assertFalse(fit.in_domain(changed, domain))
        changed = copy.deepcopy(a)
        changed['attachment_count'] = 2
        self.assertFalse(fit.in_domain(changed, domain))

    def test_stale_source_is_rejected(self):
        """Changed engine bytes cannot reuse a passing measurement generation."""
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            frozen = base / 'generation'
            source = base / 'source'
            paths = [
                'src/scene/visuals/path/auto_core.h',
                'src/scene/visuals/path/auto_core.c',
                'src/scene/visuals/path/envelope_plan.c',
                'src/scene/visuals/stroke/internal.h',
                'src/scene/visuals/path/line_mode.c',
                'src/vklite/runtime.c',
            ]
            hashes = {}
            for name in paths:
                current = source / name
                snapshot = frozen / 'algorithm-source' / name
                current.parent.mkdir(parents=True, exist_ok=True)
                snapshot.parent.mkdir(parents=True, exist_ok=True)
                current.write_text('fixture source\n')
                snapshot.write_bytes(current.read_bytes())
                hashes[name] = hashlib.sha256(current.read_bytes()).hexdigest()
            (source / paths[-1]).write_text('changed native backend\n')
            with self.assertRaisesRegex(ValueError, 'engine changed since measurement'):
                fit.source_compatibility(frozen, {'source_sha256': hashes}, source)

    def test_rejected_context_cannot_emit_a_row(self):
        """A rejected fit cannot accidentally produce an installable initializer."""
        text = fit.c_initializer([{'proposal_status': 'REJECTED'}])
        self.assertNotIn('static const DvzPathAutoProfile', text)


if __name__ == '__main__':
    unittest.main()
