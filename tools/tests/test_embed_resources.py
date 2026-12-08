"""Check actual CMake resource output and command-line-independent large inventories."""
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ['embed_resources.cmake', 'embed_text_resources.cmake']


def embed(script, output, argument):
    return subprocess.run(
        [shutil.which('cmake') or 'cmake', argument, '-DPREFIX=probe', f'-DOUTPUT={output}',
         '-P', str(ROOT / 'cmake' / script)], capture_output=True, text=True, check=False
    )


@pytest.mark.parametrize('script', SCRIPTS)
def test_manifest_preserves_resource_bytes_and_order(tmp_path, script):
    first = tmp_path / 'first source.txt'
    second = tmp_path / 'second.bin'
    first.write_bytes(b'abc\n')
    second.write_bytes(b'xyz')
    files = f'{first};{second}'
    manifest = tmp_path / 'inventory.txt'
    manifest.write_text(files)
    legacy = tmp_path / 'legacy.c'
    current = tmp_path / 'current.c'
    assert embed(script, legacy, f'-DFILES={files}').returncode == 0
    assert embed(script, current, f'-DFILES_FILE={manifest}').returncode == 0
    assert current.read_bytes() == legacy.read_bytes()
    generated = current.read_text()
    assert '0x61,0x62,0x63,0x0a,' in generated
    assert generated.index('DVZ_RESOURCE_probe_first_source') < generated.index('DVZ_RESOURCE_probe_second')
    if script == 'embed_text_resources.cmake':
        assert '0x78,0x79,0x7a,0x00' in generated


@pytest.mark.parametrize('script', SCRIPTS)
def test_large_inventory_does_not_enter_command_line(tmp_path, script):
    paths = []
    for i in range(900):
        p = tmp_path / f'resource_{i:04d}.bin'
        p.write_bytes(b'x')
        paths.append(str(p))
    contents = ';'.join(paths)
    assert len(contents) > 32767
    manifest = tmp_path / 'inventory.txt'
    manifest.write_text(contents)
    output = tmp_path / 'resources.c'
    result = embed(script, output, f'-DFILES_FILE={manifest}')
    assert result.returncode == 0, result.stderr
    generated = output.read_text()
    assert generated.count('static const unsigned char DVZ_RESOURCE_probe_resource_') == len(paths)
    assert 'strcmp(name, "resource_0000")' in generated
    assert 'strcmp(name, "resource_0899")' in generated


@pytest.mark.parametrize('script', SCRIPTS)
def test_missing_inventory_fails_instead_of_emitting_empty_resources(tmp_path, script):
    result = embed(script, tmp_path / 'resources.c', f'-DFILES_FILE={tmp_path / "absent"}')
    assert result.returncode != 0
