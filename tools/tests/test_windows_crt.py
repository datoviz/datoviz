"""MSVC runtime provenance, architecture and dependency closure controls."""

from pathlib import Path
import hashlib
import json

import pytest

from tools.datoviz_build_backend import windows_crt


def setup_crt(tmp_path, monkeypatch, arch='x64'):
    records = {
        b'core': dict(architecture=0x8664, linker=(14, 44), imports={'msvcp140.dll'}),
        b'cpp': dict(architecture=0x8664, linker=(14, 44), imports={'vcruntime140.dll'}),
        b'crt': dict(architecture=0x8664, linker=(14, 44), imports={'kernel32.dll'}),
    }
    monkeypatch.setattr(windows_crt, 'pe_metadata', lambda data: records[data])
    root = tmp_path / '14.44.35208'
    folder = root / arch / 'Microsoft.VC143.CRT'
    folder.mkdir(parents=True)
    (folder / 'msvcp140.dll').write_bytes(b'cpp')
    (folder / 'vcruntime140.dll').write_bytes(b'crt')
    return root, records


def test_runtime_closure_is_bundled_adjacent_to_native_consumers(tmp_path, monkeypatch):
    root, _ = setup_crt(tmp_path, monkeypatch)
    files = {'datoviz/datoviz.dll': b'core'}
    directory, receipts = windows_crt.resolve_crt(files, 'win_amd64', root)
    assert directory == root / 'x64/Microsoft.VC143.CRT'
    assert {r['original_name'] for r in receipts} == {'msvcp140.dll', 'vcruntime140.dll'}
    assert set(files) == {'datoviz/datoviz.dll'}
    assert {r['toolset'] for r in receipts} == {'14.44.35208'}
    assert all(r['source_sha256'] and r['architecture'] == 'x64' for r in receipts)


def test_system_runtime_is_never_an_implicit_fallback(tmp_path, monkeypatch):
    setup_crt(tmp_path, monkeypatch)
    with pytest.raises(RuntimeError, match='VCToolsRedistDir'):
        windows_crt.resolve_crt({'datoviz/datoviz.dll': b'core'}, 'win_amd64', None)


@pytest.mark.parametrize('bad', ['old', 'wrong-architecture', 'conflicting-staged-runtime'])
def test_runtime_must_match_toolchain_and_wheel(tmp_path, monkeypatch, bad):
    root, records = setup_crt(tmp_path, monkeypatch)
    files = {'datoviz/datoviz.dll': b'core'}
    if bad == 'old':
        records[b'cpp']['linker'] = (14, 43)
    elif bad == 'wrong-architecture':
        records[b'cpp']['architecture'] = 0xAA64
    else:
        files['datoviz/msvcp140.dll'] = b'crt'
    with pytest.raises(RuntimeError):
        windows_crt.resolve_crt(files, 'win_amd64', root)


def test_arm64_runtime_uses_arm64_redist(tmp_path, monkeypatch):
    root, records = setup_crt(tmp_path, monkeypatch, 'arm64')
    for value in records.values():
        value['architecture'] = 0xAA64
    directory, receipts = windows_crt.resolve_crt({'datoviz/datoviz.dll': b'core'}, 'win_arm64', root)
    assert all(r['architecture'] == 'arm64' for r in receipts)


def test_prune_preserves_transitive_and_lazy_dlls_and_removes_unused_import_libraries(monkeypatch):
    graph = {
        b'core': {'freetype.dll', 'pthreadvc3.dll'},
        b'font': {'brotlidec.dll'}, b'decoder': {'brotlicommon.dll'},
        b'shaderc': {'spirv-tools-shared.dll'},
    }
    monkeypatch.setattr(windows_crt, 'pe_metadata', lambda data: {'imports': graph.get(data, set())})
    files = {'datoviz/datoviz.dll': b'core', 'datoviz/datoviz.lib': b'import',
             'datoviz/freetype.dll': b'font', 'datoviz/brotlidec.dll': b'decoder',
             'datoviz/brotlicommon.dll': b'common', 'datoviz/pthreadVC3.dll': b'pthread',
             'datoviz/libshaderc_shared.dll': b'shaderc', 'datoviz/SPIRV-Tools-shared.dll': b'spirv',
             'datoviz/brotlienc.dll': b'encoder', 'datoviz/pthreadVCE3.dll': b'unused',
             'datoviz/datoviz_core.dll': b'unused', 'datoviz/datoviz_core.lib': b'import'}
    removed = windows_crt.prune_unused_dlls(files)
    assert set(removed) == {'datoviz/brotlienc.dll', 'datoviz/pthreadVCE3.dll',
                            'datoviz/datoviz_core.dll', 'datoviz/datoviz_core.lib'}
    assert 'datoviz/datoviz.lib' in files
    assert 'datoviz/SPIRV-Tools-shared.dll' in files
    assert 'datoviz/brotlicommon.dll' in files


def crt_payload():
    original = b'original signed Microsoft library'
    receipt = {'original_name': 'msvcp140.dll', 'source_sha256': hashlib.sha256(original).hexdigest()}
    return {'datoviz.libs/msvcp140-' + 'a' * 32 + '.dll': original,
            'datoviz/_wheel_payload.json': json.dumps({'metadata': {'windows_crt': [receipt]}}).encode()}


def test_repaired_crt_can_be_renamed_but_never_modified():
    files = crt_payload()
    assert len(windows_crt.verify_crt_payload(files)) == 1
    dll = next(n for n in files if n.endswith('.dll'))
    files[dll] += b'import-name rewrite'
    with pytest.raises(RuntimeError, match='bytes changed during repair'):
        windows_crt.verify_crt_payload(files)


@pytest.mark.parametrize('bad', ['missing', 'duplicate', 'unreceipted'])
def test_crt_receipts_cover_every_payload_exactly_once(bad):
    files = crt_payload()
    dll = next(n for n in files if n.endswith('.dll'))
    if bad == 'missing':
        del files[dll]
    elif bad == 'duplicate':
        files['datoviz/msvcp140.dll'] = files[dll]
    else:
        files['datoviz/_wheel_payload.json'] = b'{}'
    with pytest.raises(RuntimeError, match='Microsoft CRT'):
        windows_crt.verify_crt_payload(files)
