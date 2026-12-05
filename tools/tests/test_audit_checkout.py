"""Audit fingerprints must survive a Windows Git checkout without accepting edits."""
import shutil
import subprocess
from pathlib import Path

from tools.datoviz_build_backend import binary_audit, runtime_audit


def test_windows_checkout_preserves_audit_fingerprints(tmp_path, monkeypatch):
    root = Path(__file__).resolve().parents[2]
    expected_runtime = runtime_audit.runtime_audit_identity()
    expected_binary = binary_audit.audit_identity()
    names = (
        'runtime_audit.py', 'runtime_inventory.py', 'native_formats.py', 'validate.py',
        'binary_audit.py', 'manifest.py', 'tags.py', 'runtime_licenses.py',
        'license_payload.py', 'binary_policy.json', 'windows_crt.py',
    )
    paths = [Path('tools/datoviz_build_backend') / name for name in names]
    paths.extend((Path('tools/release_wheels/runtime_policy_probe.c'),
                  Path('licenses/RUNTIME_LICENSES.json')))
    repo = tmp_path / 'repo'
    repo.mkdir()

    def git(*args):
        return subprocess.run(['git', '-C', str(repo), *args], check=True,
                              capture_output=True, text=True)

    git('init')
    git('config', 'core.autocrlf', 'true')
    git('config', 'core.attributesFile', str(tmp_path / 'no-global-attributes'))
    for path in paths:
        target = repo / path
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / path, target)
    attributes = root / '.gitattributes'
    if attributes.exists():
        shutil.copyfile(attributes, repo / '.gitattributes')
    git('add', '.')
    checkout = tmp_path / 'checkout'
    git('checkout-index', '--all', f'--prefix={checkout.as_posix()}/')

    monkeypatch.setattr(runtime_audit, '__file__', str(checkout / 'tools/datoviz_build_backend/runtime_audit.py'))
    monkeypatch.setattr(runtime_audit, 'ROOT', checkout)
    monkeypatch.setattr(binary_audit, '__file__', str(checkout / 'tools/datoviz_build_backend/binary_audit.py'))
    monkeypatch.setattr(binary_audit, 'ROOT', checkout)
    monkeypatch.setattr(binary_audit, 'POLICY_PATH', checkout / 'tools/datoviz_build_backend/binary_policy.json')
    assert runtime_audit.runtime_audit_identity() == expected_runtime
    assert binary_audit.audit_identity() == expected_binary
    for path in paths:
        assert b'\r\n' not in (checkout / path).read_bytes(), path

    # Actual source edits must still invalidate retained evidence.
    source = checkout / 'tools/datoviz_build_backend/native_formats.py'
    source.write_bytes(source.read_bytes() + b'\n# Changed audit implementation.\n')
    assert runtime_audit.runtime_audit_identity() != expected_runtime
    assert binary_audit.audit_identity() != expected_binary
