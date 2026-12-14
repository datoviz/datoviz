#include "color.wgsl"
struct FragmentIn {
    @location(0) face: vec4f,
    @location(1) edge: vec4f,
    @location(2) local: vec2f,
    @location(3) @interpolate(flat) lengths: vec2f,
    @location(4) @interpolate(flat) code: u32,
}
fn box_distance(p: vec2f,b: vec2f) -> f32 {
    let q=abs(p)-b;
    return length(max(q,vec2f(0)))+min(max(q.x,q.y),0.0);
}
fn segment_distance(p: vec2f,a: vec2f,b: vec2f) -> f32 {
    let v=b-a;
    let scale=max(abs(v.x),abs(v.y));
    let unit=v/scale;
    let t=clamp(dot((p-a)/scale,unit)/dot(unit,unit),0.0,1.0);
    return length(p-a-t*v);
}
fn triangle_distance(p: vec2f,r: f32,offset: f32) -> f32 {
    let ytop=r+sqrt(5.0)*offset;
    let ybase=-r-offset;
    let xbase=r+(.5+.5*sqrt(5.0))*offset;
    let a=vec2f(0,ytop); let b=vec2f(-xbase,ybase); let c=vec2f(xbase,ybase);
    let d=min(segment_distance(p,a,b),min(segment_distance(p,b,c),segment_distance(p,c,a)));
    let inside=p.y>=ybase && p.y<=ytop-2.0*abs(p.x);
    return select(d,-d,inside);
}
fn triangle_coverage(p: vec2f,r: f32,offset: f32) -> f32 {
    let top=r+sqrt(5.0)*offset; let base=-r-offset;
    let x=r+(.5+.5*sqrt(5.0))*offset;
    if(top<=base || x<=0.0) {return 0.0;}
    var vertices: array<vec2f,8>; var next: array<vec2f,8>;
    vertices[0]=vec2f(0,top)-p; vertices[1]=vec2f(-x,base)-p;
    vertices[2]=vec2f(x,base)-p;
    var count=3u;
    for(var plane=0u;plane<4u;plane++) {
        let axis=plane/2u; let sign_value=select(-1.0,1.0,plane%2u==0u);
        var n=0u;
        for(var i=0u;i<count;i++) {
            let a=vertices[i]; let b=vertices[(i+1u)%count];
            let da=.5-sign_value*a[axis]; let db=.5-sign_value*b[axis];
            if(da>=0.0) {next[n]=a; n++;}
            if((da>=0.0)!=(db>=0.0)) {next[n]=mix(a,b,da/(da-db)); n++;}
        }
        count=n;
        for(var i=0u;i<count;i++) {vertices[i]=next[i];}
    }
    var area=0.0;
    for(var i=0u;i<count;i++) {
        let a=vertices[i]; let b=vertices[(i+1u)%count];
        area+=a.x*b.y-a.y*b.x;
    }
    return clamp(abs(area)*.5,0.0,1.0);
}
fn round_triangle_span(x: f32,r: f32,h: f32,low: f32,high: f32) -> f32 {
    let q=abs(x); let tangent=2.0*h/sqrt(5.0);
    let cap=sqrt(max(h*h-(q-r)*(q-r),0.0));
    var bottom=-r-h;
    if(q>r) {bottom=-r-cap;}
    var top=r-2.0*q+sqrt(5.0)*h;
    if(q<=tangent) {top=r+sqrt(max(h*h-q*q,0.0));}
    else if(q>r+tangent) {top=-r+cap;}
    return max(min(top,high)-max(bottom,low),0.0);
}
fn round_triangle_coverage(p: vec2f,r: f32,h: f32,nominal_distance: f32) -> f32 {
    if(h<=0.0) {return triangle_coverage(p,r,0.0);}
    if(nominal_distance-h < -0.707107) {return 1.0;}
    if(nominal_distance-h > 0.707107) {return 0.0;}
    let scale=max(r,h);let rn=r/scale;let hn=h/scale;
    var a=max((p.x-.5)/scale,-rn-hn);var b=min((p.x+.5)/scale,rn+hn);
    if(a>=b) {return 0.0;}
    let tangent=2.0*hn/sqrt(5.0);
    var cuts=array<f32,9>(a,b,clamp(-rn,a,b),clamp(rn,a,b),
        clamp(-tangent,a,b),clamp(tangent,a,b),clamp(-rn-tangent,a,b),
        clamp(rn+tangent,a,b),clamp(0.0,a,b));
    for(var iteration=0u;iteration<9u;iteration++) {for(var j=0u;j<8u;j++) {
        if(cuts[j]>cuts[j+1u]) {let temp=cuts[j];cuts[j]=cuts[j+1u];cuts[j+1u]=temp;}
    }}
    let nodes=array<f32,8>(.09501251,.28160355,.45801678,.61787624,
        .75540441,.86563120,.94457502,.98940093);
    let weights=array<f32,8>(.18945061,.18260342,.16915652,.14959599,
        .12462897,.09515851,.06225352,.02715246);
    let low=(p.y-.5)/scale;let high=(p.y+.5)/scale;
    var area=0.0;
    for(var segment=0u;segment<8u;segment++) {
        a=cuts[segment];b=cuts[segment+1u];
        if(a>=b) {continue;}
        var sum=0.0;
        for(var i=0u;i<8u;i++) {for(var side=-1;side<=1;side+=2) {
            let x=.5*(a+b)+.5*(b-a)*nodes[i]*f32(side);
            sum+=weights[i]*round_triangle_span(x,rn,hn,low,high);
        }}
        area+=.5*(b-a)*sum;
    }
    return clamp(scale*scale*area,0.0,1.0);
}
fn disk_coverage(p: vec2f,r: f32) -> f32 {
    if(r<=0.0) {return 0.0;}
    let distance=length(p);
    if(distance+0.707107<r) {return 1.0;}
    if(distance-0.707107>r) {return 0.0;}
    let a=max((p.x-.5)/r,-1.0); let b=min((p.x+.5)/r,1.0);
    if(a>=b) {return 0.0;}
    let nodes=array<f32,8>(.09501251,.28160355,.45801678,.61787624,
        .75540441,.86563120,.94457502,.98940093);
    let weights=array<f32,8>(.18945061,.18260342,.16915652,.14959599,
        .12462897,.09515851,.06225352,.02715246);
    var sum=0.0;
    for(var i=0u;i<8u;i++) {for(var side=-1;side<=1;side+=2) {
        let x=.5*(a+b)+.5*(b-a)*nodes[i]*f32(side);
        let y=sqrt(max(1.0-x*x,0.0));
        sum+=weights[i]*max(min((p.y+.5)/r,y)-max((p.y-.5)/r,-y),0.0);
    }}
    return clamp(r*r*.5*(b-a)*sum,0.0,1.0);
}
fn rectangle_coverage(p: vec2f,half_extent: vec2f) -> f32 {
    let span=max(min(p+vec2f(.5),half_extent)-max(p-vec2f(.5),-half_extent),vec2f(0));
    return span.x*span.y;
}
@fragment fn main(input: FragmentIn) -> @location(0) vec4f {
    var p=input.local;
    let turns=input.code>>8u;
    if(turns==1u) {p=vec2f(p.y,-p.x);}
    if(turns==2u) {p=-p;}
    if(turns==3u) {p=vec2f(-p.y,p.x);}
    let profile=input.code&255u;
    let r=input.lengths.x*.5; let h=input.lengths.y*.5;
    var face_distance=length(p)-r;
    if(profile>=3u) {face_distance=triangle_distance(p,r,0.0);}
    var outer_distance=face_distance-h;
    var inner_distance=face_distance+h;
    if(profile==1u) {
        inner_distance=1e30;
        if(abs(r-h)>0.0) {inner_distance=length(p)-abs(r-h);}
    }
    if(profile==4u) {outer_distance=triangle_distance(p,r,h);}
    if(profile==2u) {
        outer_distance=min(box_distance(p,vec2f(r,h)),box_distance(p,vec2f(h,r)));
        inner_distance=1e30; face_distance=1e30;
    }
    let aa=max(fwidth(face_distance)*.5,0.5);
    let edge_aa=max(fwidth(outer_distance)*.5,0.5);
    var face_coverage=clamp(.5-face_distance/(2.0*aa),0.0,1.0);
    var outer_coverage=clamp(.5-outer_distance/(2.0*edge_aa),0.0,1.0);
    var inner_coverage=clamp(.5-inner_distance/(2.0*aa),0.0,1.0);
    var edge_coverage=select(0.0,max(outer_coverage-inner_coverage,0.0),input.lengths.y>0.0);
    if(profile>=3u) {
        face_coverage=triangle_coverage(p,r,0.0);
        inner_coverage=triangle_coverage(p,r,-h);
        if(profile==4u) {outer_coverage=triangle_coverage(p,r,h);}
        else {outer_coverage=round_triangle_coverage(p,r,h,face_distance);}
        edge_coverage=0.0;
        if(input.lengths.y>0.0) {edge_coverage=max(outer_coverage-inner_coverage,0.0);}
    }
    if(profile==1u) {
        face_coverage=disk_coverage(p,r);
        edge_coverage=0.0;
        if(input.lengths.y>0.0) {
            edge_coverage=max(disk_coverage(p,r+h)-disk_coverage(p,abs(r-h)),0.0);
        }
    }
    if(profile==2u) {
        let horizontal=rectangle_coverage(p,vec2f(r,h));
        let vertical=rectangle_coverage(p,vec2f(h,r));
        let crossing=rectangle_coverage(p,vec2f(min(r,h)));
        edge_coverage=clamp(horizontal+vertical-crossing,0.0,1.0);
    }
    let face=semantic_color_to_linear(input.face); let edge=semantic_color_to_linear(input.edge);
    let f=face_coverage*face.a; let e=edge_coverage*edge.a;
    let a=e+(1.0-e)*f;
    if(a<=0.0) {discard;}
    let rgb=e*edge.rgb+(1.0-e)*f*face.rgb;
    return vec4f(rgb/a,a);
}
