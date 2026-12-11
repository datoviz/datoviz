#!/usr/bin/env python3
"""Apply a scene-call packet natively and emit the DRP2 packets the WASM player would emit.

The emission mirrors the WASM bridge exactly (src/wasm/scene_api_packets.c `_wasm_emit_config`,
src/wasm/scene_api_common.c `_wasm_capability_snapshot`, src/wasm/scene_api_calls.c panzoom
binding), so native and WASM-under-Node output can be compared byte for byte. No GPU is used.
Like the browser player, the figure is presented at the recorded SessionInfo logical size and
device scale: the DRP2 target is the logical size times the device scale, and the input router
receives the same resize event as `dvz_wasm_api_resize()`.

Usage: scene_calls_native.py PACKET ARENA OUTDIR [--view PACKET ARENA]...
Writes OUTDIR/drp2_{setup,update,frame}.{packet,arena} and OUTDIR/native.json.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import datoviz.raw as dvz  # noqa: E402
from datoviz import scene_calls as sc  # noqa: E402

KINDS = {1: 'setup', 2: 'update', 3: 'frame'}


def wasm_capability_snapshot():
    """Mirror of `_wasm_capability_snapshot()` (src/wasm/scene_api_common.c)."""
    caps = dvz.DvzCapabilitySnapshot()
    caps.struct_size = ctypes.sizeof(caps)
    caps.max_buffer_size = 256 * 1024 * 1024
    caps.max_texture_dimension_2d = 4096
    caps.max_bind_groups = 4
    caps.max_vertex_buffers = 8
    caps.max_color_attachments = 8
    caps.render_target_format_rgba16float = True
    caps.render_target_format_r16float = True
    caps.supports_render_target_sampling = True
    caps.max_color_sample_count = 16
    caps.max_depth_sample_count = 16
    caps.shader_format_wgsl = True
    caps.shader_format_glsl = False
    caps.supports_readback = True
    caps.min_texture_copy_bytes_per_row_alignment = 4
    caps.max_readback_size = caps.max_buffer_size
    caps.texture_format_r32uint = True
    caps.texture_format_rg32uint = True
    caps.render_target_format_r32uint = True
    caps.render_target_format_rg32uint = True
    caps.query_profile_u32_r32 = True
    caps.query_profile_u64_rg32 = True
    caps.query_profile_u64_2xr32 = True
    return caps


# Arguments the parity probe passes to `_dvz_wasm_api_set_capabilities` (same order).
PAGE_CAPS = (8192, 4, 8, 256 * 1024 * 1024, 256, 4, 1, 8, 1)


def apply_page_capabilities(caps, args=PAGE_CAPS):
    """Mirror of `dvz_wasm_api_set_capabilities()` (src/wasm/scene_api_packets.c)."""
    (tex2d, bind_groups, vertex_buffers, buffer_size, copy_align, samples, blending, attachments,
     float_targets) = args
    caps.max_texture_dimension_2d = tex2d
    caps.max_bind_groups = bind_groups
    caps.max_vertex_buffers = vertex_buffers
    caps.max_buffer_size = buffer_size
    caps.max_color_sample_count = samples
    caps.max_depth_sample_count = samples
    caps.min_texture_copy_bytes_per_row_alignment = copy_align
    caps.supports_color_blending = blending != 0
    caps.max_color_attachments = attachments
    caps.render_target_format_rgba16float = float_targets != 0
    caps.render_target_format_r16float = float_targets != 0
    caps.supports_render_target_sampling = float_targets != 0
    return caps


def figure_id(packet):
    """Object id of the first `dvz_figure` record (framing only)."""
    count = struct.unpack_from('<I', packet, 20)[0]
    pos = sc.HEADER_SIZE
    fid = sc._meta.CALLS['dvz_figure']['id']
    for _ in range(count):
        call_id, _, body = struct.unpack_from('<III', packet, pos)
        if call_id == fid:
            return struct.unpack_from('<Q', packet, pos + sc.RECORD_SIZE)[0]
        pos += sc.RECORD_SIZE + ((body + 7) & ~7)
    raise SystemExit('no figure in packet')


def logical_size(packet):
    body = sc.HEADER_SIZE + sc.RECORD_SIZE
    return struct.unpack_from('<QQ', packet, body + 32)


def device_scale(packet):
    """Return the recorded SessionInfo device scale (f32 in the low half of its slot)."""
    body = sc.HEADER_SIZE + sc.RECORD_SIZE
    return struct.unpack_from('<f', packet, body + 48)[0]


def target_size(size, scale):
    """Backing-store size of the recorded presentation (web/wasm/scene_calls.js)."""
    return (int(round(size[0] * scale)), int(round(size[1] * scale)))


def emit_router_resize(router, size, scale):
    """Mirror of `_emit_resize()` (src/wasm/scene_api_common.c) for `dvz_wasm_api_resize()`."""
    fb = target_size(size, scale)
    resize = dvz.DvzInputResizeEvent()
    resize.framebuffer_width = fb[0]
    resize.framebuffer_height = fb[1]
    resize.window_width = int(size[0])
    resize.window_height = int(size[1])
    resize.content_scale_x = scale
    resize.content_scale_y = scale
    dvz.dvz_input_emit_resize(router, ctypes.byref(resize))


def bind_panzoom(scene, session, size, router):
    """Mirror of `_calls_bind_panzoom()` (src/wasm/scene_api_calls.c)."""
    lib = sc._lib()
    panels = []
    for object_id in range(1, lib.dvz_scene_call_session_object_count(session._ptr) + 1):
        t = ctypes.c_uint32()
        ptr = lib.dvz_scene_call_session_object(session._ptr, object_id, ctypes.byref(t))
        if not ptr or t.value != sc._meta.OBJECTS['panel']:
            continue
        panel = ctypes.cast(ptr, ctypes.POINTER(dvz.DvzPanel))
        desc = dvz.dvz_panzoom_desc()
        desc.width = float(size[0])
        desc.height = float(size[1])
        controller = dvz.dvz_panzoom(scene, ctypes.byref(desc))
        assert controller
        assert dvz.dvz_panel_bind_controller(panel, controller, dvz.DVZ_DIM_MASK_XY) == 0
        assert dvz.dvz_panel_connect_input(panel, router) == 0
        panels.append((object_id, panel))
    return panels


def emit(figure, size, scale=1.0):
    cfg = dvz.dvz_frame_plan_emit_config()
    cfg.shader_format = dvz.DVZ_SCENE_SHADER_FORMAT_WGSL
    cfg.color_pipeline = dvz.dvz_figure_color_pipeline(figure)
    cfg.external_color_target = True
    cfg.color_target_id = 0
    cfg.color_target_format = dvz.DVZ_FORMAT_R8G8B8A8_UNORM
    cfg.target_width, cfg.target_height = target_size(size, scale)
    cfg.device_scale_x = scale
    cfg.device_scale_y = scale
    caps = apply_page_capabilities(wasm_capability_snapshot())
    report = dvz.DvzDiagnosticReport()
    dvz.dvz_diagnostic_report_init(ctypes.byref(report))
    artifact = dvz.dvz_figure_emit_frame(
        figure, ctypes.byref(caps), ctypes.byref(report), ctypes.byref(cfg))
    messages = [dvz.dvz_diagnostic_report_get(ctypes.byref(report), i)
                for i in range(dvz.dvz_diagnostic_report_count(ctypes.byref(report)))]
    if not artifact:
        raise SystemExit(f'native emission failed: {messages}')
    out = {}
    for kind, name in KINDS.items():
        p, ps, a, as_ = ctypes.c_void_p(), ctypes.c_uint64(), ctypes.c_void_p(), ctypes.c_uint64()
        ok = dvz.dvz_scene_frame_artifact_get_packet(
            artifact, kind, ctypes.cast(ctypes.byref(p), ctypes.POINTER(ctypes.c_void_p)),
            ctypes.byref(ps), ctypes.cast(ctypes.byref(a), ctypes.POINTER(ctypes.c_void_p)),
            ctypes.byref(as_))
        packet = ctypes.string_at(p.value, ps.value) if ok and p.value else b''
        arena = ctypes.string_at(a.value, as_.value) if ok and a.value else b''
        out[name] = (packet, arena)
    dvz.dvz_scene_frame_artifact_destroy(artifact)
    return out


def write(out, packets):
    out.mkdir(parents=True, exist_ok=True)
    summary = {}
    for name, (p, a) in packets.items():
        (out / f'drp2_{name}.packet').write_bytes(p)
        (out / f'drp2_{name}.arena').write_bytes(a)
        summary[name] = {
            'packet_bytes': len(p), 'arena_bytes': len(a),
            'packet_sha256': hashlib.sha256(p).hexdigest(),
            'arena_sha256': hashlib.sha256(a).hexdigest()}
    return summary


def domains(panels):
    """Stored and visible domains per panel, as exact float64 hex strings."""
    out = {}
    for object_id, panel in panels:
        visible = []
        for dim in (dvz.DVZ_DIM_X, dvz.DVZ_DIM_Y):
            lo, hi = ctypes.c_double(), ctypes.c_double()
            assert dvz.dvz_panel_visible_domain(panel, dim, ctypes.byref(lo), ctypes.byref(hi))
            visible += [lo.value.hex(), hi.value.hex()]
        state = dvz.DvzPanelView2DState()
        state.struct_size = ctypes.sizeof(state)
        assert dvz.dvz_panel_view2d_state(panel, ctypes.byref(state))
        stored = [state.domain_x[0].hex(), state.domain_x[1].hex(),
                  state.domain_y[0].hex(), state.domain_y[1].hex()]
        out[str(object_id)] = {'stored': stored, 'visible': visible}
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('packet', type=Path)
    ap.add_argument('arena', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--view', nargs=2, action='append', default=[], type=Path,
                    metavar=('PACKET', 'ARENA'), help='apply a view packet, then emit again')
    args = ap.parse_args()
    packet = args.packet.read_bytes()
    arena = args.arena.read_bytes()
    args.out.mkdir(parents=True, exist_ok=True)
    size = logical_size(packet)
    scale = device_scale(packet)
    scene = dvz.dvz_scene()
    router = dvz.dvz_input_router()
    session = sc.NativeSession(scene)
    session.apply(packet, arena)
    figure = ctypes.cast(session.figure(figure_id(packet)), ctypes.POINTER(dvz.DvzFigure))
    panels = bind_panzoom(scene, session, size, router)
    emit_router_resize(router, size, scale)
    report = {'logical_size': list(size), 'device_scale': scale,
              'target_size': list(target_size(size, scale)),
              'packets': write(args.out, emit(figure, size, scale)),
              'domains': domains(panels), 'steps': []}
    for index, (vp, va) in enumerate(args.view):
        session.apply(vp.read_bytes(), va.read_bytes())
        report['steps'].append({
            'kind': 'view', 'packets': write(args.out / f'step{index}', emit(figure, size, scale)),
            'domains': domains(panels)})
    (args.out / 'native.json').write_text(json.dumps(report, indent=1) + '\n')
    print(json.dumps(report, indent=1))
    session.destroy()


if __name__ == '__main__':
    main()
