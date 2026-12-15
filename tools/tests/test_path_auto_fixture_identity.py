"""Reject calibration fixtures that cannot be tied to the measured native source."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]


def load_tool(name):
    """Import a CLI module without starting its GPU experiment."""
    spec = importlib.util.spec_from_file_location(
        'calibration_' + name, ROOT / 'tools/path_auto_calibration' / (name + '.py')
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


build = load_tool('build')
matrix = load_tool('matrix')


class FixtureIdentityTests(unittest.TestCase):
    """Exercise provenance rejection without a display or graphics device."""

    def test_measurement_rejects_stale_or_replaced_fixture(self):
        """Changed source, fixture bytes and unqualified build receipts cannot be measured."""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            exe = root / 'bench'
            source = root / 'bench.c'
            exe.write_bytes(b'compiled native source')
            source.write_text('fixture source')
            hashes = {'src/scene/visuals/path/auto.c': 'original native source hash'}
            identity = {
                'source_sha256': hashes,
                'fixture_sha256': matrix.digest(source),
                'executable_sha256': matrix.digest(exe),
                'private_profile_override': False,
            }
            receipt = root / 'identity.json'
            receipt.write_text(json.dumps(identity))
            self.assertEqual(matrix.verify_fixture_identity(exe, hashes), matrix.digest(receipt))
            with self.assertRaisesRegex(SystemExit, 'rebuild the fixture'):
                matrix.verify_fixture_identity(exe, dict(hashes, another_source='new hash'))
            for name in ('bench', 'bench.c'):
                path = root / name
                original = path.read_bytes()
                path.write_bytes(b'replaced after linking')
                with self.assertRaisesRegex(SystemExit, 'rebuild the fixture'):
                    matrix.verify_fixture_identity(exe, hashes)
                path.write_bytes(original)
            # Old receipts cannot establish which native source their objects were built from.
            del identity['source_sha256']
            receipt.write_text(json.dumps(identity))
            with self.assertRaisesRegex(SystemExit, 'rebuild the fixture'):
                matrix.verify_fixture_identity(exe, hashes)
            identity['source_sha256'] = hashes
            identity['private_profile_override'] = True
            receipt.write_text(json.dumps(identity))
            with self.assertRaisesRegex(SystemExit, 'without private profiles'):
                matrix.verify_fixture_identity(exe, hashes)

    def test_fixture_refreshes_objects_and_records_their_source(self):
        """Build refresh must finish before linking, and a failed refresh revokes the receipt."""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            tool = root / 'tools/path_auto_calibration/build.py'
            tool.parent.mkdir(parents=True)
            tool.with_name('bench.c').write_text('fixture source')
            native = root / 'src/scene/native.c'
            native.parent.mkdir(parents=True)
            native.write_text('changed native source')
            configured = root / 'build'
            configured.mkdir()
            (configured / 'CMakeCache.txt').write_text(f'CMAKE_HOME_DIRECTORY:INTERNAL={root}\n')
            (configured / 'compile_commands.json').write_text(
                json.dumps(
                    [
                        {
                            'file': str(root / 'src/scene/tests/query.c'),
                            'directory': str(configured),
                            'command': 'cc -o query.o query.c',
                        }
                    ]
                )
            )
            out = root / 'fixture'
            events = []

            def output(argv, **kwargs):
                if argv[0] == 'git':
                    return 'src/scene/native.c\0'
                return 'cc testing/CMakeFiles/test.o native.o -o testing/dvztest_scene\n'

            def run(argv, **kwargs):
                if argv[0] == 'ninja':
                    events.append('refresh')
                else:
                    # A stale native object must be refreshed before either fixture command.
                    self.assertIn('refresh', events)
                    events.append('compile' if '-I' + str(root) in argv else 'link')
                    Path(argv[argv.index('-o') + 1]).write_bytes(b'refreshed object or executable')

            with (
                patch.object(build, '__file__', str(tool)),
                patch('sys.argv', ['build.py', '--build', str(configured), '--output', str(out)]),
                patch.object(build.subprocess, 'check_output', side_effect=output),
                patch.object(build.subprocess, 'run', side_effect=run),
            ):
                build.main()
                self.assertEqual(events, ['refresh', 'compile', 'link'])
                identity = json.loads((out / 'identity.json').read_text())
                self.assertEqual(
                    identity['source_sha256'],
                    {'src/scene/native.c': hashlib.sha256(native.read_bytes()).hexdigest()},
                )
                self.assertEqual(
                    matrix.verify_fixture_identity(out / 'bench', identity['source_sha256']),
                    matrix.digest(out / 'identity.json'),
                )
                events.clear()
                with patch.object(
                    build.subprocess, 'run', side_effect=subprocess.CalledProcessError(1, 'ninja')
                ):
                    with self.assertRaises(subprocess.CalledProcessError):
                        build.main()
                self.assertEqual(events, [])
                self.assertFalse((out / 'identity.json').exists())


if __name__ == '__main__':
    unittest.main()
