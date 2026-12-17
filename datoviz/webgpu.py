"""
Experimental scene-only presentation through the browser DRP2 runtime.

The external host owns the canvas, scheduling and GPU device. Call emit_frame on
the figure's owning thread. Execute the returned packet sets in order, even
when several input events arrive before the next presentation.
"""

import ctypes as ct
import math

from . import raw as dvz


def _snapshot(limits):
    """Translate the browser runtimeCapabilities record into the C snapshot."""
    caps = dvz.dvz_capability_snapshot()
    if 'wgsl' not in limits['supported_shader_formats']:
        raise ValueError('WebGPU presentation requires WGSL')
    if not {'rgba16float', 'r16float'}.issubset(limits['supported_texture_formats']):
        raise ValueError('WebGPU presentation requires floating point render targets')
    for key in (
        'max_buffer_size',
        'max_texture_dimension_2d',
        'max_bind_groups',
        'max_vertex_buffers',
        'max_color_attachments',
        'min_texture_copy_bytes_per_row_alignment',
    ):
        value = limits[key]
        if (
            not isinstance(value, int)
            or value <= 0
            or value >= 1 << (64 if key == 'max_buffer_size' else 32)
        ):
            raise ValueError(f'Invalid WebGPU limit {key}')
        setattr(caps, key, value)
    samples = max(limits['supported_sample_counts'])
    if samples not in (1, 4):
        raise ValueError('Unsupported WebGPU sample count')
    caps.shader_format_wgsl = True
    caps.shader_format_glsl = False
    caps.max_color_sample_count = caps.max_depth_sample_count = samples
    caps.supports_color_blending = bool(limits['supports_color_blending'])
    caps.render_target_format_rgba16float = True
    caps.render_target_format_r16float = True
    caps.supports_render_target_sampling = True
    return caps


def _span(artifact, kind):
    packet, arena = ct.c_void_p(), ct.c_void_p()
    size, payload = ct.c_uint64(), ct.c_uint64()
    if not dvz.dvz_scene_frame_artifact_get_packet(
        artifact, kind, ct.byref(packet), ct.byref(size), ct.byref(arena), ct.byref(payload)
    ):
        raise RuntimeError(f'Missing DRP2 span {kind}')
    return {
        'packet': ct.string_at(packet, size.value) if size.value else b'',
        'arena': ct.string_at(arena, payload.value) if payload.value else b'',
    }


def emit_frame(figure, capabilities, *, pixel_ratio=1.0):
    """
    Copy a retained figure's immutable DRP2 frame into Python-owned buffers.

    Pass the output of web/drp2/context.js runtimeCapabilities. The host must
    use the returned physical dimensions and an rgba16float presentation target.
    Starting a new figure requires resetting the JavaScript runtime.
    """
    if not figure or not math.isfinite(pixel_ratio) or pixel_ratio <= 0:
        raise ValueError('A live figure and positive finite pixel ratio are required')
    caps = _snapshot(capabilities)
    width, height = ct.c_uint32(), ct.c_uint32()
    dvz.dvz_figure_size(figure, ct.byref(width), ct.byref(height))
    w, h = width.value, height.value
    fw, fh = round(w * pixel_ratio), round(h * pixel_ratio)
    if min(w, h, fw, fh) < 1 or max(fw, fh) > caps.max_texture_dimension_2d:
        raise ValueError('Figure dimensions outside the WebGPU device limits')

    cfg = dvz.dvz_frame_plan_emit_config()
    cfg.shader_format = dvz.DVZ_SCENE_SHADER_FORMAT_WGSL
    cfg.color_pipeline = dvz.dvz_figure_color_pipeline(figure)
    cfg.external_color_target = True
    cfg.color_target_id = 0
    cfg.color_target_format = dvz.DVZ_FORMAT_R16G16B16A16_SFLOAT
    cfg.target_width, cfg.target_height = fw, fh
    # Rounding the framebuffer to whole pixels must not distort the logical scale.
    cfg.device_scale_x = cfg.device_scale_y = pixel_ratio
    artifact = dvz.dvz_figure_emit_frame(figure, ct.byref(caps), None, ct.byref(cfg))
    if not artifact:
        raise RuntimeError('Datoviz could not emit the WebGPU frame')
    try:
        if dvz.dvz_scene_frame_artifact_status(artifact) != dvz.DVZ_SCENE_FRAME_ARTIFACT_STATUS_OK:
            raise RuntimeError('Datoviz failed encoding DRP2 packets')
        version = dvz.dvz_scene_frame_artifact_resource_version(artifact)
        index = dvz.dvz_scene_frame_artifact_frame_index(artifact)
        packets = {
            'setup': _span(artifact, dvz.DVZ_DRP2_PACKET_SETUP),
            'update': _span(artifact, dvz.DVZ_DRP2_PACKET_UPDATE),
            'frame': _span(artifact, dvz.DVZ_DRP2_PACKET_FRAME),
            'source': 'wasm_frame_artifact',
            'resource_version': version,
            'frame_index': index,
            'artifact_resource_version': version,
            'artifact_frame_index': index,
            'artifact_spans_copied': True,
        }
    finally:
        dvz.dvz_scene_frame_artifact_destroy(artifact)
    packets['artifact_released'] = True
    return {'width': fw, 'height': fh, 'packets': packets}
