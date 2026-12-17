#version 450
layout(set = 0, binding = 0) uniform texture2D sourceTex;
layout(set = 0, binding = 1) uniform sampler samp;
layout(set = 0, binding = 2) uniform PresentationMapping { vec4 sourceRect; vec4 targetRect; };
layout(location = 0) out vec4 outColor;
void main()
{
    ivec2 extent = textureSize(sampler2D(sourceTex, samp), 0);
    vec2 localPixel = sourceRect.xy + (gl_FragCoord.xy - targetRect.xy) * (sourceRect.zw / targetRect.zw);
    ivec2 lo = clamp(ivec2(floor(sourceRect.xy)), ivec2(0), extent - ivec2(1));
    ivec2 hi = clamp(ivec2(ceil(sourceRect.xy + sourceRect.zw)) - ivec2(1), lo, extent - ivec2(1));
    ivec2 p = clamp(ivec2(floor(localPixel)), lo, hi);
    outColor = texelFetch(sampler2D(sourceTex, samp), p, 0);
}
