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


def _packet_with(rec, name, patch):
    """Rebuild the recorder's build packet after `patch(bytearray)` edits the body of `name`."""
    records = [(rec.session_info(), b'', [])]
    for r in rec.records:
        body = bytearray(r.body)
        if r.name == name:
            patch(body)
        records.append((bytes(body), r.arena, r.offset_slots))
    return sc.encode_packet(sc.PACKET_BUILD, records, 1, 0)


def _apply_refused(packet, arena, match):
    """Apply to a fresh scene; the packet must be refused before any object exists."""
    scene = raw.dvz_scene()
    try:
        with sc.NativeSession(scene) as session:
            with pytest.raises(sc.SceneCallError, match=match):
                session.apply(packet, arena)
            assert session.epoch == 0
            assert session._lib.dvz_scene_call_session_object_count(session._ptr) == 0
    finally:
        raw.dvz_scene_destroy(scene)


def test_flag_masks_are_source_backed_and_enforced():
    masks = sc._meta.FLAG_MASKS
    # Only the two enum-backed flag fields have defined bits; every other flags slot is reserved.
    assert masks['DvzPanelTitleDesc.title_flags'] == (
        raw.DVZ_PANEL_TITLE_HIDDEN | raw.DVZ_PANEL_TITLE_ALIGN_LEFT
        | raw.DVZ_PANEL_TITLE_ALIGN_RIGHT)
    assert masks['DvzTextPlacement.flags'] == raw.DVZ_TEXT_PLACEMENT_FLAGS_NO_PLOT_CLIP
    assert {k for k, v in masks.items() if v} == {
        'DvzPanelTitleDesc.title_flags', 'DvzTextPlacement.flags'}
    assert masks['dvz_figure.flags'] == 0

    # Known bits record; an undefined bit is refused by the recorder.
    rec = sc.Recorder()
    scene = rec.dvz_scene()
    figure = rec.dvz_figure(scene, 100, 100, 0)
    desc = rec.dvz_panel_desc()
    panel = rec.dvz_panel(figure, ctypes.byref(desc))
    title = rec.dvz_panel_title_desc()
    title.text = b'ok'
    title.title_flags = raw.DVZ_PANEL_TITLE_ALIGN_LEFT
    rec.dvz_panel_title(panel, ctypes.byref(title))
    rec.build_packet()
    rec2 = sc.Recorder()
    scene2 = rec2.dvz_scene()
    figure2 = rec2.dvz_figure(scene2, 100, 100, 0)
    panel2 = rec2.dvz_panel(figure2, ctypes.byref(rec2.dvz_panel_desc()))
    title2 = rec2.dvz_panel_title_desc()
    title2.text = b'bad'
    title2.title_flags = 0x8
    # dvz_panel_title() itself refuses undefined title bits, so nothing is recorded.
    count = len(rec2.records)
    assert not rec2.dvz_panel_title(panel2, ctypes.byref(title2))
    assert len(rec2.records) == count
    # dvz_figure() stores its reserved flags without checking them; the recorder refuses them.
    with pytest.raises(sc.SceneCallError, match='unknown flag bits'):
        rec2.dvz_figure(scene2, 10, 10, 1)


def test_invalid_flag_packets_are_refused_before_objects():
    rec = sc.Recorder()
    scene = rec.dvz_scene()
    rec.dvz_figure(scene, 100, 100, 0)
    # dvz_figure body: id, scene, width, height, flags (last slot).
    packet, arena = _packet_with(
        rec, 'dvz_figure', lambda b: struct.pack_into('<Q', b, len(b) - 8, 0x2))
    with pytest.raises(sc.SceneCallError, match=r'dvz_figure\.flags: unknown flag bits 0x2'):
        sc.reencode(packet, arena)
    _apply_refused(packet, arena, 'unknown flag bits')


def test_session_info_carries_the_datoviz_version():
    rec = sc.Recorder()
    rec.dvz_figure(rec.dvz_scene(), 100, 80, 0)
    body = rec.session_info()
    # session_info() returns the record (32-byte prefix + body).
    assert len(body) == 32 + 8 * sc._meta.SESSION_INFO_SLOTS == 32 + 80
    assert sc._meta.SESSION_INFO_FIELDS[-1] == 'datoviz_version'
    version = struct.unpack_from('<Q', body, 32 + 72)[0]
    assert version == sc.engine_version() and version >> 48 == 0
    assert (version >> 32, (version >> 16) & 0xFFFF) == (0, 4)

    def with_session(edit):
        packet, arena = rec.build_packet()
        bad = bytearray(packet)
        # SessionInfo body starts after the header and the first record prefix.
        edit(bad, 56 + 32)
        return bytes(bad), arena

    newer, arena = with_session(
        lambda b, o: struct.pack_into('<Q', b, o + 72, version + (1 << 16)))
    with pytest.raises(sc.SceneCallError, match='newer than this engine'):
        sc.reencode(newer, arena)
    _apply_refused(newer, arena, 'newer than this engine')
    missing, arena = with_session(lambda b, o: struct.pack_into('<Q', b, o + 72, 0))
    _apply_refused(missing, arena, 'version missing')
    zero, arena = with_session(lambda b, o: struct.pack_into('<Q', b, o + 32, 0))
    _apply_refused(zero, arena, 'logical size')
    # Stage 1 accepts the exact schema digest only: the previous reviewed digest is refused.
    old = bytes.fromhex('9c89b3081e349e3ca625f2ca27ccb6f01bcb9e9b5c4435f607a60317f24be3dc')
    stale, arena = with_session(lambda b, o: b.__setitem__(slice(o, o + 32), old))
    _apply_refused(stale, arena, 'schema digest')


def test_struct_arguments_use_typed_ctypes_views():
    arr = (ctypes.c_uint8 * 32)()
    assert sc._address(ctypes.byref(arr)) == ctypes.addressof(arr)
    assert sc._address(ctypes.byref(arr, 8)) == ctypes.addressof(arr) + 8
    desc = raw.DvzPanelDesc()
    view = sc._struct_at(raw.DvzPanelDesc, ctypes.byref(desc), 'x')
    assert ctypes.addressof(view) == ctypes.addressof(desc)
    assert sc._struct_at(raw.DvzPanelDesc, ctypes.pointer(desc), 'x') is not None
    assert sc._struct_at(raw.DvzPanelDesc, None, 'x') is None
    with pytest.raises(sc.SceneCallError, match='expected DvzPanelDesc'):
        sc._struct_at(raw.DvzPanelDesc, raw.DvzPanelTitleDesc(), 'x')
    # The native call's argtypes refuse a byref() of another struct before anything is recorded.
    rec = sc.Recorder()
    figure = rec.dvz_figure(rec.dvz_scene(), 100, 100, 0)
    count = len(rec.records)
    with pytest.raises(ctypes.ArgumentError):
        rec.dvz_panel(figure, ctypes.byref(raw.DvzPanelTitleDesc()))
    assert len(rec.records) == count
