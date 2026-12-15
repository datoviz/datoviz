// datoviz-builtin-shader: scene.gtao visibility presentation fragment v1

#include "gtao_common.wgsl"

struct AmbientVisibilityMapping {
    // origin.xy is O - C: the product origin minus the presented attachment origin.
    origin: vec4f,
}

@group(0) @binding(0) var occlusion_tex: dvz_unfilterable_texture_2d;
@group(0) @binding(2) var<uniform> ambient_mapping: AmbientVisibilityMapping;

@fragment
fn main(@builtin(position) frag_position: vec4f) -> @location(0) vec4f {
    let extent = vec2i(textureDimensions(occlusion_tex));
    let p = clamp(
        vec2i(floor(frag_position.xy - ambient_mapping.origin.xy)), vec2i(0), extent - vec2i(1));
    let visibility = clamp(textureLoad(occlusion_tex, p, 0).r, 0.0, 1.0);
    return vec4f(vec3f(visibility), 1.0);
}
