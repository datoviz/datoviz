"""Regress native dependency escapes, architecture mistakes and Debug runtime contamination."""
import json
import shutil
import subprocess

import pytest
from tools.datoviz_build_backend.binary_audit import POLICY_PATH, audit_graph, normalized, resolve_dependency
from tools.datoviz_build_backend.native_formats import read_binary

POLICY = json.loads(POLICY_PATH.read_text())


def binary(kind='elf', architecture='EM_X86_64', needed=(), rpath=('$ORIGIN',), **extra):
    return {'format': kind, 'slices': [dict(architecture=architecture, needed=list(needed),
            rpath=list(rpath), runpath=[], minimum=[15, 0, 0], **extra)]}


def test_elf_requires_real_search_path_not_same_basename_anywhere():
    graph = {'datoviz/libdatoviz.so': binary(needed=['libfreetype.so.6']),
             'datoviz.libs/libfreetype.so.6': binary()}
    record = graph['datoviz/libdatoviz.so']['slices'][0]
    with pytest.raises(ValueError, match='unresolved dependency'):
        resolve_dependency('datoviz/libdatoviz.so', 'libfreetype.so.6', record, graph, POLICY)
    record['rpath'].append('$ORIGIN/../datoviz.libs')
    assert resolve_dependency('datoviz/libdatoviz.so', 'libfreetype.so.6', record, graph, POLICY)['resolution'] == 'datoviz.libs/libfreetype.so.6'


def test_runpath_takes_precedence_over_rpath():
    graph = {'datoviz/libdatoviz.so': binary(), 'datoviz.libs/libfreetype.so.6': binary()}
    record = graph['datoviz/libdatoviz.so']['slices'][0]
    record.update(rpath=['$ORIGIN/../datoviz.libs'], runpath=['$ORIGIN'])
    with pytest.raises(ValueError, match='unresolved dependency'):
        resolve_dependency('datoviz/libdatoviz.so', 'libfreetype.so.6', record, graph, POLICY)


@pytest.mark.parametrize('bad', ['/tmp/build/lib', '/opt/homebrew/lib', '', '.', '@executable_path/lib', '$ORIGIN/../../../escape'])
def test_build_or_process_dependent_search_paths_fail(bad):
    graph = {'datoviz/libdatoviz.so': binary(rpath=[bad]),
             'datoviz/libshaderc_shared.so.1': binary()}
    assert audit_graph(graph, 'manylinux_2_34_x86_64', POLICY)


def test_all_nodes_are_checked_and_dependency_architecture_matches():
    graph = {'datoviz/libdatoviz.so': binary(needed=['libfreetype.so.6']),
             'datoviz/libfreetype.so.6': binary(architecture='EM_AARCH64'),
             'datoviz/libshaderc_shared.so.1': binary()}
    errors = audit_graph(graph, 'manylinux_2_34_x86_64', POLICY)
    assert any('dependency architecture mismatch' in e for e in errors)
    assert any('wheel tag' in e for e in errors)
    graph['datoviz/libfreetype.so.6'] = binary(needed=['missing-transitive.so'])
    assert any('missing-transitive' in e for e in audit_graph(graph, 'manylinux_2_34_x86_64', POLICY))


def test_windows_delayed_debug_crt_and_unknown_external_dll_fail():
    graph = {'datoviz/datoviz.dll': binary('pe', 34404, rpath=[], delayed=['VCRUNTIME140D.dll'.lower()])}
    assert any('Debug runtime' in e for e in audit_graph(graph, 'win_amd64', POLICY))
    graph['datoviz/datoviz.dll']['slices'][0]['delayed'] = ['unbundled-vendor.dll']
    assert any('unresolved dependency' in e for e in audit_graph(graph, 'win_amd64', POLICY))


def test_macos_loader_path_resolves_and_wrong_os_or_absolute_id_fail():
    graph = {'datoviz/libdatoviz.dylib': binary('macho', 16777228, needed=['@loader_path/.dylibs/libfreetype.6.dylib'], rpath=[]),
             'datoviz/.dylibs/libfreetype.6.dylib': binary('macho', 16777228, rpath=[])}
    record = graph['datoviz/libdatoviz.dylib']['slices'][0]
    assert resolve_dependency('datoviz/libdatoviz.dylib', record['needed'][0], record, graph, POLICY)['class'] == 'bundled'
    record['install_name'] = '/opt/homebrew/lib/libdatoviz.dylib'
    assert any('install name' in e for e in audit_graph(graph, 'macosx_15_0_arm64', POLICY))
    record['install_name'] = '@rpath/libdatoviz.dylib'
    record['minimum'] = [16, 0, 0]
    assert any('deployment target' in e for e in audit_graph(graph, 'macosx_15_0_arm64', POLICY))


def test_real_elf_dynamic_metadata(tmp_path):
    compiler = shutil.which('cc')
    if not compiler:
        pytest.skip('C compiler unavailable for ELF reader fixture')
    import sys
    if not sys.platform.startswith('linux'):
        pytest.skip('ELF fixture requires a Linux compiler')
    source = tmp_path / 'fixture.c'
    source.write_text('int fixture(void){return 1;}\n')
    target = tmp_path / 'libfixture.so'
    subprocess.run([compiler, '-shared', '-fPIC', str(source), '-Wl,-rpath,$ORIGIN/deps', '-Wl,-soname,libfixture.so', '-o', str(target)], check=True)
    record = read_binary(target.read_bytes(), 'elf')[0]
    assert record['runpath'] == ['$ORIGIN/deps']
    assert record['soname'] == 'libfixture.so'
    assert record['architecture'] in ['EM_X86_64', 'EM_AARCH64']


def test_archive_paths_cannot_escape_or_use_windows_drive():
    for value in ['../bad', '/absolute', 'C:/build/lib.dll', 'x\\y']:
        with pytest.raises(ValueError):
            normalized(value)


def test_real_macho_install_id_and_deployment_reader():
    import struct
    identity = b'@rpath/libfixture.dylib\0'
    padded = identity + b'\0' * ((-len(identity)) % 8)
    dylib = struct.pack('<IIIIII', 0xd, 24 + len(padded), 24, 0, 0, 0) + padded
    minimum = struct.pack('<IIII', 0x24, 16, 0xf0000, 0xf0000)
    header = struct.pack('<IiiIIIII', 0xfeedfacf, 16777228, 0, 6, 2, len(dylib) + len(minimum), 0, 0)
    record = read_binary(header + dylib + minimum, 'macho')[0]
    assert record['install_name'] == '@rpath/libfixture.dylib'
    assert record['minimum'] == [15, 0, 0]


def test_unknown_or_malformed_native_binary_is_not_accepted():
    for kind, blob in [('elf', b'\x7fELF'), ('pe', b'MZ'), ('macho', b'\xcf\xfa\xed\xfe')]:
        with pytest.raises(Exception):
            read_binary(blob, kind)


def test_wheels_ci_audits_downloaded_matrix_and_retains_failure_report():
    import yaml
    from pathlib import Path
    workflow=yaml.load((Path(__file__).resolve().parents[2]/'.github/workflows/wheels.yml').read_text(),Loader=yaml.BaseLoader)
    job=workflow['jobs']['binary-audit']
    assert set(job['needs'])=={'linux','macos','windows'}
    assert any(step.get('with',{}).get('pattern')=='wheel-*' for step in job['steps'])
    assert any('audit_wheel.py' in step.get('run','') and '--require-matrix' in step['run'] for step in job['steps'])
    # The auditor compares wheel notices with source authorities in nested submodules.
    import configparser
    import shlex
    root = Path(__file__).resolve().parents[2]
    modules = configparser.ConfigParser()
    modules.read(root / '.gitmodules')
    authorities = [line.strip() for line in (root / 'licenses/THIRD_PARTY_LICENSES.txt').read_text().splitlines()
                   if line.strip() and not line.startswith('#')]
    required = {modules[section]['path'] for section in modules.sections()
                if any(name.startswith(modules[section]['path'] + '/') for name in authorities)}
    steps = job['steps']
    init_index = next((i for i, step in enumerate(steps)
                       if 'git submodule update' in step.get('run', '')), None)
    assert init_index is not None, 'audit checkout must initialize source license authorities'
    command = shlex.split(steps[init_index]['run'])
    assert '--init' in command and '--recursive' in command
    assert required == {arg for arg in command if arg.startswith('external/')}
    assert 'data' not in command
    check_index = next(i for i, step in enumerate(steps)
                       if 'check_third_party_notices.py' in step.get('run', ''))
    audit_index = next(i for i, step in enumerate(steps)
                       if 'audit_wheel.py' in step.get('run', ''))
    assert 0 < init_index < check_index < audit_index
    upload=next(step for step in job['steps'] if step.get('uses','').startswith('actions/upload-artifact@'))
    assert upload['if']=='always()' and upload['with']['if-no-files-found']=='error'


def test_macos_repair_cannot_retag_newer_dependencies_as_an_older_baseline(tmp_path):
    import struct
    import zipfile
    from tools.datoviz_build_backend.repair import _validate_macos_deployment_target
    minimum = struct.pack('<IIII', 0x24, 16, 0x1a0000, 0x1a0000)
    header = struct.pack('<IiiIIIII', 0xfeedfacf, 16777228, 0, 6, 1, len(minimum), 0, 0)
    wheel = tmp_path / 'datoviz-0.4.0rc3-py3-none-macosx_26_0_arm64.whl'
    with zipfile.ZipFile(wheel, 'w') as archive:
        archive.writestr('datoviz/libdependency.dylib', header + minimum)
    with pytest.raises(RuntimeError, match='Rebuild dependencies'):
        _validate_macos_deployment_target(wheel, 'macosx_15_0_arm64')
    _validate_macos_deployment_target(wheel, 'macosx_26_0_arm64')


def test_macos_diagnostic_tag_keeps_its_own_minimum_without_changing_release_matrix():
    import copy
    policy = copy.deepcopy(POLICY)
    policy['architectures']['macosx_26_0_arm64'] = policy['architectures']['macosx_15_0_arm64']
    graph = {name: binary('macho', 16777228, rpath=[]) for name in (
        'datoviz/libdatoviz.dylib', 'datoviz/libshaderc_shared.1.dylib',
        'datoviz/libvulkan.1.dylib', 'datoviz/libMoltenVK.dylib')}
    for value in graph.values():
        value['slices'][0]['minimum'] = [26, 0, 0]
    assert audit_graph(graph, 'macosx_26_0_arm64', policy) == []
    assert any('deployment target' in e for e in audit_graph(graph, 'macosx_15_0_arm64', POLICY))
    assert 'macosx_26_0_arm64' not in POLICY['architectures']


@pytest.mark.parametrize('tag,kind,arch,core,xml', [
    ('win_amd64', 'pe', 34404, 'datoviz.dll', 'tinyxml2.dll'),
    ('manylinux_2_34_x86_64', 'elf', 'EM_X86_64', 'libdatoviz.so', 'libtinyxml2-ea209083.so.9.0.0'),
])
def test_svg_marker_runtime_is_resolved_only_when_bundled(tag, kind, arch, core, xml):
    paths = [] if kind == 'pe' else ['$ORIGIN']
    graph = {'datoviz/' + core: binary(kind, arch, needed=[xml], rpath=paths)}
    if kind == 'elf':
        graph['datoviz/libshaderc_shared.so.1'] = binary()
    assert any('unresolved dependency' in e for e in audit_graph(graph, tag, POLICY))
    graph['datoviz/' + xml] = binary(kind, arch, rpath=paths)
    assert not audit_graph(graph, tag, POLICY)
