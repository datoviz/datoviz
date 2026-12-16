"""Render a transparent framed marker through the real WGSL fragment shader."""

import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from check_polar_shaders import wgsl_variant  # noqa: E402

# A fullscreen triangle samples the same atlas coordinate throughout. A transparent
# red face must leave only the blue outline at a true-distance boundary.
VERTEX = """
@vertex
fn vertex(@builtin(vertex_index) i: u32) -> FragmentInWithPosition {
    let xy = array<vec2f, 3>(vec2f(-1,-1), vec2f(3,-1), vec2f(-1,3));
    return FragmentInWithPosition(vec4f(xy[i], 0, 1), vec4f(1,0,0,0), vec2f(0),
                                  1.0, 0.0, 0u, vec4f(0,0,1,1));
}
"""


def test_transparent_marker_outline():
    """Verify an opaque stroke survives an invisible fill and its interior stays clear."""
    wgpu = pytest.importorskip('wgpu')
    device = wgpu.gpu.request_adapter_sync().request_device_sync()
    source = wgsl_variant('marker_distance.frag.wgsl', False)
    start = source.index('struct FragmentIn {')
    fields = source[source.index('{', start) + 1 : source.index('}', start)]
    vertex = 'struct FragmentInWithPosition { @builtin(position) pos: vec4f,' + fields + '}'
    shader = device.create_shader_module(code=source + vertex + VERTEX)
    pipeline = device.create_render_pipeline(
        layout='auto',
        vertex={'module': shader, 'entry_point': 'vertex'},
        fragment={'module': shader, 'entry_point': 'main', 'targets': [{'format': 'rgba8unorm'}]},
    )
    atlas = device.create_texture(
        size=(1, 1, 1),
        format='rgba8unorm',
        usage=wgpu.TextureUsage.TEXTURE_BINDING | wgpu.TextureUsage.COPY_DST,
    )
    target = device.create_texture(
        size=(1, 1, 1),
        format='rgba8unorm',
        usage=wgpu.TextureUsage.RENDER_ATTACHMENT | wgpu.TextureUsage.COPY_SRC,
    )
    uniform = device.create_buffer_with_data(
        data=struct.pack('8f', 4, 2, 2, 0, 0, 0, 1, 1), usage=wgpu.BufferUsage.UNIFORM
    )
    group = device.create_bind_group(
        layout=pipeline.get_bind_group_layout(1),
        entries=[
            {'binding': 0, 'resource': atlas.create_view()},
            {'binding': 1, 'resource': device.create_sampler()},
            {'binding': 2, 'resource': {'buffer': uniform}},
        ],
    )
    # Constant RGB deliberately disagrees with the alpha distance channel.
    for distance, expected in [(128, bytes([0, 0, 255, 255])), (255, bytes(4))]:
        layout = {'bytes_per_row': 4}
        device.queue.write_texture(
            {'texture': atlas}, bytes([0, 0, 0, distance]), layout, (1, 1, 1)
        )
        encoder = device.create_command_encoder()
        render = encoder.begin_render_pass(
            color_attachments=[
                {
                    'view': target.create_view(),
                    'load_op': 'clear',
                    'store_op': 'store',
                    'clear_value': (0, 0, 0, 0),
                }
            ]
        )
        render.set_pipeline(pipeline)
        render.set_bind_group(1, group)
        render.draw(3)
        render.end()
        device.queue.submit([encoder.finish()])
        assert bytes(device.queue.read_texture({'texture': target}, layout, (1, 1, 1))) == expected
