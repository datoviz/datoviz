"""Tests for the Python facade over a library that exports only part of the C API."""

from __future__ import annotations

import ctypes
import importlib
import importlib.util
import json
import sys
from collections.abc import Callable, Iterator
from pathlib import Path
from types import ModuleType
from typing import Any

import pytest


ROOT_DIR = Path(__file__).resolve().parents[1]
BINDINGS_DIR = ROOT_DIR / 'tools' / 'bindings'
API_PATH = ROOT_DIR / 'build' / 'bindings' / 'datoviz_api.json'
PACKAGE_FILES = ('__init__.py', 'raw.py', 'run.py')
DESKTOP_PREFIXES = ('dvz_app', 'dvz_canvas', 'dvz_gui', 'dvz_view', 'dvz_window')

Loader = Callable[..., ModuleType]


def _load_tool(name: str) -> Any:
    spec = importlib.util.spec_from_file_location(f'_partial_{name}', BINDINGS_DIR / f'{name}.py')
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


@pytest.fixture(scope='module')
def api() -> dict[str, Any]:
    if not API_PATH.exists():
        pytest.skip('API JSON has not been extracted')
    loaded: dict[str, Any] = json.loads(API_PATH.read_text(encoding='utf8'))
    return loaded


@pytest.fixture(scope='module')
def facade_source(api: dict[str, Any]) -> str:
    generator = _load_tool('generate_array_facade')
    source: str = generator.generate(api, generator._load_policy(generator.DEFAULT_POLICY))
    return source


@pytest.fixture()
def load(
    api: dict[str, Any], facade_source: str, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> Iterator[Loader]:
    """Import the package over a stub `_ctypes` in which chosen functions are missing."""
    package = tmp_path / 'partial_datoviz'
    package.mkdir()
    for name in PACKAGE_FILES:
        (package / name).write_bytes((ROOT_DIR / 'datoviz' / name).read_bytes())
    (package / '_array_facade.py').write_text(facade_source, encoding='utf8')
    monkeypatch.syspath_prepend(str(tmp_path))
    names = [item['name'] for item in api['functions'] if item['name'].startswith('dvz_')]

    def _load(
        missing: Callable[[str], bool], unsupported: dict[str, str] | None = None
    ) -> ModuleType:
        unsupported = unsupported or {}
        stub = ModuleType('partial_datoviz._ctypes')
        absent = [name for name in names if missing(name)]
        for name in names:
            if name not in absent and name not in unsupported:
                setattr(stub, name, _raw_function(name))
        setattr(stub, 'DvzColor', type('DvzColor', (ctypes.Structure,), {}))
        setattr(stub, '__all__', [name for name in vars(stub) if name.startswith(('dvz_', 'Dvz'))])
        setattr(stub, '_MISSING_FUNCTIONS', absent)
        setattr(stub, '_UNSUPPORTED_FUNCTIONS', unsupported)
        monkeypatch.setitem(sys.modules, 'partial_datoviz._ctypes', stub)
        module = importlib.import_module('partial_datoviz')
        setattr(module, '_ctypes', stub)
        return module

    yield _load
    for name in [name for name in sys.modules if name.split('.')[0] == 'partial_datoviz']:
        del sys.modules[name]


def _raw_function(name: str) -> Any:
    def function(*args: object) -> int:
        return 0

    function.__doc__ = f'raw {name}'
    setattr(function, 'argtypes', [ctypes.c_void_p])
    setattr(function, 'restype', ctypes.c_int)
    return function


def test_full_library_keeps_every_adapter_and_its_metadata(load: Loader) -> None:
    dvz = load(lambda name: False)
    facade = importlib.import_module('partial_datoviz._array_facade')
    raw = importlib.import_module('partial_datoviz.raw')

    for name in facade._ARRAY_FACADE_FUNCTIONS:
        wrapper, function = getattr(dvz, name), getattr(raw, name)
        assert wrapper is not function
        for attribute in ('__doc__', 'argtypes', 'restype'):
            assert getattr(wrapper, attribute) is getattr(function, attribute)
    assert all(hasattr(dvz, name) for name in facade._HELPER_REQUIREMENTS)
    raw_names = {name for name in dir(raw) if name.startswith(('dvz_', 'Dvz', 'DVZ_'))}
    assert set(facade.__all__) == raw_names | set(facade._HELPER_REQUIREMENTS)


def test_scene_only_library_hides_desktop_functions(load: Loader) -> None:
    dvz = load(lambda name: name.startswith(DESKTOP_PREFIXES))
    raw = importlib.import_module('partial_datoviz.raw')

    absent = ['dvz_app', 'dvz_gui_table', 'dvz_view_window', 'dvz_view_capture_rgba']
    for module in (dvz, raw):
        assert not any(hasattr(module, name) for name in absent)
        assert not set(absent) & set(dir(module))
    for name in ('dvz_scene', 'dvz_visual_set_data', 'dvz_sampled_field_from_array', 'DvzColor'):
        assert hasattr(dvz, name)
        assert name in dir(dvz)
    assert dvz.dvz_visual_set_data is not raw.dvz_visual_set_data


def test_missing_functions_report_the_reason(load: Loader) -> None:
    dvz = load(
        lambda name: name.startswith(DESKTOP_PREFIXES),
        {'dvz_visual_set_data_many': 'requires an unavailable layout'},
    )
    raw = importlib.import_module('partial_datoviz.raw')

    for module in (dvz, raw):
        for name in ('dvz_app', 'dvz_view_window'):
            with pytest.raises(AttributeError, match=f'{name} is unavailable.*does not export it'):
                getattr(module, name)
        with pytest.raises(AttributeError, match='requires an unavailable layout'):
            module.dvz_visual_set_data_many
        with pytest.raises(AttributeError, match="has no attribute 'dvz_typo'") as error:
            module.dvz_typo
        assert 'does not export it' not in str(error.value)
    with pytest.raises(AttributeError, match='lacks dvz_canvas_capture_rgba_into'):
        dvz.dvz_view_capture_rgba
    with pytest.raises(AttributeError, match='dvz_app is unavailable'):
        dvz.capture(None, None)


def test_any_single_missing_adapter_leaves_the_others_available(load: Loader) -> None:
    dvz = load(lambda name: name == 'dvz_axis_set_ticks')
    facade = importlib.import_module('partial_datoviz._array_facade')

    available = {name for name in facade._ARRAY_FACADE_FUNCTIONS if hasattr(dvz, name)}
    assert available == set(facade._ARRAY_FACADE_FUNCTIONS) - {'dvz_axis_set_ticks'}


def test_validator_rejects_import_time_raw_access(
    facade_source: str, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.syspath_prepend(str(BINDINGS_DIR))
    validator = _load_tool('validate_array_facade')

    assert validator._eager_raw_functions(facade_source) == []
    assert validator._eager_raw_functions('x = _raw.dvz_app.argtypes\n') == ['dvz_app']
