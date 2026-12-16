#include "common.wgsl"
struct VertexIn {
    @location(0) position: vec3f,
    @location(1) face: vec4f,
    @location(2) diameter: f32,
    @location(3) width: f32,
    @location(4) edge: vec4f,
    @location(5) angle: f32,
    // Vertex-rate rows, identical for the six corners and shared by every instance.
    @location(6) style: vec2u,
    @location(7) outline0: vec4f,
    @location(8) outline1: vec4f,
    @location(9) outline2: vec4f,
    @location(10) outline3: vec4f,
    @location(11) outline4: vec4f,
    @location(12) outline5: vec4f,
    @location(13) outline6: vec4f,
    @location(14) outline7: vec4f,
}
struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(flat) face: vec4f,
    @location(1) @interpolate(flat) edge: vec4f,
    @location(2) @interpolate(flat) alternate: vec4f,
    @location(3) local: vec2f,
    @location(4) @interpolate(flat) measures: vec4f,
    @location(5) @interpolate(flat) code: u32,
    @location(6) @interpolate(flat) points0: vec4f,
    @location(7) @interpolate(flat) points1: vec4f,
    @location(8) @interpolate(flat) points2: vec4f,
    @location(9) @interpolate(flat) points3: vec4f,
    @location(10) @interpolate(flat) points4: vec4f,
    @location(11) @interpolate(flat) points5: vec4f,
    @location(12) @interpolate(flat) points6: vec4f,
    @location(13) @interpolate(flat) points7: vec4f,
}
@vertex fn main(@builtin(vertex_index) vertex: u32, input: VertexIn) -> VertexOut {
    var corners=array<vec2f,6>(vec2f(-1,-1),vec2f(1,-1),vec2f(-1,1),
        vec2f(-1,1),vec2f(1,-1),vec2f(1,1));
    var normals=array<vec2f,5>(vec2f(1,0),vec2f(-1,0),vec2f(1,0),vec2f(0,1),vec2f(0,-1));
    let c=cos(input.angle); let s=sin(input.angle);
    let rotation=mat2x2f(c,s,-s,c);
    let half_width=.5*input.width;
    let radius=select(0.0,.5*input.diameter,(input.style.x&15u)==0u);
    var points=array<vec4f,8>(input.outline0,input.outline1,input.outline2,input.outline3,
        input.outline4,input.outline5,input.outline6,input.outline7);
    var reach=radius;
    for(var i=0u;i<8u;i++) {
        let a=input.diameter*(rotation*points[i].xy);
        let b=input.diameter*(rotation*points[i].zw);
        points[i]=vec4f(a,b);
        reach=max(reach,max(length(a),length(b)));
    }
    reach+=select(1.5,4.0,((input.style.x>>4u)&15u)==1u)*half_width;
    let local=select(vec2f(0),corners[vertex]*(reach+1.0),input.diameter>0.0);
    let center=transform(input.position);
    var output: VertexOut;
    // WebGPU clip space and the pixel coordinates both have y up.
    output.position=center+vec4f(2.0*local/viewport.rect.zw*center.w,0,0);
    output.local=local;
    output.measures=vec4f(radius,half_width,rotation*normals[(input.style.x>>12u)&15u]);
    output.code=input.style.x;
    output.face=input.face;
    output.edge=input.edge;
    output.alternate=unpack4x8unorm(input.style.y);
    output.points0=points[0]; output.points1=points[1];
    output.points2=points[2]; output.points3=points[3];
    output.points4=points[4]; output.points5=points[5];
    output.points6=points[6]; output.points7=points[7];
    return output;
}
