#include "color.wgsl"
struct FragmentIn {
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
const DISC=0u;
const CLOSED=1u;
const OPEN_POLYGON=4u;
const SEGMENTS=3u;
const ROUND_JOIN=0u;
const MITER_JOIN=1u;
const PROJECTING_CAP=1u;
const ROUND_CAP=2u;
const MITER_LIMIT=4.0;
const HALF_DIAGONAL=.70710678;
// Every position below is relative to the center of the unit pixel square.
var<private> points: array<vec4f,8>;
var<private> local: vec2f;
fn outline_point(i: i32) -> vec2f {
    let pair=points[i/2];
    return select(pair.zw,pair.xy,i%2==0)-local;
}
fn direction(a: vec2f,b: vec2f) -> vec2f {
    let v=b-a;
    return v/max(length(v),1e-18);
}
fn ramp_integral(y: f32) -> f32 {
    let t=clamp(y,0.0,1.0);
    return .5*t*t+max(y-1.0,0.0);
}
// Signed area of the pixel part below the edge from a to b. Around a closed contour these sum to
// the exact covered area, up to sign, so pieces that share an edge leave no seam.
fn edge_area(a: vec2f,b: vec2f) -> f32 {
    let v=b-a;
    if(abs(v.x)<1e-6) {return 0.0;}
    let x0=clamp(a.x,-.5,.5); let x1=clamp(b.x,-.5,.5);
    if(x0==x1) {return 0.0;}
    let slope=v.y/v.x;
    let y0=a.y+(x0-a.x)*slope+.5; let y1=a.y+(x1-a.x)*slope+.5;
    var height=0.0;
    if(min(y0,y1)>=1.0) {height=1.0;}
    else if(max(y0,y1)<=0.0) {height=0.0;}
    else if(abs(y1-y0)<1e-3) {height=clamp(.5*(y0+y1),0.0,1.0);}
    else {height=(ramp_integral(y1)-ramp_integral(y0))/(y1-y0);}
    return (x1-x0)*height;
}
fn quad_coverage(a: vec2f,b: vec2f,c: vec2f,d: vec2f) -> f32 {
    return min(abs(edge_area(a,b)+edge_area(b,c)+edge_area(c,d)+edge_area(d,a)),1.0);
}
// Integrate a disk against the pixel square; small disks retain fractional area.
fn disk_coverage(center: vec2f,r: f32) -> f32 {
    let separation=length(center);
    if(r<=0.0 || separation-HALF_DIAGONAL>r) {return 0.0;}
    if(separation+HALF_DIAGONAL<r) {return 1.0;}
    let a=max((-center.x-.5)/r,-1.0); let b=min((-center.x+.5)/r,1.0);
    if(a>=b) {return 0.0;}
    var nodes=array<f32,8>(.09501251,.28160355,.45801678,.61787624,
        .75540441,.86563120,.94457502,.98940093);
    var weights=array<f32,8>(.18945061,.18260342,.16915652,.14959599,
        .12462897,.09515851,.06225352,.02715246);
    var sum=0.0;
    for(var i=0u;i<8u;i++) {for(var side=-1;side<=1;side+=2) {
        let x=.5*(a+b)+.5*(b-a)*nodes[i]*f32(side);
        let y=sqrt(max(1.0-x*x,0.0));
        sum+=weights[i]*max(min((-center.y+.5)/r,y)-max((-center.y-.5)/r,-y),0.0);
    }}
    return clamp(r*r*.5*(b-a)*sum,0.0,1.0);
}
// The outer wedge between two strokes that arrive along a and leave along b. It abuts the stroke
// rectangles, so their areas add up. b=-a gives a half disk, which is also the round cap.
// On the inner side the rectangles overlap in the mirrored miter, which is counted only once when
// it fits in the shorter segment.
fn join_coverage(v: vec2f,a: vec2f,b: vec2f,h: f32,style: u32,shortest: f32) -> f32 {
    let spread=length(a-b);
    if(spread<1e-3 || length(v)>MITER_LIMIT*h+HALF_DIAGONAL) {return 0.0;}
    let outward=(a-b)/spread;
    let side=select(1.0,-1.0,a.x*b.y-a.y*b.x>0.0);
    let n0=side*vec2f(-a.y,a.x); let n1=side*vec2f(-b.y,b.x);
    let cosine=dot(outward,n0);
    let sharp=MITER_LIMIT*cosine<1.0;
    var overlap=0.0;
    if(!sharp && h*sqrt(max(1.0-cosine*cosine,0.0))<=shortest*cosine) {
        overlap=quad_coverage(v,v-h*n0,v-h/cosine*outward,v-h*n1);
    }
    if(style==ROUND_JOIN) {
        let span=2.0*h+2.0;
        return quad_coverage(v,v+span*n0,v+span*outward,v+span*n1)*disk_coverage(v,h)-overlap;
    }
    var tip=.5*(n0+n1);
    if(style==MITER_JOIN && !sharp) {tip=outward/cosine;}
    return quad_coverage(v,v+h*n0,v+h*tip,v+h*n1)-overlap;
}
fn segment_coverage(a: vec2f,b: vec2f,h: f32) -> f32 {
    let u=direction(a,b); let n=vec2f(-u.y,u.x);
    if(abs(dot(a,n))>h+HALF_DIAGONAL || dot(a,u)>HALF_DIAGONAL || dot(b,u)< -HALF_DIAGONAL) {
        return 0.0;
    }
    return quad_coverage(a-h*n,b-h*n,b+h*n,a+h*n);
}
fn interior_coverage(count: i32) -> f32 {
    var area=0.0;
    for(var i=0;i<count;i++) {area+=edge_area(outline_point(i),outline_point((i+1)%count));}
    return min(abs(area),1.0);
}
fn outline_coverage(topology: u32,count: i32,h: f32,join: u32,cap: u32) -> f32 {
    let pairs=topology==SEGMENTS; let closed=topology==CLOSED;
    var segments=count-1;
    if(pairs) {segments=count/2;} else if(closed) {segments=count;}
    let extension=select(0.0,h,cap==PROJECTING_CAP);
    var area=0.0;
    for(var i=0;i<segments && area<1.0;i++) {
        let first=select(i,2*i,pairs); let last=(first+1)%count;
        let a=outline_point(first); let b=outline_point(last); let u=direction(a,b);
        let start_cap=pairs || (!closed && i==0);
        let end_cap=pairs || (!closed && i==segments-1);
        area+=segment_coverage(
            select(a,a-extension*u,start_cap),select(b,b+extension*u,end_cap),h);
        if(start_cap && cap==ROUND_CAP) {area+=join_coverage(a,-u,u,h,ROUND_JOIN,0.0);}
        if(end_cap && cap==ROUND_CAP) {area+=join_coverage(b,u,-u,h,ROUND_JOIN,0.0);}
        if(!end_cap) {
            let c=outline_point((last+1)%count);
            area+=join_coverage(b,u,direction(b,c),h,join,min(distance(a,b),distance(b,c)));
        }
    }
    return clamp(area,0.0,1.0);
}
fn associated(color: vec4f) -> vec4f {
    let result=semantic_color_to_linear(color);
    return vec4f(result.rgb*result.a,result.a);
}
@fragment fn main(input: FragmentIn) -> @location(0) vec4f {
    points=array<vec4f,8>(input.points0,input.points1,input.points2,input.points3,
        input.points4,input.points5,input.points6,input.points7);
    local=input.local;
    let topology=input.code&15u; let split=(input.code>>12u)&15u;
    let r=input.measures.x; let h=input.measures.y;
    var fill=associated(input.face);
    var interior=0.0; var stroke=0.0;
    if(topology==DISC) {
        interior=disk_coverage(-local,r);
        if(h>0.0) {
            stroke=max(disk_coverage(-local,r+h)-disk_coverage(-local,abs(r-h)),0.0);
        }
        if(split!=0u) {
            let normal=input.measures.zw; let axis=vec2f(-normal.y,normal.x);
            let span=length(local)+2.0;
            let share=quad_coverage(-local-span*axis,-local+span*axis,
                -local+span*(axis+normal),-local+span*(normal-axis));
            fill=mix(associated(input.alternate),fill,share);
            // Both halves are closed shapes, so the dividing diameter is an edge too.
            if(h>0.0) {
                stroke+=(1.0-stroke)*segment_coverage(-local-r*axis,-local+r*axis,h);
            }
        }
    } else {
        let count=i32(input.code>>16u);
        if(topology==CLOSED || topology==OPEN_POLYGON) {interior=interior_coverage(count);}
        if(h>0.0) {
            stroke=outline_coverage(
                topology,count,h,(input.code>>4u)&15u,(input.code>>8u)&15u);
        }
    }
    var color=associated(input.edge)*stroke;
    color+=(1.0-color.a)*interior*fill;
    if(color.a<=0.0) {discard;}
    return vec4f(color.rgb/color.a,color.a);
}
