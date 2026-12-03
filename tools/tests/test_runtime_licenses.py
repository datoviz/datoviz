"""Final binary and static compiler coverage requires intact reviewed notice payloads."""

import io
import json
from pathlib import Path
from zipfile import ZipFile

import pytest

from tools.datoviz_build_backend.config import ROOT
from tools.datoviz_build_backend.binary_audit import POLICY_PATH
from tools.datoviz_build_backend.license_payload import package_license_paths
from tools.datoviz_build_backend.runtime_licenses import audit_license_coverage, license_inventory


def wheel_notices(*, omit=None, tamper=None):
    stream = io.BytesIO()
    with ZipFile(stream, 'w') as archive:
        for source, target in package_license_paths():
            name = target.as_posix()
            if name != omit:
                archive.writestr('datoviz-0.4.0rc3.dist-info/licenses/' + name,
                                 b'changed' if name == tamper else source.read_bytes())
    stream.seek(0)
    return ZipFile(stream)


def test_every_bundled_component_and_static_shaderc_has_authorities():
    policy = json.loads(POLICY_PATH.read_text())
    graph = {'datoviz/datoviz.dll': {}, 'datoviz.libs/msvcp140-abcdef.dll': {}}
    with wheel_notices() as archive:
        result = audit_license_coverage(archive, graph, 'win_amd64', policy)
    assert set(result['binaries']) == set(graph)
    assert result['binaries']['datoviz.libs/msvcp140-abcdef.dll'][0]['notice_only']
    assert any('glslang' in r['path'] for r in result['static_components']['shaderc'])
    assert any('spirv-headers' in r['path'] for r in result['static_components']['shaderc'])


def test_missing_static_compiler_notice_fails_even_without_a_shaderc_dll():
    policy = json.loads(POLICY_PATH.read_text())
    with wheel_notices(omit='licenses/runtime/glslang-vcpkg.txt') as archive:
        with pytest.raises(KeyError):
            audit_license_coverage(archive, {'datoviz/datoviz.dll': {}}, 'win_amd64', policy)


def test_changed_authority_and_unknown_component_fail():
    policy = json.loads(POLICY_PATH.read_text())
    with wheel_notices(tamper='licenses/runtime/freetype-vcpkg.txt') as archive:
        with pytest.raises(ValueError, match='differs'):
            audit_license_coverage(archive, {'datoviz/libfreetype.so': {}}, 'manylinux_2_34_x86_64', policy)
    with wheel_notices() as archive:
        with pytest.raises(ValueError, match='unmapped'):
            audit_license_coverage(archive, {'datoviz/mystery.dll': {}}, 'win_amd64', policy)


def test_runtime_inventory_and_package_manifest_are_consistent():
    inventory = license_inventory()
    assert set(json.loads(POLICY_PATH.read_text())['components']) <= inventory['components'].keys()
    assert all(row['source'] and len(row['sha256']) == 64 for row in inventory['authorities'])


def test_git_preserves_provider_notice_bytes_with_autocrlf_enabled(tmp_path):
    import shutil
    import subprocess
    if shutil.which('git') is None:
        pytest.skip('Git is required for the notice byte-preservation check')
    subprocess.run(['git', 'init', '-q', str(tmp_path)], check=True)
    folder = tmp_path / 'licenses/runtime'
    folder.mkdir(parents=True)
    shutil.copyfile(ROOT / 'licenses/runtime/.gitattributes', folder / '.gitattributes')
    names = ['freetype-vcpkg.txt', 'freetype-rpm-FTL.TXT', 'graphite2-rpm-LICENSE']
    for name in names:
        shutil.copyfile(ROOT / 'licenses/runtime' / name, folder / name)
    subprocess.run(['git', '-c', 'core.autocrlf=true', 'add', '.'], cwd=tmp_path, check=True)
    for name in names:
        staged = subprocess.check_output(['git', 'show', ':licenses/runtime/' + name], cwd=tmp_path)
        assert staged == (ROOT / 'licenses/runtime' / name).read_bytes()
