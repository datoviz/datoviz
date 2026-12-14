#include "common.wgsl"
// datoviz-builtin-shader: scene.path query_u32 fragment v1

#include "scene_material.wgsl"
#include "stroke.wgsl"
#include "path_gap.wgsl"
#include "path_join.wgsl"

// WGSL port of glsl/path_query_u32.frag. A pixel reports the segment identity only where the
// rendered stroke has nonzero coverage, so endpoint gaps, caps and joins match the GLSL stage.

struct FragmentIn {
    @location(0) @interpolate(linear) pixel: vec2f,
    @location(1) @interpolate(flat) points01: vec4f,
    @location(2) @interpolate(flat) points23: vec4f,
    @location(3) @interpolate(flat) widths: vec4f,
    @location(4) @interpolate(flat) next_widths: vec2f,
    @location(5) @interpolate(flat) ends: u32,
    @location(7) @interpolate(flat) id: u32,
    @location(8) @interpolate(linear) gap_start: vec3f,
    @location(9) @interpolate(linear) gap_end: vec3f,
    @location(10) @interpolate(flat) nears: vec4f,
}

@fragment
fn main(input: FragmentIn, @builtin(position) position: vec4f) -> @location(0) u32 {
    // Coverage uses the raster pixel, avoiding cancellation when huge proxy quads are clipped.
    var pixel = position.xy - viewport.rect.xy;
    if ((mvp.flags & DVZ_PATH_QUERY_PIXEL_FRAME) != 0u && (input.ends & DVZ_RECT_PAINT) != 0u) {
        pixel = material.standard_params.xy;
    }
    var alpha = dvz_path_coverage(
        pixel, input.points01, input.points23, input.nears, input.widths, input.next_widths,
        input.ends, material.params);
    alpha *= dvz_path_endpoint_coverage(input.gap_start, input.gap_end);
    // ID zero marks content that renders nothing (transparent); it never occludes.
    if (alpha <= 0.0 || input.id == 0u) {
        discard;
    }
    return input.id;
}
