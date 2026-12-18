#version 450
layout(set = 0, binding = 0) uniform texture2D sourceTex;
layout(set = 0, binding = 1) uniform sampler samp;
layout(set = 0, binding = 2) uniform PresentationMapping { vec4 sourceRect; vec4 targetRect; };
layout(location = 0) out vec4 outColor;
vec3 linearToSrgb(vec3 value)
{
    vec3 clipped = clamp(value, 0.0, 1.0);
    vec3 lo = 12.92 * clipped;
    vec3 hi = 1.055 * pow(clipped, vec3(1.0 / 2.4)) - 0.055;
    return mix(hi, lo, lessThanEqual(clipped, vec3(0.0031308)));
}
void main()
{
    ivec2 extent = textureSize(sampler2D(sourceTex, samp), 0);
    vec2 localPixel = sourceRect.xy + (gl_FragCoord.xy - targetRect.xy) * (sourceRect.zw / targetRect.zw);
    ivec2 lo = clamp(ivec2(floor(sourceRect.xy)), ivec2(0), extent - ivec2(1));
    ivec2 hi = clamp(ivec2(ceil(sourceRect.xy + sourceRect.zw)) - ivec2(1), lo, extent - ivec2(1));
    ivec2 p = clamp(ivec2(floor(localPixel)), lo, hi);
    vec4 color = texelFetch(sampler2D(sourceTex, samp), p, 0);
    outColor = vec4(linearToSrgb(color.rgb), clamp(color.a, 0.0, 1.0));
}
