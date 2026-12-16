#include "color.wgsl"

struct FragmentIn {
    @location(0) color: vec4f,
    @location(1) sprite: vec2f,
    @location(2) size: f32,
    @location(3) angle: f32,
    @location(4) @interpolate(flat) shape: u32,
    @location(5) tex_rect: vec4f,
//#polar     @builtin(position) dvz_polar_position: vec4f,
}

@group(1) @binding(0) var tex: texture_2d<f32>;
@group(1) @binding(1) var samp: sampler;

struct GlyphParams {
    params: vec4f, // distance range, encoding, stroke width in pixels, edge-from-face flag
    edge: vec4f,
}

@group(1) @binding(2) var<uniform> glyph: GlyphParams;

fn median3(r: f32, g: f32, b: f32) -> f32 {
    return max(min(r, g), min(max(r, g), b));
}

// Use the exact marker scale: fwidth() would widen the edges and strokes of rotated markers.
fn screen_pixel_range(tex_rect: vec4f, size: f32) -> f32 {
    let texels = abs(tex_rect.zw - tex_rect.xy) * vec2f(textureDimensions(tex));
    let pixels_per_texel = vec2f(size) / max(texels, vec2f(1e-6));
    return max(0.5 * max(glyph.params.x, 1.0) * (pixels_per_texel.x + pixels_per_texel.y), 1.0);
}

fn distance_opacity(sd: f32, pixel_range: f32, offset: f32) -> f32 {
    return clamp(pixel_range * (sd - 0.5) + offset + 0.5, 0.0, 1.0);
}

//#polar-include "polar_clip.wgsl"
@fragment
fn main(input: FragmentIn) -> @location(0) vec4f {
//#polar     if (!dvz_polar_inside(input.dvz_polar_position.xy)) {
//#polar         discard;
//#polar     }
    let c = cos(input.angle);
    let s = sin(input.angle);
    let p = vec2f(
        c * input.sprite.x - s * input.sprite.y,
        s * input.sprite.x + c * input.sprite.y,
    );
    if max(abs(p.x), abs(p.y)) > 1.0 {
        discard;
    }
    let marker_uv = p * 0.5 + 0.5;
    let uv = mix(input.tex_rect.xy, input.tex_rect.zw, marker_uv);
    let texel = textureSample(tex, samp, uv);
    var sd = texel.r;
    let is_msdf = i32(glyph.params.y + 0.5) == 2;
    if is_msdf {
        sd = median3(texel.r, texel.g, texel.b);
    }
    let pixel_range = screen_pixel_range(input.tex_rect, input.size);
    let color = semantic_color_to_linear(input.color);
    let opacity = scene_opaque_alpha(color.a) * distance_opacity(sd, pixel_range, 0.0);
    var output = vec4f(color.rgb, opacity);
    let half_width = 0.5 * glyph.params.z;
    if is_msdf && half_width > 0.0 {
        // Alpha stores true distance for round stroke joins. Composite the edge
        // over the fill in linear light and use straight color for blending.
        let stroke = distance_opacity(texel.a, pixel_range, half_width) -
            distance_opacity(texel.a, pixel_range, -half_width);
        let edge = select(semantic_color_to_linear(glyph.edge), color, glyph.params.w > 0.5);
        let edge_alpha = scene_opaque_alpha(edge.a) * stroke;
        let visible_fill = opacity * (1.0 - edge_alpha);
        let alpha = visible_fill + edge_alpha;
        let rgb = (visible_fill * color.rgb + edge_alpha * edge.rgb) / max(alpha, 1e-8);
        output = vec4f(rgb, alpha);
    }
    if output.a <= 0.0 {
        discard;
    }
    return output;
}
