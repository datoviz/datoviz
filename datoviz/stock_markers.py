"""Strict array constructor for immutable native stock marker batches."""

import ctypes
import math

import numpy as np

from . import raw as _raw


def _array(value, dtype, shape, name):
    if type(value) is not np.ndarray:
        raise TypeError(f'{name} must be an exact ndarray')
    if value.dtype != np.dtype(dtype) or value.dtype.metadata is not None or not value.dtype.isnative:
        raise TypeError(f'{name} has an unsupported dtype')
    if value.shape != shape or not value.flags.c_contiguous or not value.flags.aligned:
        raise ValueError(f'{name} must be aligned C-order storage of shape {shape}')
    return value


def _integer(value, maximum, name):
    if type(value) is not int:
        raise TypeError(f'{name} must be a plain int')
    if not 0 <= value <= maximum:
        raise ValueError(f'{name} is out of range')
    return value


def _real(value, name):
    if type(value) not in (int, float):
        raise TypeError(f'{name} must be a plain float or exactly representable int')
    try:
        result = float(value)
    except OverflowError as exc:
        raise ValueError(f'{name} is out of range') from exc
    if not math.isfinite(result) or (type(value) is int and int(result) != value):
        raise ValueError(f'{name} must be finite and exactly representable')
    return result


def stock_marker_v1(scene, positions, source_indices, nominal_sizes_px, source_count, *,
                    profile=_raw.DVZ_STOCK_MARKER_PROFILE_V1_DISC, quarter_turns=0,
                    stroke_width_px=0.0, face_rgba8, edge_rgba8, revision=0,
                    canvas_to_logical_scale=1.0):
    """Copy one complete stock batch and return its native DvzVisual pointer.

    Colors are explicit nullable uint8[N,4] arrays. Lengths and width are source canvas pixels;
    canvas_to_logical_scale converts those units once. Native construction does not attach or
    publish the visual, and rendering support must be qualified independently by each provider.
    Inputs must remain stable during the call. The returned visual owns independent copies.
    """
    if type(profile) is not _raw.DvzStockMarkerProfileCodeV1:
        raise TypeError('profile must be an exact DvzStockMarkerProfileCodeV1 member')
    if type(positions) is not np.ndarray or positions.ndim != 2 or positions.shape[1:] != (2,):
        raise ValueError('positions must have shape (N,2)')
    n = positions.shape[0]
    if not 1 <= n <= 65536:
        raise ValueError('N must be in [1,65536]')
    source_count = _integer(source_count, 2**32-1, 'source_count')
    if not n <= source_count:
        raise ValueError('source_count must cover every submitted row')
    revision = _integer(revision, 2**63-1, 'revision')
    turns = _integer(quarter_turns, 3, 'quarter_turns')
    width = _real(stroke_width_px, 'stroke_width_px')
    scale = _real(canvas_to_logical_scale, 'canvas_to_logical_scale')
    positions = _array(positions, 'float64', (n, 2), 'positions')
    indices = _array(source_indices, 'uint32', (n,), 'source_indices')
    lengths = _array(nominal_sizes_px, 'float64', (n,), 'nominal_sizes_px')
    if not np.isfinite(positions).all() or not np.isfinite(lengths).all() or not (lengths > 0).all():
        raise ValueError('positions must be finite and lengths finite positive')
    if not (indices < source_count).all() or not (indices[1:] > indices[:-1]).all():
        raise ValueError('source indices must be strictly increasing and in range')
    if width < 0 or scale <= 0 or (edge_rgba8 is None) != (width == 0):
        raise ValueError('width, scale or nullable edge combination is invalid')
    plus = profile is _raw.DVZ_STOCK_MARKER_PROFILE_V1_OPEN_PLUS
    if (plus and (face_rgba8 is not None or edge_rgba8 is None)) or (not plus and face_rgba8 is None):
        raise ValueError('paint channels do not match the profile')
    if int(profile) <= 2 and turns:
        raise ValueError('only triangle profiles rotate')
    face = None if face_rgba8 is None else _array(face_rgba8, 'uint8', (n,4), 'face_rgba8')
    edge = None if edge_rgba8 is None else _array(edge_rgba8, 'uint8', (n,4), 'edge_rgba8')
    required = ('dvz_stock_marker_desc_v1', 'dvz_stock_marker_validate_v1', 'dvz_stock_marker_v1')
    if not all(hasattr(_raw, name) for name in required):
        raise RuntimeError('loaded library has no stock marker V1 API')
    desc = _raw.dvz_stock_marker_desc_v1()
    desc.item_count, desc.source_count, desc.revision = n, source_count, revision
    desc.style.profile, desc.style.quarter_turns = int(profile), turns
    desc.style.stroke_width_px, desc.canvas_to_logical_scale = width, scale
    for name, array, pointer in (
        ('positions', positions, ctypes.POINTER(ctypes.c_double)),
        ('source_indices', indices, ctypes.POINTER(ctypes.c_uint32)),
        ('nominal_sizes_px', lengths, ctypes.POINTER(ctypes.c_double)),
        ('face_rgba8', face, ctypes.POINTER(ctypes.c_uint8)),
        ('edge_rgba8', edge, ctypes.POINTER(ctypes.c_uint8)),
    ):
        span = getattr(desc, name)
        span.data = pointer() if array is None else array.ctypes.data_as(pointer)
        span.byte_size = 0 if array is None else array.nbytes
    if _raw.dvz_stock_marker_validate_v1(ctypes.byref(desc)) != 0:
        raise ValueError('native stock marker descriptor rejected')
    visual = ctypes.POINTER(_raw.DvzVisual)()
    if _raw.dvz_stock_marker_v1(scene, ctypes.byref(desc), ctypes.byref(visual)) != 0:
        raise RuntimeError('native stock marker construction failed')
    return visual
