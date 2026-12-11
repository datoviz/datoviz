"""Scene-call recorder and codec tests (browser scene-call transport, stage 1).

The recorder runs allow-listed calls natively and records them; the C session re-encodes or
applies the packets. These tests need the native library but no GPU.
"""

from __future__ import annotations

import ctypes
import struct
from pathlib import Path

import numpy as np
import pytest

ROOT_DIR = Path(__file__).resolve().parents[1]

pytestmark = pytest.mark.skipif(
    not (ROOT_DIR / 'datoviz' / '_scene_calls.py').exists(),
    reason='scene-call metadata has not been generated',
)

from datoviz import scene_calls as sc  # noqa: E402
import datoviz.raw as raw  # noqa: E402


def _record_full_scene(rec):
    """Record a 2D figure touching every stage-1 family through the facade."""
    d = rec
    scene = d.dvz_scene()
    figure = d.dvz_figure(scene, 320, 240, 0)
    d.dvz_figure_set_color_pipeline(figure, raw.DVZ_COLOR_PIPELINE_LINEAR_SRGB)
    desc = d.dvz_panel_desc()
    desc.width = 1.0
    desc.height = 1.0
    panel = d.dvz_panel(figure, ctypes.byref(desc))
    d.dvz_panel_set_background_color(panel, raw.DvzColor(255, 255, 255, 255))
    view = d.dvz_panel_view2d_desc()
    d.dvz_panel_set_view2d(panel, ctypes.byref(view))
    scale = d.dvz_axis_scale_desc()
    scale.kind = raw.DVZ_AXIS_SCALE_LOG
    scale.base = 10.0
    d.dvz_panel_set_scale(panel, raw.DVZ_DIM_X, ctypes.byref(scale))
    d.dvz_panel_set_domain(panel, raw.DVZ_DIM_X, 0.1, 1000.0)
    d.dvz_panel_set_domain(panel, raw.DVZ_DIM_Y, -1.0, 1.0)
    for dim in (raw.DVZ_DIM_X, raw.DVZ_DIM_Y):
        axis = d.dvz_panel_axis(panel, dim)
        d.dvz_axis_set_label(axis, 'x — axis'.encode() if dim == raw.DVZ_DIM_X else b'y')
        d.dvz_axis_set_grid(axis, True)
        policy = d.dvz_axis_tick_policy()
        d.dvz_axis_set_tick_policy(axis, ctypes.byref(policy))
    title_desc = d.dvz_panel_title_desc()
    title_desc.text = b'Scene calls'
    d.dvz_panel_title(panel, ctypes.byref(title_desc))

    font_desc = raw.DvzFontDesc()
    font_desc.struct_size = ctypes.sizeof(font_desc)
    font_desc.family = b'Source Sans 3'
    font_desc.style = b'Regular'
    font = d.dvz_font(scene, ctypes.byref(font_desc))
    text = d.dvz_text(panel, 0)
    style = d.dvz_text_style()
    style.font = font
    style.size_px = 14.0
    d.dvz_text_set_style(text, ctypes.byref(style))
    d.dvz_text_set_string(text, b'peak')
    placement = d.dvz_text_placement()
    placement.position[0] = 10.0
    d.dvz_text_set_placement(text, ctypes.byref(placement))

    rng = np.random.default_rng(1)
    pos = rng.uniform(-1, 1, (20, 3)).astype(np.float32)
    pos[:, 0] = np.abs(pos[:, 0]) * 100 + 1
    for ctor in (d.dvz_point, d.dvz_marker, d.dvz_segment, d.dvz_path):
        visual = ctor(scene, 0)
        if ctor is d.dvz_segment:
            d.dvz_visual_set_data(visual, 'position_start', pos[:10])
            d.dvz_visual_set_data(visual, 'position_end', pos[10:])
            d.dvz_segment_set_caps(visual, raw.DVZ_SEGMENT_CAP_ROUND, raw.DVZ_SEGMENT_CAP_ROUND)
        else:
            d.dvz_visual_set_data(visual, 'position', pos)
        if ctor is d.dvz_path:
            lengths = (ctypes.c_uint32 * 2)(12, 8)
            d.dvz_path_set_subpaths(visual, 2, lengths)
            d.dvz_path_set_join(visual, raw.DVZ_PATH_JOIN_ROUND, 4.0)
        if ctor is d.dvz_marker:
            mstyle = d.dvz_marker_style()
            d.dvz_marker_set_style(visual, ctypes.byref(mstyle))
        d.dvz_visual_set_alpha_mode(visual, raw.DVZ_ALPHA_BLENDED)
        d.dvz_panel_add_visual(panel, visual, None)
    return scene, figure, panel


def test_recorder_roundtrip_reencodes_identically():
    with sc.Recorder() as rec:
        _record_full_scene(rec)
    packet, arena = rec.build_packet()
    assert packet[:8] == sc.MAGIC
    assert struct.unpack_from('<H', packet, 14)[0] == sc.PACKET_BUILD
    names = {r.name for r in rec.records}
    assert {'dvz_font', 'dvz_text_set_style', 'dvz_path_set_subpaths', 'dvz_panel_set_scale',
            'dvz_visual_set_data', 'dvz_panel_title'} <= names
    out_packet, out_arena = sc.reencode(packet, arena)
    assert out_packet == packet
    assert out_arena == arena


def test_native_apply_and_view_roundtrip():
    with sc.Recorder() as rec:
        _record_full_scene(rec)
    packet, arena = rec.build_packet()
    scene = raw.dvz_scene()
    with sc.NativeSession(scene) as session:
        session.apply(packet, arena)
        assert session.figure(2)
        panel_id = next(i for i, t, _, _ in rec.objects if t == 'panel')
        view_packet, view_arena = sc.encode_view_packet(
            [(panel_id, raw.DVZ_DIM_Y, -0.5, 0.25)], session.epoch, 1)
        session.apply(view_packet, view_arena)
        assert sc.decode_view_packet(view_packet) == [(panel_id, raw.DVZ_DIM_Y, -0.5, 0.25)]
        panel = ctypes.cast(
            session._lib.dvz_scene_call_session_object(session._ptr, panel_id, None),
            ctypes.POINTER(raw.DvzPanel))
        state = raw.DvzPanelView2DState()
        state.struct_size = ctypes.sizeof(state)
        assert raw.dvz_panel_view2d_state(panel, ctypes.byref(state))
        assert (state.domain_y[0], state.domain_y[1]) == (-0.5, 0.25)
        # The same sequence again is stale.
        with pytest.raises(sc.SceneCallError, match='stale'):
            session.apply(view_packet, view_arena)
    raw.dvz_scene_destroy(scene)


def test_recorder_view_packets_apply_to_the_recorded_scene():
    with sc.Recorder() as rec:
        scene, _, panel = _record_full_scene(rec)
    packet, _ = rec.build_packet()
    session = rec.native_session(scene)
    panel_id = rec.object_id(panel)
    view_packet, view_arena = sc.encode_view_packet(
        [(panel_id, raw.DVZ_DIM_Y, -2.0, 3.0)], 1, 1)
    session.apply(view_packet, view_arena)
    state = raw.DvzPanelView2DState()
    state.struct_size = ctypes.sizeof(state)
    assert raw.dvz_panel_view2d_state(panel, ctypes.byref(state))
    assert (state.domain_y[0], state.domain_y[1]) == (-2.0, 3.0)
    session.destroy()
    del packet


def test_recorder_refuses_host_and_unlisted_calls():
    rec = sc.Recorder()
    assert hasattr(rec, 'dvz_app')
    with pytest.raises(sc.SceneCallUnsupported, match='host functions'):
        rec.dvz_app(None)
    with pytest.raises(sc.SceneCallUnsupported, match='allow-list'):
        rec.dvz_mesh(None, 0)
    # Struct constructors pass through.
    assert rec.dvz_panel_desc().width > 0


def test_recorder_refuses_font_paths_and_non_finite_values():
    rec = sc.Recorder()
    scene = rec.dvz_scene()
    font_desc = raw.DvzFontDesc()
    font_desc.struct_size = ctypes.sizeof(font_desc)
    font_desc.path = b'/nonexistent/font.ttf'
    with pytest.raises(sc.SceneCallError):
        rec.dvz_font(scene, ctypes.byref(font_desc))
    # Recording stops after an encoding error instead of producing a partial packet.
    with pytest.raises(sc.SceneCallError, match='recording'):
        rec.build_packet()
    # Calls the native API refuses are not recorded (NaN domain).
    rec2 = sc.Recorder()
    scene2 = rec2.dvz_scene()
    figure = rec2.dvz_figure(scene2, 100, 100, 0)
    desc = rec2.dvz_panel_desc()
    panel = rec2.dvz_panel(figure, ctypes.byref(desc))
    count = len(rec2.records)
    assert rec2.dvz_panel_set_domain(panel, raw.DVZ_DIM_X, 0.0, float('nan')) != 0
    assert len(rec2.records) == count
    # The encoder refuses non-finite values itself.
    with pytest.raises(sc.SceneCallError, match='NaN'):
        sc.encode_view_packet([(3, raw.DVZ_DIM_X, 0.0, float('inf'))], 1, 1)


def test_reencode_rejects_mutated_packets():
    with sc.Recorder() as rec:
        _record_full_scene(rec)
    packet, arena = rec.build_packet()
    bad = bytearray(packet)
    bad[0] ^= 0xFF
    with pytest.raises(sc.SceneCallError, match='magic'):
        sc.reencode(bytes(bad), arena)
    with pytest.raises(sc.SceneCallError):
        sc.reencode(packet[:-8], arena)


def test_schema_digest_matches_native():
    assert sc.native_schema_digest() == sc._meta.SCHEMA_DIGEST
    assert sc.native_groups() == sum(1 << b for b in sc._meta.GROUPS.values())


def test_same_packet_emits_identical_drp2_bytes_across_scenes():
    """One build packet applied to several fresh scenes in one process emits identical DRP2 bytes.

    Struct padding copied from caller stacks used to leak into CreateBindGroup records, so the
    second scene in a process differed from the first (GPU-free: emission only).
    """
    import sys

    sys.path.insert(0, str(ROOT_DIR / 'tools'))
    from scene_calls_native import emit, figure_id, logical_size

    with sc.Recorder() as rec:
        scene = rec.dvz_scene()
        figure = rec.dvz_figure(scene, 160, 120, 0)
        desc = rec.dvz_panel_desc()
        desc.width = 1.0
        desc.height = 1.0
        panel = rec.dvz_panel(figure, ctypes.byref(desc))
        rec.dvz_panel_set_domain(panel, raw.DVZ_DIM_X, 0.0, 10.0)
        rec.dvz_panel_set_domain(panel, raw.DVZ_DIM_Y, 0.0, 10.0)
        for dim in (raw.DVZ_DIM_X, raw.DVZ_DIM_Y):
            rec.dvz_axis_set_label(rec.dvz_panel_axis(panel, dim), b'axis')
        points = rec.dvz_point(scene, 0)
        xs = np.array([1, 4, 9], dtype=np.float32)
        rec.dvz_visual_set_data(points, 'position', np.c_[xs, xs, np.zeros(3, np.float32)])
        rec.dvz_visual_set_data(points, 'color', np.tile(np.uint8([0, 255, 0, 255]), (3, 1)))
        rec.dvz_visual_set_data(points, 'diameter_px', np.full(3, 7.0, np.float32))
        rec.dvz_panel_add_visual(panel, points, None)
    packet, arena = rec.build_packet()
    outputs = []
    for _ in range(3):
        scene = raw.dvz_scene()
        with sc.NativeSession(scene) as session:
            session.apply(packet, arena)
            figure = ctypes.cast(session.figure(figure_id(packet)), ctypes.POINTER(raw.DvzFigure))
            outputs.append(emit(figure, logical_size(packet)))
        raw.dvz_scene_destroy(scene)
    assert outputs[0]['setup'][0]
    assert outputs[1] == outputs[0]
    assert outputs[2] == outputs[0]
