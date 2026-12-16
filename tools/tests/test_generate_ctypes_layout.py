"""Check generated ctypes layouts on the host and on a simulated wasm32 (ILP32) target.

The simulation executes the same generated module with a `ctypes` whose pointers, size_t and long
are 4 bytes wide. Set DVZ_WASM32_ABI to the output of `generate_ctypes_abi.py --emcc` to compare
every record with the layout compiled by Emscripten.
"""

from __future__ import annotations

import ctypes
import importlib
import json
import os
import sys
import types
from pathlib import Path
from typing import Any
from unittest import mock

import pytest


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'bindings'))

import generate_ctypes as ctypes_gen  # noqa: E402


API = Path(os.environ.get('DVZ_BINDINGS_API', ROOT / 'build/bindings/datoviz_api.json'))
HOST_ABI = ROOT / 'build/bindings/ctypes_abi.json'

requires_align = pytest.mark.skipif(
    sys.version_info < (3, 13), reason='ctypes.Structure._align_ requires Python 3.13+'
)
requires_api = pytest.mark.skipif(not API.exists(), reason='run `just api-json` first')


class _FakeLibrary:
    def __getattr__(self, _name: str) -> types.SimpleNamespace:
        return types.SimpleNamespace()


def _ctypes_module(*, wasm32: bool) -> types.ModuleType:
    module = types.ModuleType('ctypes')
    module.__dict__.update(
        {name: value for name, value in vars(ctypes).items() if not name.startswith('__')}
    )
    loader = types.SimpleNamespace(LoadLibrary=lambda _path: _FakeLibrary())
    overrides: dict[str, Any] = {'cdll': loader}
    if wasm32:
        overrides.update(
            c_void_p=ctypes.c_uint32,
            c_char_p=ctypes.c_uint32,
            c_size_t=ctypes.c_uint32,
            c_ssize_t=ctypes.c_int32,
            c_long=ctypes.c_int32,
            c_ulong=ctypes.c_uint32,
            POINTER=lambda _target: ctypes.c_uint32,
            CFUNCTYPE=lambda *_signature: ctypes.c_uint32,
        )
    module.__dict__.update(overrides)
    return module


def _execute(text: str, tmp_path: Path, *, wasm32: bool) -> dict[str, Any]:
    library = tmp_path / 'libdatoviz.so'
    library.touch()
    namespace: dict[str, Any] = {'__file__': str(tmp_path / '_ctypes.py')}
    with (
        mock.patch.dict(os.environ, {'DATOVIZ_LIBRARY': str(library)}),
        mock.patch.dict(sys.modules, {'ctypes': _ctypes_module(wasm32=wasm32)}),
    ):
        exec(compile(text, namespace['__file__'], 'exec'), namespace)
    return namespace


def _record(name: str, size: int, align: int, *fields: tuple[str, str, int, int]) -> dict[str, Any]:
    return {
        'name': name,
        'kind': 'struct',
        'opaque': False,
        'size': size,
        'align': align,
        'fields': [
            {'name': field, 'type': {'qualtype': qualtype}, 'offset': offset, 'size': field_size}
            for field, qualtype, offset, field_size in fields
        ],
    }


def _generate(*records: dict[str, Any], **kwargs: Any) -> str:
    # The generated input-event union always refers to these records.
    names = [name for _, name in ctypes_gen.SYNTHETIC_RECORD_FIELDS['DvzInputEventContent']]
    support = [_record(name, 4, 4, ('value', 'uint32_t', 0, 4)) for name in names]
    forced = {record['name'] for record in records}
    api = {'records': [*support, *records]}
    return ctypes_gen.generate(api, forced_layout_records=forced, **kwargs)[0]


def _layout(cls: Any) -> tuple[int, dict[str, int]]:
    offsets = {
        name: getattr(cls, name).offset
        for name, *_ in cls._fields_
        if not name.startswith('_ctypes_padding')
    }
    return ctypes.sizeof(cls), offsets


def _repository_text() -> str:
    policy = ctypes_gen.DEFAULT_POLICY
    return ctypes_gen.generate(
        json.loads(API.read_text(encoding='utf8')),
        forced_layout_records=ctypes_gen._layout_records_from_policy(policy),
        required_alignments=ctypes_gen._required_alignments_from_policy(policy),
        concrete_record_policy=ctypes_gen._concrete_record_policy_from_policy(policy),
        callback_policy=ctypes_gen._callback_policy_from_policy(policy),
        owned_string_returns=ctypes_gen._owned_string_returns_from_policy(policy),
    )[0]


def _assert_matches(namespace: dict[str, Any], facts: dict[str, Any]) -> None:
    checked = 0
    for name in namespace['_DATOVIZ_CTYPES_LAYOUT_RECORDS']:
        record = facts[name]
        size, offsets = _layout(namespace[name])
        assert size == record['size'], name
        assert ctypes.alignment(namespace[name]) == record['align'], name
        assert offsets == record['fields'], name
        checked += 1
    assert checked > 200


@pytest.mark.parametrize(('wasm32', 'expected'), [(False, (32, 16, 24)), (True, (20, 12, 16))])
def test_pointer_after_u32_uses_natural_padding(
    tmp_path: Path, wasm32: bool, expected: tuple[int, int, int]
) -> None:
    ticks = _record(
        'DvzAxisTicks',
        32,
        8,
        ('struct_size', 'uint32_t', 0, 4),
        ('flags', 'uint32_t', 4, 4),
        ('count', 'uint32_t', 8, 4),
        ('values', 'const double *', 16, 8),
        ('labels', 'const char *const *', 24, 8),
    )
    text = _generate(ticks)
    assert '(ctypes.c_uint8 *' not in text
    size, offsets = _layout(_execute(text, tmp_path, wasm32=wasm32)['DvzAxisTicks'])
    assert (size, offsets['values'], offsets['labels']) == expected


@requires_align
@pytest.mark.parametrize(('wasm32', 'padding'), [(False, 8), (True, 12)])
def test_over_aligned_matrix_padding_follows_the_target(
    tmp_path: Path, wasm32: bool, padding: int
) -> None:
    desc = _record(
        'DvzDesc',
        112,
        16,
        ('ids', 'uint64_t[4]', 0, 32),
        ('label', 'const char *', 32, 8),
        ('matrix', 'mat4', 48, 64),
    )
    desc['fields'][-1]['type']['canonical'] = 'float[4][4]'
    text = _generate(desc, required_alignments={'DvzDesc': 16})
    cls = _execute(text, tmp_path, wasm32=wasm32)['DvzDesc']
    assert _layout(cls) == (112, {'ids': 0, 'label': 32, 'matrix': 48})
    assert [ctypes.sizeof(t) for n, t in cls._fields_ if n.startswith('_ctypes')] == [padding]


@requires_align
@pytest.mark.parametrize('wasm32', [False, True])
def test_over_alignment_without_a_host_gap_is_kept(tmp_path: Path, wasm32: bool) -> None:
    """Two pointers end at 16 on the host, so only the type reveals the wasm32 padding."""
    pair = _record(
        'DvzPair', 80, 16, ('a', 'void *', 0, 8), ('b', 'void *', 8, 8), ('m', 'mat4', 16, 64)
    )
    pair['fields'][-1]['type']['canonical'] = 'float[4][4]'
    text = _generate(pair, required_alignments={'DvzPair': 16})
    cls = _execute(text, tmp_path, wasm32=wasm32)['DvzPair']
    assert cls.m.offset == 16


@pytest.mark.parametrize('wasm32', [False, True])
def test_opaque_bytes_are_kept(tmp_path: Path, wasm32: bool) -> None:
    """Bytes that no alignment explains stand for C content missing from the metadata."""
    record = _record('DvzOpaque', 40, 4, ('a', 'uint32_t', 0, 4), ('b', 'uint32_t', 24, 4))
    cls = _execute(_generate(record), tmp_path, wasm32=wasm32)['DvzOpaque']
    assert _layout(cls) == (40, {'a': 0, 'b': 24})


@pytest.mark.parametrize('wasm32', [False, True])
def test_embedded_over_aligned_record_without_effective_alignment(
    tmp_path: Path, wasm32: bool
) -> None:
    child = _record('DvzChild', 32, 16, ('x', 'float[4]', 0, 16), ('y', 'float', 16, 4))
    parent = _record('DvzParent', 48, 16, ('p', 'void *', 0, 8), ('child', 'DvzChild', 16, 32))
    namespace = _execute(_generate(child, parent), tmp_path, wasm32=wasm32)
    assert ctypes.sizeof(namespace['DvzChild']) == 32
    assert _layout(namespace['DvzParent']) == (48, {'p': 0, 'child': 16})


def test_packed_layout_is_rejected() -> None:
    record = _record('DvzPacked', 5, 1, ('a', 'uint8_t', 0, 1), ('b', 'uint32_t', 1, 4))
    with pytest.raises(ValueError, match='DvzPacked.b: ctypes cannot represent C offset 1'):
        _generate(record)


@pytest.mark.parametrize('node', [None, 'node'])
def test_abi_probe_records_the_target_pointer_size(node: str | None) -> None:
    pytest.importorskip('clang.cindex')
    abi_gen = importlib.import_module('generate_ctypes_abi')
    record = _record('DvzProbe', 4, 4, ('a', 'uint32_t', 0, 4))
    record['location'] = {'file': 'include/datoviz/probe.h'}
    facts = {'size': 4, 'align': 4, 'fields': {'a': 0}}
    output = json.dumps({'pointer_size': 4 if node else 8, 'records': {'DvzProbe': facts}})
    result = types.SimpleNamespace(stdout=output)
    with (
        mock.patch.object(abi_gen, '_compile_args', return_value=['--host-only']),
        mock.patch.object(abi_gen.subprocess, 'run', return_value=result) as run,
    ):
        abi = abi_gen.generate({'records': [record]}, 'cc', node)
    compile_command, run_command = (call.args[0] for call in run.call_args_list)
    assert abi['pointer_size'] == (4 if node else 8)
    assert abi['records'] == {'DvzProbe': facts}
    assert ('--host-only' in compile_command) == (node is None)
    assert run_command == ([node] if node else []) + [compile_command[-1]]


@requires_api
def test_repository_generation_is_deterministic() -> None:
    assert _repository_text() == _repository_text()


@requires_api
@requires_align
@pytest.mark.skipif(not HOST_ABI.exists(), reason='run `just ctypes-abi` first')
def test_repository_layouts_match_host_c(tmp_path: Path) -> None:
    facts = json.loads(HOST_ABI.read_text(encoding='utf8'))['records']
    _assert_matches(_execute(_repository_text(), tmp_path, wasm32=False), facts)


@requires_api
@requires_align
def test_repository_wasm32_known_layouts(tmp_path: Path) -> None:
    namespace = _execute(_repository_text(), tmp_path, wasm32=True)
    size, offsets = _layout(namespace['DvzAxisTicks'])
    assert (size, offsets['values'], offsets['labels']) == (20, 12, 16)
    size, offsets = _layout(namespace['DvzVisualTransformDesc'])
    assert (size, offsets['label'], offsets['matrix']) == (112, 32, 48)


@requires_api
@requires_align
@pytest.mark.skipif('DVZ_WASM32_ABI' not in os.environ, reason='set DVZ_WASM32_ABI')
def test_repository_layouts_match_wasm32_c(tmp_path: Path) -> None:
    abi = json.loads(Path(os.environ['DVZ_WASM32_ABI']).read_text(encoding='utf8'))
    assert abi['pointer_size'] == 4
    _assert_matches(_execute(_repository_text(), tmp_path, wasm32=True), abi['records'])
