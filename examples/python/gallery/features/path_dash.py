#!/usr/bin/env python3
"""Dashed data lines and dashed grid lines, dashed on the GPU in screen pixels."""

from __future__ import annotations

import ctypes

import numpy as np

import datoviz as dvz

from examples.python.gallery import common as ex


COUNT = 512
TAU = 2.0 * np.pi


def _dash(on: float, off: float, cap=dvz.DVZ_SEGMENT_CAP_BUTT):
    dash = dvz.dvz_stroke_dash()
    dash.count = 2
    dash.pattern_px[0] = on
    dash.pattern_px[1] = off
    dash.cap = cap
    return dash


def _curve(kind: int):
    t = np.linspace(0.0, 1.0, COUNT, dtype=np.float32)
    x = 10.0 * t
    if kind == 0:
        y = np.exp(-0.12 * x) * 1.6 * np.sin(1.25 * TAU * t)
    elif kind == 1:
        y = 0.9 * np.cos(2.0 * TAU * t) * np.exp(-0.05 * x) - 0.3
    else:
        y = np.full(COUNT, 1.2, dtype=np.float32)
    return np.column_stack([x, y, np.zeros(COUNT)]).astype(np.float32)


def _add_curve(scene, panel, kind: int, color, width: float, dash, cap) -> None:
    path = dvz.dvz_path(scene, 0)
    if not path:
        raise RuntimeError("dvz_path() failed")
    colors = np.tile(np.array([color], dtype=np.uint8), (COUNT, 1))
    widths = np.full(COUNT, width, dtype=np.float32)
    if dvz.dvz_visual_set_data_many(
        path, {"position": _curve(kind), "color": colors, "stroke_width_px": widths}
    ) != 0:
        raise RuntimeError("dvz_visual_set_data_many(path) failed")
    if dvz.dvz_path_set_caps(path, cap, cap) != 0:
        raise RuntimeError("dvz_path_set_caps() failed")
    if dvz.dvz_path_set_join(path, dvz.DVZ_PATH_JOIN_ROUND, 4.0) != 0:
        raise RuntimeError("dvz_path_set_join() failed")
    # Dash lengths are logical pixels on screen, not data units.
    if dvz.dvz_path_set_dash(path, ctypes.byref(dash)) != 0:
        raise RuntimeError("dvz_path_set_dash() failed")
    ex.add_visual(panel, path)


def _configure_axis(axis, label: bytes, vertical: bool) -> None:
    style = dvz.dvz_axis_style()
    style.spine_width = 1.5
    style.major_tick_width = 1.5
    style.minor_tick_width = 1.0
    style.grid_width = 1.0
    style.tick_size_px = 16.0
    style.label_size_px = 20.0
    style.tick_gap_px = 8.0
    style.spine_color[:] = (201, 209, 217, 255)
    style.major_tick_color[:] = (201, 209, 217, 255)
    style.minor_tick_color[:] = (140, 151, 165, 220)
    style.grid_color[:] = (48, 54, 61, 160)
    style.show_grid = True
    # Grid lines use the same GPU dashing as data paths.
    style.grid_dash = _dash(6.0, 4.0)
    if dvz.dvz_axis_set_style(axis, ctypes.byref(style)) != 0:
        raise RuntimeError("dvz_axis_set_style() failed")
    if dvz.dvz_axis_set_label(axis, label) != 0:
        raise RuntimeError("dvz_axis_set_label() failed")


def main() -> None:
    scene, figure, panel = ex.scene_panel()
    dvz.dvz_panel_set_domain(panel, dvz.DVZ_DIM_X, 0.0, 10.0)
    dvz.dvz_panel_set_domain(panel, dvz.DVZ_DIM_Y, -2.0, 2.0)

    # A solid signal, a long-dash signal, and round dots: a zero-length dash draws only its caps.
    solid = dvz.dvz_stroke_dash()
    _add_curve(scene, panel, 0, (76, 201, 240, 255), 4.0, solid, dvz.DVZ_SEGMENT_CAP_ROUND)
    _add_curve(scene, panel, 1, (128, 255, 219, 255), 4.0, _dash(18.0, 10.0), dvz.DVZ_SEGMENT_CAP_BUTT)
    _add_curve(
        scene,
        panel,
        2,
        (255, 183, 3, 255),
        5.0,
        _dash(0.0, 12.0, dvz.DVZ_SEGMENT_CAP_ROUND),
        dvz.DVZ_SEGMENT_CAP_ROUND,
    )

    _configure_axis(dvz.dvz_panel_axis(panel, dvz.DVZ_DIM_X), b"time (s)", False)
    _configure_axis(dvz.dvz_panel_axis(panel, dvz.DVZ_DIM_Y), b"signal", True)

    def configure(view) -> None:
        ex.bind_panzoom(view, scene, panel, dvz.DVZ_DIM_MASK_XY)

    ex.run_with_view(scene, figure, "Path Dash", configure)


if __name__ == "__main__":
    main()
