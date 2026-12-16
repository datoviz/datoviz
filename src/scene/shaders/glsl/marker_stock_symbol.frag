#version 450
#include "color.glsl"
layout(location=0) flat in vec4 paintFace;
layout(location=1) flat in vec4 paintEdge;
layout(location=2) flat in vec4 paintAlternate;
layout(location=3) in vec2 local;
layout(location=4) flat in vec4 measures;
layout(location=5) flat in uint code;
layout(location=6) flat in vec4 points[8];
layout(location=0) out vec4 outColor;
const uint DISC=0u, CLOSED=1u, OPEN_POLYGON=4u, SEGMENTS=3u;
const uint ROUND_JOIN=0u, MITER_JOIN=1u;
const uint PROJECTING_CAP=1u, ROUND_CAP=2u;
const float MITER_LIMIT=4.0;
const float HALF_DIAGONAL=.70710678;
// Every position below is relative to the center of the unit pixel square.
vec2 outlinePoint(int i)
{
    vec4 pair=points[i>>1];
    return ((i&1)==0 ? pair.xy : pair.zw)-local;
}
vec2 direction(vec2 a, vec2 b)
{
    vec2 v=b-a;
    return v/max(length(v),1e-18);
}
float rampIntegral(float y)
{
    float t=clamp(y,0.0,1.0);
    return .5*t*t+max(y-1.0,0.0);
}
// Signed area of the pixel part below the edge from a to b. Around a closed contour these sum to
// the exact covered area, up to sign, so pieces that share an edge leave no seam.
float edgeArea(vec2 a, vec2 b)
{
    vec2 v=b-a;
    if(abs(v.x)<1e-6) return 0.0;
    float x0=clamp(a.x,-.5,.5), x1=clamp(b.x,-.5,.5);
    if(x0==x1) return 0.0;
    float slope=v.y/v.x;
    float y0=a.y+(x0-a.x)*slope+.5, y1=a.y+(x1-a.x)*slope+.5;
    float height;
    if(min(y0,y1)>=1.0) height=1.0;
    else if(max(y0,y1)<=0.0) height=0.0;
    else if(abs(y1-y0)<1e-3) height=clamp(.5*(y0+y1),0.0,1.0);
    else height=(rampIntegral(y1)-rampIntegral(y0))/(y1-y0);
    return (x1-x0)*height;
}
float quadCoverage(vec2 a, vec2 b, vec2 c, vec2 d)
{
    return min(abs(edgeArea(a,b)+edgeArea(b,c)+edgeArea(c,d)+edgeArea(d,a)),1.0);
}
// Integrate a disk against the pixel square; small disks retain fractional area.
float diskCoverage(vec2 center, float r)
{
    float separation=length(center);
    if(r<=0.0 || separation-HALF_DIAGONAL>r) return 0.0;
    if(separation+HALF_DIAGONAL<r) return 1.0;
    float a=max((-center.x-.5)/r,-1.0), b=min((-center.x+.5)/r,1.0);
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
        sum+=weights[i]*max(min((-center.y+.5)/r,y)-max((-center.y-.5)/r,-y),0.0);
    }
    return clamp(r*r*.5*(b-a)*sum,0.0,1.0);
}
// The outer wedge between two strokes that arrive along a and leave along b. It abuts the stroke
// rectangles, so their areas add up. b=-a gives a half disk, which is also the round cap.
// On the inner side the rectangles overlap in the mirrored miter, which is counted only once when
// it fits in the shorter segment.
float joinCoverage(vec2 v, vec2 a, vec2 b, float h, uint style, float shortest)
{
    vec2 outward=a-b;
    float spread=length(outward);
    if(spread<1e-3 || length(v)>MITER_LIMIT*h+HALF_DIAGONAL) return 0.0;
    outward/=spread;
    float side=a.x*b.y-a.y*b.x>0.0 ? -1.0 : 1.0;
    vec2 n0=side*vec2(-a.y,a.x), n1=side*vec2(-b.y,b.x);
    float cosine=dot(outward,n0);
    bool sharp=MITER_LIMIT*cosine<1.0;
    float overlap=0.0;
    if(!sharp && h*sqrt(max(1.0-cosine*cosine,0.0))<=shortest*cosine)
        overlap=quadCoverage(v,v-h*n0,v-h/cosine*outward,v-h*n1);
    if(style==ROUND_JOIN)
    {
        float span=2.0*h+2.0;
        return quadCoverage(v,v+span*n0,v+span*outward,v+span*n1)*diskCoverage(v,h)-overlap;
    }
    vec2 tip=style==MITER_JOIN && !sharp ? outward/cosine : .5*(n0+n1);
    return quadCoverage(v,v+h*n0,v+h*tip,v+h*n1)-overlap;
}
float segmentCoverage(vec2 a, vec2 b, float h)
{
    vec2 u=direction(a,b), n=vec2(-u.y,u.x);
    if(abs(dot(a,n))>h+HALF_DIAGONAL || dot(a,u)>HALF_DIAGONAL || dot(b,u)<-HALF_DIAGONAL)
        return 0.0;
    return quadCoverage(a-h*n,b-h*n,b+h*n,a+h*n);
}
float interiorCoverage(int count)
{
    float area=0.0;
    for(int i=0;i<count;i++) area+=edgeArea(outlinePoint(i),outlinePoint((i+1)%count));
    return min(abs(area),1.0);
}
float outlineCoverage(uint topology, int count, float h, uint join, uint cap)
{
    bool pairs=topology==SEGMENTS, closed=topology==CLOSED;
    int segments=pairs ? count/2 : closed ? count : count-1;
    float extension=cap==PROJECTING_CAP ? h : 0.0;
    float area=0.0;
    for(int i=0;i<segments && area<1.0;i++)
    {
        int first=pairs ? 2*i : i, last=(first+1)%count;
        vec2 a=outlinePoint(first), b=outlinePoint(last), u=direction(a,b);
        bool startCap=pairs || (!closed && i==0);
        bool endCap=pairs || (!closed && i==segments-1);
        area+=segmentCoverage(startCap ? a-extension*u : a,endCap ? b+extension*u : b,h);
        if(startCap && cap==ROUND_CAP) area+=joinCoverage(a,-u,u,h,ROUND_JOIN,0.0);
        if(endCap && cap==ROUND_CAP) area+=joinCoverage(b,u,-u,h,ROUND_JOIN,0.0);
        if(!endCap)
        {
            vec2 c=outlinePoint((last+1)%count);
            area+=joinCoverage(b,u,direction(b,c),h,join,min(distance(a,b),distance(b,c)));
        }
    }
    return clamp(area,0.0,1.0);
}
vec4 associated(vec4 color)
{
    vec4 result=semanticColorToLinear(color);
    return vec4(result.rgb*result.a,result.a);
}
void main()
{
    uint topology=code&15u, split=(code>>12)&15u;
    float r=measures.x, h=measures.y;
    vec4 fill=associated(paintFace);
    float interior=0.0, stroke=0.0;
    if(topology==DISC)
    {
        interior=diskCoverage(-local,r);
        if(h>0.0) stroke=max(diskCoverage(-local,r+h)-diskCoverage(-local,abs(r-h)),0.0);
        if(split!=0u)
        {
            vec2 normal=measures.zw, axis=vec2(-normal.y,normal.x);
            float span=length(local)+2.0;
            float share=quadCoverage(-local-span*axis,-local+span*axis,
                -local+span*(axis+normal),-local+span*(normal-axis));
            fill=mix(associated(paintAlternate),fill,share);
            // Both halves are closed shapes, so the dividing diameter is an edge too.
            if(h>0.0) stroke+=(1.0-stroke)*segmentCoverage(-local-r*axis,-local+r*axis,h);
        }
    }
    else
    {
        int count=int(code>>16);
        if(topology==CLOSED || topology==OPEN_POLYGON) interior=interiorCoverage(count);
        if(h>0.0) stroke=outlineCoverage(topology,count,h,(code>>4)&15u,(code>>8)&15u);
    }
    vec4 color=associated(paintEdge)*stroke;
    color+=(1.0-color.a)*interior*fill;
    if(color.a<=0.0) discard;
    outColor=vec4(color.rgb/color.a,color.a);
}
