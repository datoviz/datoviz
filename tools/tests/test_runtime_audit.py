"""Loader isolation and evidence must fail on fallback libraries or unexercised providers."""
import hashlib
from pathlib import Path
import pytest
from tools.datoviz_build_backend.runtime_audit import isolated_environment, verify_modules, validation_environment


def test_isolation_removes_loader_injection_sdk_and_developer_path(tmp_path, monkeypatch):
    monkeypatch.setenv('PATH', '/developer/sdk/bin')
    for key in ['LD_PRELOAD', 'LD_AUDIT', 'DYLD_INSERT_LIBRARIES', 'DYLD_FRAMEWORK_PATH', 'VK_LAYER_PATH', 'VULKAN_SDK']:
        monkeypatch.setenv(key, '/developer/sdk')
    env = isolated_environment(tmp_path / 'python')
    assert '/developer' not in env['PATH']
    assert not any(k.startswith(('LD_', 'DYLD_', 'VK_', 'VULKAN_')) for k in env)


def test_loaded_packaged_library_must_match_relocated_path_and_hash(tmp_path):
    root = tmp_path / 'relocated';path = root / 'datoviz/libdatoviz.so'
    path.parent.mkdir(parents=True);path.write_bytes(b'correct')
    hashes = {'datoviz/libdatoviz.so': hashlib.sha256(b'correct').hexdigest()}
    assert verify_modules([str(path)], root, hashes, render=False)['not_exercised'] == []
    other = tmp_path / 'sdk/libdatoviz.so';other.parent.mkdir();other.write_bytes(b'correct')
    with pytest.raises(RuntimeError, match='outside its wheel'):
        verify_modules([str(other)], root, hashes, render=False)
    path.write_bytes(b'changed')
    with pytest.raises(RuntimeError, match='changed'):
        verify_modules([str(path)], root, hashes, render=False)


def test_unobserved_lazy_provider_and_alternate_dependency_filename_fail(tmp_path):
    root = tmp_path/'root';path=root/'datoviz/libdatoviz.so';path.parent.mkdir(parents=True);path.write_bytes(b'core')
    hashes={'datoviz/libdatoviz.so':hashlib.sha256(b'core').hexdigest(), 'datoviz/libshaderc_shared.so.1':'sha'}
    with pytest.raises(RuntimeError, match='not observed'):
        verify_modules([str(path)],root,hashes,render=False)
    external=tmp_path/'libfreetype.so.6';external.write_bytes(b'fallback')
    with pytest.raises(RuntimeError, match='unexpected filename'):
        verify_modules([str(external)],root,hashes,render=False)


def test_missing_validation_layer_is_failure_not_skip(tmp_path, monkeypatch):
    monkeypatch.delenv('VK_LAYER_PATH',raising=False);monkeypatch.delenv('VK_ADD_LAYER_PATH',raising=False);monkeypatch.delenv('VULKAN_SDK',raising=False)
    monkeypatch.setattr(Path,'glob',lambda self,pattern: iter(()))
    with pytest.raises(RuntimeError,match='required Khronos'):
        validation_environment(tmp_path/'python',tmp_path)


def test_apple_system_framework_png_is_not_a_package_fallback(tmp_path, monkeypatch):
    import tools.datoviz_build_backend.runtime_audit as audit
    monkeypatch.setattr(audit.sys, 'platform', 'darwin')
    root=tmp_path/'root';path=root/'datoviz/libdatoviz.dylib';path.parent.mkdir(parents=True);path.write_bytes(b'core')
    hashes={'datoviz/libdatoviz.dylib':hashlib.sha256(b'core').hexdigest()}
    modules=verify_modules([str(path),'/System/Library/Frameworks/ImageIO.framework/Resources/libPng.dylib'],root,hashes,render=False)
    assert modules['not_exercised']==[]


def test_system_validation_layer_lookup_includes_multiarch_and_lib64(monkeypatch):
    from tools.datoviz_build_backend import runtime_audit
    monkeypatch.setattr(runtime_audit.sys, 'platform', 'linux')
    monkeypatch.setattr(runtime_audit.sysconfig, 'get_config_var', lambda key: 'x86_64-linux-gnu')
    manifest = Path('/usr/share/vulkan/explicit_layer.d/validation.json')
    name = Path('libVkLayer_khronos_validation.so')
    candidates = runtime_audit.validation_library_candidates(manifest, name)
    assert Path('/usr/lib/x86_64-linux-gnu') / name in candidates
    assert Path('/usr/lib64') / name in candidates
    assert Path('/lib/x86_64-linux-gnu') / name in candidates
    absolute = Path('/sdk/lib/libVkLayer_khronos_validation.so')
    assert runtime_audit.validation_library_candidates(manifest, absolute) == [absolute]
