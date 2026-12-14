#version 450
#include "color.glsl"
layout(location=0) in vec4 paintFace;
layout(location=1) in vec4 paintEdge;
layout(location=2) in vec2 local;
layout(location=3) flat in vec2 lengths;
layout(location=4) flat in uint code;
layout(location=0) out vec4 outColor;
float boxDistance(vec2 p, vec2 b)
{
    vec2 q=abs(p)-b;
    return length(max(q,vec2(0)))+min(max(q.x,q.y),0.0);
}
float segmentDistance(vec2 p, vec2 a, vec2 b)
{
    vec2 v=b-a;
    float scale=max(abs(v.x),abs(v.y));
    vec2 unit=v/scale;
    float t=clamp(dot((p-a)/scale,unit)/dot(unit,unit),0.0,1.0);
    return length(p-a-t*v);
}
float triangleDistance(vec2 p, float r, float offset)
{
    float ytop=r+sqrt(5.0)*offset;
    float ybase=-r-offset;
    float xbase=r+(.5+.5*sqrt(5.0))*offset;
    vec2 a=vec2(0,ytop), b=vec2(-xbase,ybase), c=vec2(xbase,ybase);
    float d=min(segmentDistance(p,a,b),min(segmentDistance(p,b,c),segmentDistance(p,c,a)));
    bool inside=p.y>=ybase && p.y<=ytop-2.0*abs(p.x);
    return inside ? -d : d;
}
// Clip the triangle against a pixel square, retaining its fractional filled area.
float triangleCoverage(vec2 p,float r,float offset)
{
    float top=r+sqrt(5.0)*offset, base=-r-offset;
    float x=r+(.5+.5*sqrt(5.0))*offset;
    if(top<=base || x<=0.0) return 0.0;
    vec2 vertices[8], next[8];
    vertices[0]=vec2(0,top)-p;
    vertices[1]=vec2(-x,base)-p;
    vertices[2]=vec2(x,base)-p;
    int count=3;
    for(int plane=0;plane<4;plane++)
    {
        int axis=plane/2;
        float signValue=(plane%2)==0 ? 1.0 : -1.0;
        int n=0;
        for(int i=0;i<count;i++)
        {
            vec2 a=vertices[i], b=vertices[(i+1)%count];
            float da=.5-signValue*a[axis], db=.5-signValue*b[axis];
            if(da>=0.0) next[n++]=a;
            if((da>=0.0)!=(db>=0.0)) next[n++]=mix(a,b,da/(da-db));
        }
        count=n;
        for(int i=0;i<count;i++) vertices[i]=next[i];
    }
    float area=0.0;
    for(int i=0;i<count;i++)
    {
        vec2 a=vertices[i], b=vertices[(i+1)%count];
        area+=a.x*b.y-a.y*b.x;
    }
    return clamp(abs(area)*.5,0.0,1.0);
}
// Vertical span of the triangle's round Minkowski expansion in normalized coordinates.
float roundTriangleSpan(float x,float r,float h,float low,float high)
{
    float q=abs(x), tangent=2.0*h/sqrt(5.0);
    float cap=sqrt(max(h*h-(q-r)*(q-r),0.0));
    float bottom=-r-h;
    if(q>r) bottom=-r-cap;
    float top=r-2.0*q+sqrt(5.0)*h;
    if(q<=tangent) top=r+sqrt(max(h*h-q*q,0.0));
    else if(q>r+tangent) top=-r+cap;
    return max(min(top,high)-max(bottom,low),0.0);
}
float roundTriangleCoverage(vec2 p,float r,float h,float nominalDistance)
{
    if(h<=0.0) return triangleCoverage(p,r,0.0);
    if(nominalDistance-h < -0.707107) return 1.0;
    if(nominalDistance-h > 0.707107) return 0.0;
    float scale=max(r,h), rn=r/scale, hn=h/scale;
    float a=max((p.x-.5)/scale,-rn-hn), b=min((p.x+.5)/scale,rn+hn);
    if(a>=b) return 0.0;
    float tangent=2.0*hn/sqrt(5.0);
    float cuts[9]=float[9](a,b,clamp(-rn,a,b),clamp(rn,a,b),
        clamp(-tangent,a,b),clamp(tangent,a,b),clamp(-rn-tangent,a,b),
        clamp(rn+tangent,a,b),clamp(0.0,a,b));
    for(int iteration=0;iteration<9;iteration++) for(int j=0;j<8;j++)
        if(cuts[j]>cuts[j+1]) {float temp=cuts[j];cuts[j]=cuts[j+1];cuts[j+1]=temp;}
    const float nodes[8]=float[8](.09501251,.28160355,.45801678,.61787624,
        .75540441,.86563120,.94457502,.98940093);
    const float weights[8]=float[8](.18945061,.18260342,.16915652,.14959599,
        .12462897,.09515851,.06225352,.02715246);
    float low=(p.y-.5)/scale, high=(p.y+.5)/scale;
    float area=0.0;
    for(int segment=0;segment<8;segment++)
    {
        a=cuts[segment];b=cuts[segment+1];
        if(a>=b) continue;
        float sum=0.0;
        for(int i=0;i<8;i++) for(int side=-1;side<=1;side+=2)
        {
            float x=.5*(a+b)+.5*(b-a)*nodes[i]*float(side);
            sum+=weights[i]*roundTriangleSpan(x,rn,hn,low,high);
        }
        area+=.5*(b-a)*sum;
    }
    return clamp(scale*scale*area,0.0,1.0);
}
// Integrate a disk against the pixel square; small discs retain fractional area.
float diskCoverage(vec2 p, float r)
{
    if(r<=0.0) return 0.0;
    float distance=length(p);
    if(distance+0.707107<r) return 1.0;
    if(distance-0.707107>r) return 0.0;
    float a=max((p.x-.5)/r,-1.0), b=min((p.x+.5)/r,1.0);
    if(a>=b) return 0.0;
    const float nodes[8]=float[8](.09501251,.28160355,.45801678,.61787624,
        .75540441,.86563120,.94457502,.98940093);
    const float weights[8]=float[8](.18945061,.18260342,.16915652,.14959599,
        .12462897,.09515851,.06225352,.02715246);
    float sum=0.0;
    for(int i=0;i<8;i++) for(int side=-1;side<=1;side+=2)
    {
        float x=.5*(a+b)+.5*(b-a)*nodes[i]*float(side);
        float y=sqrt(max(1.0-x*x,0.0));
        sum+=weights[i]*max(min((p.y+.5)/r,y)-max((p.y-.5)/r,-y),0.0);
    }
    return clamp(r*r*.5*(b-a)*sum,0.0,1.0);
}
float rectangleCoverage(vec2 p, vec2 halfExtent)
{
    vec2 span=max(min(p+vec2(.5),halfExtent)-max(p-vec2(.5),-halfExtent),vec2(0));
    return span.x*span.y;
}
void main()
{
    vec2 p=local;
    uint turns=code>>8;
    if(turns==1u) p=vec2(p.y,-p.x);
    if(turns==2u) p=-p;
    if(turns==3u) p=vec2(-p.y,p.x);
    uint profile=code&255u;
    float r=lengths.x*.5, h=lengths.y*.5;
    float faceDistance=length(p)-r;
    if(profile>=3u) faceDistance=triangleDistance(p,r,0.0);
    float outerDistance=faceDistance-h;
    float innerDistance=faceDistance+h;
    if(profile==1u) innerDistance=abs(r-h)>0.0 ? length(p)-abs(r-h) : 1e30;
    if(profile==4u) outerDistance=triangleDistance(p,r,h);
    if(profile==2u)
    {
        outerDistance=min(boxDistance(p,vec2(r,h)),boxDistance(p,vec2(h,r)));
        innerDistance=1e30;
        faceDistance=1e30;
    }
    // Evaluate derivatives before discarding. Independent channels retain face beneath edge.
    float aa=max(fwidth(faceDistance)*.5,0.5);
    float edgeAA=max(fwidth(outerDistance)*.5,0.5);
    float faceCoverage=clamp(.5-faceDistance/(2.0*aa),0.0,1.0);
    float outerCoverage=clamp(.5-outerDistance/(2.0*edgeAA),0.0,1.0);
    float innerCoverage=clamp(.5-innerDistance/(2.0*aa),0.0,1.0);
    float edgeCoverage=lengths.y>0.0 ? max(outerCoverage-innerCoverage,0.0) : 0.0;
    if(profile>=3u)
    {
        faceCoverage=triangleCoverage(p,r,0.0);
        innerCoverage=triangleCoverage(p,r,-h);
        if(profile==4u) outerCoverage=triangleCoverage(p,r,h);
        else outerCoverage=roundTriangleCoverage(p,r,h,faceDistance);
        edgeCoverage=lengths.y>0.0 ? max(outerCoverage-innerCoverage,0.0) : 0.0;
    }
    if(profile==1u)
    {
        faceCoverage=diskCoverage(p,r);
        edgeCoverage=lengths.y>0.0 ? max(diskCoverage(p,r+h)-diskCoverage(p,abs(r-h)),0.0) : 0.0;
    }
    if(profile==2u)
    {
        float horizontal=rectangleCoverage(p,vec2(r,h));
        float vertical=rectangleCoverage(p,vec2(h,r));
        float crossing=rectangleCoverage(p,vec2(min(r,h)));
        edgeCoverage=clamp(horizontal+vertical-crossing,0.0,1.0);
    }
    vec4 face=semanticColorToLinear(paintFace), edge=semanticColorToLinear(paintEdge);
    float f=faceCoverage*face.a, e=edgeCoverage*edge.a;
    float a=e+(1.0-e)*f;
    if(a<=0.0) discard;
    vec3 rgb=e*edge.rgb+(1.0-e)*f*face.rgb;
    outColor=vec4(rgb/a,a);
}
