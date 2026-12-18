"""DRP2 frame handoff without a GPU, app or native window."""

import ctypes as ct

import numpy as np
import pytest

from datoviz import raw
from datoviz.webgpu import emit_frame

LIMITS = {
    'supported_shader_formats': ['wgsl'],
    'supported_texture_formats': ['r16float', 'rgba16float'],
    'max_buffer_size': 1 << 27,
    'max_texture_dimension_2d': 8192,
    'max_bind_groups': 4,
    'max_vertex_buffers': 8,
    'max_color_attachments': 4,
    'min_texture_copy_bytes_per_row_alignment': 256,
    'supported_sample_counts': [1, 4],
    'supports_color_blending': True,
}


@pytest.mark.parametrize('w,h,dpr', [(256, 128, 1.5), (641, 483, 1.25)])
def test_detached_packet_sets(w, h, dpr):
    """Copied packets outlive the next frame and the owning scene."""
    scene = raw.dvz_scene()
    try:
        figure = raw.dvz_figure(scene, w, h, 0)
        panel = raw.dvz_panel_full(figure)
        point = raw.dvz_point(scene, 0)
        positions = np.zeros((1, 3), dtype=np.float32)
        colors = np.array([[255, 0, 0, 255]], dtype=np.uint8)
        sizes = np.array([10], dtype=np.float32)
        for key, array in [(b'position', positions), (b'color', colors), (b'diameter_px', sizes)]:
            assert raw.dvz_visual_set_data(point, key, array.ctypes.data, 1) == 0
        assert raw.dvz_panel_add_visual(panel, point, None) == 0
        with pytest.raises(ValueError, match='device limits'):
            emit_frame(figure, LIMITS, pixel_ratio=100)
        with pytest.raises(ValueError, match='WGSL'):
            emit_frame(figure, dict(LIMITS, supported_shader_formats=[]))
        result = emit_frame(figure, LIMITS, pixel_ratio=dpr)
        assert (result['width'], result['height']) == (round(w * dpr), round(h * dpr))
        snapshot = raw.dvz_panel_resolve_frame(panel)
        try:
            info = raw.DvzPanelFrameInfo()
            assert raw.dvz_panel_frame_info(snapshot, ct.byref(info))
            assert info.device_scale_x == info.device_scale_y == dpr
        finally:
            raw.dvz_panel_frame_unref(snapshot)
        first = result['packets']
        positions[0, 0] = 0.5
        assert raw.dvz_visual_set_data(point, b'position', positions.ctypes.data, 1) == 0
        second = emit_frame(figure, LIMITS, pixel_ratio=dpr)['packets']
    finally:
        raw.dvz_scene_destroy(scene)
    assert first['frame_index'] < second['frame_index']
    assert first['setup']['arena'] and second['update']['arena']
    for packets in (first, second):
        assert packets['artifact_released']
        for name in ('setup', 'update', 'frame'):
            assert isinstance(packets[name]['packet'], bytes)
            assert isinstance(packets[name]['arena'], bytes)
        assert packets['frame']['packet'][:4] == b'DVP2'
