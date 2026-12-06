// datoviz-builtin-shader: scene.primitive item_state vertex v1

#include "common.wgsl"
#include "item_state_style.wgsl"

struct VertexIn {
    @location(0) position: vec3f,
    @location(1) color: vec4f,
    @location(7) item_state: u32,
}

struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) color: vec4f,
}

@vertex
fn main(input: VertexIn) -> VertexOut {
    var output: VertexOut;
    output.position = transform(input.position);
    output.color = apply_item_state_color(input.color, input.item_state);
    return output;
}
