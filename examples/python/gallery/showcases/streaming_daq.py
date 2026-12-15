#!/usr/bin/env python3
"""64 synthetic channels at 10 kHz, displayed as a one-second circular sweep.

Build the shared C signal model with cmake --build build --target streaming_daq_replay.
Python advances the same acquisition clock on the render thread, without a producer queue.
"""

from __future__ import annotations

import ctypes

import numpy as np

import datoviz as dvz
from examples.python.gallery import common as ex
from examples.python.gallery.daq_replay import Acquisition


CHANNEL_COUNT = 64
SAMPLE_RATE = 10_000
SAMPLE_COUNT = SAMPLE_RATE
FPS = 60.0
DURATION = (SAMPLE_COUNT - 1) / SAMPLE_RATE
ROWS = np.arange(CHANNEL_COUNT - 1, -1, -1, dtype=np.float32)


def _intervals(values, first, stop, head):
    """Match the C trace vertices, including degenerate lines at both seams."""
    indices = np.arange(first, stop + 1) % SAMPLE_COUNT
    x = indices.astype(np.float32) / SAMPLE_RATE
    y = ROWS + np.float32(0.58) * values[indices]
    segments = np.zeros((stop - first, CHANNEL_COUNT, 2, 3), dtype=np.float32)
    segments[:, :, 0, 0] = x[:-1, None]
    segments[:, :, 1, 0] = x[1:, None]
    segments[:, :, 0, 1] = y[:-1]
    segments[:, :, 1, 1] = y[1:]
    gap = (indices[1:] == 0) | (indices[1:] == head % SAMPLE_COUNT)
    segments[gap, :, 1, 0] = segments[gap, :, 0, 0]
    segments[gap, :, :, 1] = ROWS[:, None]
    return segments.reshape(-1, 3)


def _updates(values, previous, head):
    if head <= previous:
        return
    # Reconnect the previous seam. A delayed frame needs at most one full ring.
    first = max(previous - 1, head - SAMPLE_COUNT)
    while first < head:
        slot = first % SAMPLE_COUNT
        stop = min(head, first + SAMPLE_COUNT - slot)
        yield 2 * CHANNEL_COUNT * slot, _intervals(values, first, stop, head)
        first = stop


def _visual(scene, panel, positions, colors, topology=dvz.DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST):
    visual = dvz.dvz_primitive(scene, topology, 0)
    if not visual or dvz.dvz_visual_set_data_many(visual, {"position": positions, "color": colors}) != 0:
        raise RuntimeError("line upload failed")
    dvz.dvz_visual_set_depth_test(visual, False)
    ex.add_visual(panel, visual)
    return visual


def _markers(events):
    # The C model labels stimulus, reward and synchronization pulses as 1, 2 and 3.
    palette = np.array(
        [[0, 0, 0, 0], [132, 224, 210, 130], [255, 179, 71, 150], [255, 103, 129, 145]],
        dtype=np.uint8,
    )
    slots = np.flatnonzero(events)[:16]
    positions = np.zeros((16, 2, 3), dtype=np.float32)
    colors = np.zeros((16, 2, 4), dtype=np.uint8)
    positions[:len(slots), :, 0] = slots[:, None] / SAMPLE_RATE
    positions[:len(slots), :, 1] = [-0.5, CHANNEL_COUNT - 0.5]
    colors[:len(slots)] = palette[events[slots], None, :]
    return {"position": positions.reshape(-1, 3), "color": colors.reshape(-1, 4)}


def _sweep(sample):
    x = (sample % SAMPLE_COUNT) / SAMPLE_RATE
    left, right = max(0, x - 0.012 * DURATION), min(DURATION, x + 0.0035 * DURATION)
    low, high = -0.5, CHANNEL_COUNT - 0.5
    band = np.array([[left, low, 0], [right, low, 0], [left, high, 0], [right, high, 0]], np.float32)
    cursor = np.array([[x, low, 0], [x, high, 0]], np.float32)
    return band, cursor


def _channel_banks(scene, panel):
    # Shade alternate banks of 16 channels, starting with AP000 at the top.
    bands, lines = [], []
    for channel in range(0, CHANNEL_COUNT, 16):
        top = ROWS[channel] + 0.5
        bottom = top - 16
        if channel % 32 == 0:
            bands.extend([
                [0, bottom, 0], [DURATION, bottom, 0], [DURATION, top, 0],
                [0, bottom, 0], [DURATION, top, 0], [0, top, 0],
            ])
        if channel:
            lines.extend([[0, top, 0], [DURATION, top, 0]])
    shade = _visual(
        scene, panel, np.array(bands, np.float32), np.array([[42, 52, 63, 92]] * len(bands), np.uint8),
        dvz.DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    )
    dvz.dvz_visual_set_alpha_mode(shade, dvz.DVZ_ALPHA_BLENDED)
    _visual(scene, panel, np.array(lines, np.float32), np.array([[75, 88, 101, 115]] * len(lines), np.uint8))


def _build_scene(model):
    scene, figure, panel = ex.scene_panel()
    dvz.dvz_panel_set_background_color(panel, ex.PANEL_BG)
    dvz.dvz_panel_set_domain(panel, dvz.DVZ_DIM_X, 0.0, DURATION)
    dvz.dvz_panel_set_domain(panel, dvz.DVZ_DIM_Y, -0.5, CHANNEL_COUNT - 0.5)
    _channel_banks(scene, panel)
    palette = np.array([[94, 213, 220, 218], [88, 193, 222, 212]], dtype=np.uint8)
    colors = np.tile(np.repeat(palette, CHANNEL_COUNT, axis=0), (SAMPLE_COUNT, 1))
    traces = _visual(scene, panel, _intervals(model.values, 0, SAMPLE_COUNT, model.head), colors)
    pulses = _markers(model.events)
    markers = _visual(scene, panel, pulses["position"], pulses["color"])
    dvz.dvz_visual_set_alpha_mode(markers, dvz.DVZ_ALPHA_BLENDED)
    strip, line = _sweep(model.head)
    band = _visual(
        scene, panel, strip, np.tile(np.array([22, 27, 34, 255], np.uint8), (4, 1)),
        dvz.DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
    )
    cursor = _visual(scene, panel, line, np.array([[255, 183, 3, 255]] * 2, np.uint8))
    for dim, label, gap in ((dvz.DVZ_DIM_X, b"acquisition time (s)", 0), (dvz.DVZ_DIM_Y, b"probe channel", 24)):
        axis = dvz.dvz_panel_axis(panel, dim)
        style = ex.showcase_axis_style(label_gap=gap)
        if not axis or dvz.dvz_axis_set_style(axis, ctypes.byref(style)) != 0:
            raise RuntimeError("axis setup failed")
        dvz.dvz_axis_set_grid(axis, True)
        dvz.dvz_axis_set_label(axis, label)
        if dim == dvz.DVZ_DIM_Y:
            channels = [0, 16, 32, 48, 63]
            if dvz.dvz_axis_set_ticks(axis, ROWS[channels], [f"AP{i:03}" for i in channels]) != 0:
                raise RuntimeError("channel ticks failed")
    return scene, figure, panel, traces, markers, band, cursor


def _run(model):
    scene, figure, panel, traces, markers, band, cursor = _build_scene(model)
    fraction = 0.0

    def configure(view):
        ex.bind_panzoom(view, scene, panel, dvz.DVZ_DIM_MASK_XY)

    def on_frame(_view, _frame_index: int, _elapsed: float) -> None:
        # Match the C scenario's fixed 60 Hz simulation, including fractional samples.
        nonlocal fraction
        fraction += SAMPLE_RATE / FPS
        count = int(fraction)
        fraction -= count
        previous = model.head
        model.advance(count)
        for offset, block in _updates(model.values, previous, model.head):
            if dvz.dvz_visual_set_data_range(traces, "position", offset, block) != 0:
                raise RuntimeError("trace update failed")
        if dvz.dvz_visual_set_data_many(markers, _markers(model.events)) != 0:
            raise RuntimeError("event update failed")
        strip, line = _sweep(model.head)
        for visual, positions in ((band, strip), (cursor, line)):
            if dvz.dvz_visual_set_data(visual, "position", positions) != 0:
                raise RuntimeError("cursor update failed")

    ex.run_with_frame_callback(scene, figure, "Streaming DAQ - 64 channels", on_frame, configure)


def main() -> None:
    with Acquisition(CHANNEL_COUNT, SAMPLE_COUNT, SAMPLE_RATE) as model:
        _run(model)


if __name__ == "__main__":
    main()
