#include "common.wgsl"

// Image quad on nonlinear axes: positions are already scaled (log/symlog per axis). The quad is
// an axis-aligned rectangle in scaled space; the fragment stage samples the texture at the DATA
// coordinate of each fragment (inverse sampling) instead of interpolating UVs in scaled space.

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) uv: vec2f,
    // Per-axis warp: kind (0 linear, 1 log, 2 symlog), linthresh, symlog slope, log10(base).
    @location(2) warp_x: vec4f,
    @location(3) warp_y: vec4f,
    // DATA rectangle (x0, x1, y0, y1) and texture rectangle (u0, v0, u1, v1) of the item.
    @location(4) data_rect: vec4f,
    @location(5) uv_rect: vec4f,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
    @location(1) scaled: vec2f,
    @location(2) @interpolate(flat) warp_x: vec4f,
    @location(3) @interpolate(flat) warp_y: vec4f,
    @location(4) @interpolate(flat) data_rect: vec4f,
    @location(5) @interpolate(flat) uv_rect: vec4f,
}

@vertex
fn main(input: VertexIn) -> VertexOut {
    var output: VertexOut;
    output.position = transform(input.position);
    output.uv = input.uv;
    output.scaled = input.position.xy;
    output.warp_x = input.warp_x;
    output.warp_y = input.warp_y;
    output.data_rect = input.data_rect;
    output.uv_rect = input.uv_rect;
    return output;
}
