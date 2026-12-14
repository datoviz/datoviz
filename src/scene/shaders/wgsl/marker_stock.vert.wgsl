#include "common.wgsl"
struct VertexIn {
    @location(0) position: vec3f,
    @location(1) face: vec4f,
    @location(2) diameter: f32,
    @location(3) width: f32,
    @location(4) profile: u32,
    @location(5) edge: vec4f,
}
struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) face: vec4f,
    @location(1) edge: vec4f,
    @location(2) local: vec2f,
    @location(3) @interpolate(flat) lengths: vec2f,
    @location(4) @interpolate(flat) code: u32,
}
@vertex fn main(@builtin(vertex_index) vertex: u32, input: VertexIn) -> VertexOut {
    let corners=array<vec2f,6>(vec2f(-1,-1),vec2f(1,-1),vec2f(-1,1),
        vec2f(-1,1),vec2f(1,-1),vec2f(1,1));
    let extent=input.diameter*.5+2.0*input.width+2.0;
    let p=corners[vertex]*extent;
    let center=transform(input.position);
    var output: VertexOut;
    output.position=center+vec4f(2.0*p/viewport.rect.zw*center.w,0,0);
    output.local=vec2f(p.x,-p.y);
    output.lengths=vec2f(input.diameter,input.width);
    output.code=input.profile;
    output.face=input.face;
    output.edge=input.edge;
    return output;
}
