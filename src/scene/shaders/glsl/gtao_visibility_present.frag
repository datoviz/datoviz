#version 450

layout(set = 0, binding = 0) uniform texture2D occlusionTex;
layout(set = 0, binding = 1) uniform sampler samp;
// origin.xy is O - C: the product origin minus the presented attachment origin.
layout(set = 0, binding = 2) uniform AmbientVisibilityMapping {
    vec4 origin;
} ambientMapping;
layout(location = 0) out vec4 outColor;

void main()
{
    ivec2 extent = textureSize(sampler2D(occlusionTex, samp), 0);
    ivec2 p = clamp(
        ivec2(floor(gl_FragCoord.xy - ambientMapping.origin.xy)), ivec2(0), extent - ivec2(1));

    float visibility = clamp(texelFetch(sampler2D(occlusionTex, samp), p, 0).r, 0.0, 1.0);
    outColor = vec4(vec3(visibility), 1.0);
}
