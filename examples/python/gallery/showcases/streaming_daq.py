#!/usr/bin/env python3
"""64 synthetic channels at 10 kHz, displayed as a one-second circular sweep.

The Python example generates elapsed acquisition blocks on the render thread.
The C version also demonstrates a hardware-style producer thread and queue.
"""

from __future__ import annotations

import ctypes

import numpy as np

import datoviz as dvz
from examples.python.gallery import common as ex


CHANNEL_COUNT = 64
SAMPLE_RATE = 10_000
SAMPLE_COUNT = SAMPLE_RATE
BLOCK_SIZE = 64
DURATION = (SAMPLE_COUNT - 1) / SAMPLE_RATE
ROWS = np.arange(CHANNEL_COUNT - 1, -1, -1, dtype=np.float32)


def _samples(indices):
    """Generate reproducible background, local spikes and synchronous events."""
    time = indices[:, None] / SAMPLE_RATE
    channel = np.arange(CHANNEL_COUNT)
    background = 0.06 * np.sin(2 * np.pi * (17.23 * time + channel / 16))
    noise = 0.055 * np.sin(2 * np.pi * time * (1261.37 + 31.13 * channel))
    # Neighboring channels see the same unit with small propagation delays.
    phase = (time * (7.19 + (channel // 4) % 9) + 0.37 * (channel // 4) + 0.001 * channel) % 1
    spikes = 0.55 * np.exp(-((phase - 0.45) / 0.006) ** 2)
    events = 0.17 * np.exp(-(((time * 3.11) % 1 - 0.2) / 0.015) ** 2)
    return (ROWS + 0.58 * (background + noise + spikes + events)).astype(np.float32)


def _intervals(first, stop, head):
    """Build only the line segments touched by a block, in physical ring order."""
    indices = np.arange(first, stop + 1)
    x = (indices % SAMPLE_COUNT) / SAMPLE_RATE
    y = _samples(indices)
    segments = np.zeros((stop - first, CHANNEL_COUNT, 2, 3), dtype=np.float32)
    segments[:, :, 0, 0] = x[:-1, None]
    segments[:, :, 1, 0] = x[1:, None]
    segments[:, :, 0, 1] = y[:-1]
    segments[:, :, 1, 1] = y[1:]
    # Never join across the right edge or from new data into the previous sweep.
    gap = (indices[1:] % SAMPLE_COUNT == 0) | (indices[1:] == head)
    segments[gap, :, 1] = segments[gap, :, 0]
    return segments.reshape(-1, 3)


def _updates(previous, head):
    if head <= previous:
        return
    # Reconnect the previous seam. A delayed frame needs at most one full ring.
    first = max(previous - 1, head - SAMPLE_COUNT)
    while first < head:
        slot = first % SAMPLE_COUNT
        stop = min(head, first + SAMPLE_COUNT - slot)
        yield 2 * CHANNEL_COUNT * slot, _intervals(first, stop, head)
        first = stop


def _line_visual(scene, panel, positions, colors):
    visual = dvz.dvz_primitive(scene, dvz.DVZ_PRIMITIVE_TOPOLOGY_LINE_LIST, 0)
    if not visual or dvz.dvz_visual_set_data_many(visual, {"position": positions, "color": colors}) != 0:
        raise RuntimeError("line upload failed")
    dvz.dvz_visual_set_alpha_mode(visual, dvz.DVZ_ALPHA_BLENDED)
    dvz.dvz_visual_set_depth_test(visual, False)
    ex.add_visual(panel, visual)
    return visual


def _build_scene():
    scene, figure, panel = ex.scene_panel()
    dvz.dvz_panel_set_background_color(panel, ex.PANEL_BG)
    dvz.dvz_panel_set_domain(panel, dvz.DVZ_DIM_X, 0.0, DURATION)
    dvz.dvz_panel_set_domain(panel, dvz.DVZ_DIM_Y, -0.5, CHANNEL_COUNT - 0.5)
    palette = np.array([[94, 213, 220, 218], [88, 193, 222, 212]], dtype=np.uint8)
    colors = np.tile(np.repeat(palette, CHANNEL_COUNT, axis=0), (SAMPLE_COUNT, 1))
    traces = _line_visual(scene, panel, _intervals(-SAMPLE_COUNT, 0, 0), colors)

    cursor_positions = np.array([[0, -0.5, 0], [0, CHANNEL_COUNT - 0.5, 0]], dtype=np.float32)
    cursor = _line_visual(scene, panel, cursor_positions, np.array([[255, 183, 3, 255]] * 2, np.uint8))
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
    return scene, figure, panel, traces, cursor, cursor_positions


def main() -> None:
    scene, figure, panel, traces, cursor, positions = _build_scene()
    previous = 0

    def configure(view):
        ex.bind_panzoom(view, scene, panel, dvz.DVZ_DIM_MASK_XY)

    def on_frame(_view, _frame_index: int, elapsed: float) -> None:
        nonlocal previous
        head = int(elapsed * SAMPLE_RATE) // BLOCK_SIZE * BLOCK_SIZE
        for offset, block in _updates(previous, head):
            if dvz.dvz_visual_set_data_range(traces, "position", offset, block) != 0:
                raise RuntimeError("trace update failed")
        previous = head
        positions[:, 0] = (elapsed * SAMPLE_RATE % SAMPLE_COUNT) / SAMPLE_RATE
        if dvz.dvz_visual_set_data(cursor, "position", positions) != 0:
            raise RuntimeError("cursor update failed")

    ex.run_with_frame_callback(scene, figure, "Streaming DAQ - 64 channels", on_frame, configure)


if __name__ == "__main__":
    main()
