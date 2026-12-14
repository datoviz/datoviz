"""Strict native stock marker array boundary and loaded-library behavior."""

import ctypes
from enum import IntEnum

import numpy as np
import pytest

import datoviz as dvz
from datoviz import raw


def arrays():
    return dict(positions=np.array([[0.0, 0.0]], dtype='float64'),
                source_indices=np.array([0], dtype='uint32'),
                nominal_sizes_px=np.array([20.0], dtype='float64'), source_count=1,
                face_rgba8=np.array([[0, 0, 255, 128]], dtype='uint8'), edge_rgba8=None)


@pytest.mark.parametrize('profile', list(raw.DvzStockMarkerProfileCodeV1))
def test_loaded_constructor_copies_profile(profile):
    scene = raw.dvz_scene()
    try:
        args = arrays()
        args['profile'] = profile
        args['edge_rgba8'] = np.array([[255, 0, 0, 128]], dtype='uint8')
        args['stroke_width_px'] = 1.0
        if int(profile) == 2:
            args['face_rgba8'] = None
        visual = dvz.stock_marker_v1(scene, **args)
        assert visual
        assert raw.dvz_visual_family(visual) == raw.DVZ_SCENE_VISUAL_FAMILY_STOCK_MARKER
        view = raw.DvzVisualDataView()
        assert raw.dvz_visual_data(visual, b'color', ctypes.byref(view)) == 0
        retained = ctypes.cast(view.data, ctypes.POINTER(ctypes.c_uint8))
        if args['face_rgba8'] is not None:
            args['face_rgba8'][:] = 0
            assert tuple(retained[i] for i in range(4)) == (0, 0, 255, 128)
        else:
            assert tuple(retained[i] for i in range(4)) == (0, 0, 0, 0)
    finally:
        raw.dvz_scene_destroy(scene)


@pytest.mark.parametrize('foreign', [True, 1, raw.DVZ_MARKER_SHAPE_SQUARE,
                                      IntEnum('Foreign', {'DISC': 1}).DISC])
def test_foreign_profile_refused_before_cast(foreign):
    with pytest.raises(TypeError):
        dvz.stock_marker_v1(None, profile=foreign, **arrays())


def test_hostile_array_and_non_native_storage_are_refused():
    class Hostile(np.ndarray):
        def __array__(self, *args, **kwargs):
            raise AssertionError('must never coerce a hostile array')
    args = arrays()
    args['positions'] = args['positions'].view(Hostile)
    with pytest.raises((TypeError, ValueError)):
        dvz.stock_marker_v1(None, **args)
    args = arrays()
    args['positions'] = args['positions'].astype('>f8')
    with pytest.raises(TypeError):
        dvz.stock_marker_v1(None, **args)
    args = arrays()
    args['positions'] = args['positions'].view(np.dtype('float64', metadata={}))
    with pytest.raises(TypeError):
        dvz.stock_marker_v1(None, **args)
    args = arrays()
    args['source_indices'] = np.array([0], dtype='uint64')
    with pytest.raises(TypeError):
        dvz.stock_marker_v1(None, **args)


@pytest.mark.parametrize('key,value', [('source_count', True), ('revision', 2**63),
                                      ('quarter_turns', True), ('stroke_width_px', np.float64(1)),
                                      ('canvas_to_logical_scale', 2**53+1)])
def test_scalar_boundaries(key, value):
    args = arrays()
    args[key] = value
    with pytest.raises((TypeError, ValueError)):
        dvz.stock_marker_v1(None, **args)


def test_old_library_refusal(monkeypatch):
    monkeypatch.delattr(raw, 'dvz_stock_marker_v1')
    with pytest.raises(RuntimeError, match='loaded library'):
        dvz.stock_marker_v1(None, **arrays())


def test_native_failure_raises_without_returning_a_handle():
    with pytest.raises(RuntimeError, match='construction failed'):
        dvz.stock_marker_v1(None, **arrays())


def test_raw_null_descriptor_clears_valid_output():
    scene = raw.dvz_scene()
    try:
        sentinel = ctypes.cast(ctypes.c_void_p(0x1234), ctypes.POINTER(raw.DvzVisual))
        assert raw.dvz_stock_marker_v1(scene, None, ctypes.byref(sentinel)) != 0
        assert not sentinel
    finally:
        raw.dvz_scene_destroy(scene)
