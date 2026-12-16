#version 450

#include "color.glsl"
#include "surface_depth.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

layout(set = 1, binding = 0) uniform texture2D tex;
layout(set = 1, binding = 1) uniform sampler samp;
layout(set = 1, binding = 2) uniform GlyphParams
{
    vec4 params;
    vec4 edge;
} glyph;

layout(location = 0) in vec4 fragColor;
layout(location = 1) in float fragSize;
layout(location = 2) in float fragAngle;
layout(location = 3) flat in uint fragShape;
layout(location = 4) in float fragSpriteScale;
layout(location = 5) in vec4 fragTexRect;

layout(location = 0) out vec4 outColor;

#define GLYPH_ENCODING_SDF_ALPHA    1
#define GLYPH_ENCODING_MSDF_RGB     2

float median3(float r, float g, float b)
{
    return max(min(r, g), min(max(r, g), b));
}

layout(location = 6) in vec2 localCoord;

// Texels covered by the marker square. Screen-aligned quads are never sheared, so this gives the exact
// screen scale at any rotation, unlike fwidth().
vec2 markerTexels()
{
    return abs(fragTexRect.zw - fragTexRect.xy) * vec2(textureSize(sampler2D(tex, samp), 0));
}

float screenPixelRange(vec2 texels)
{
    vec2 pixelsPerTexel = fragSize / max(texels, vec2(1e-6));
    return max(0.5 * max(glyph.params.x, 1.0) * (pixelsPerTexel.x + pixelsPerTexel.y), 1.0);
}

float distanceOpacity(float sd, float pixelRange, float offset)
{
    return clamp(pixelRange * (sd - 0.5) + offset + 0.5, 0.0, 1.0);
}

#include "polar_clip.glsl"

void main()
{
    vec2 local = localCoord * max(fragSpriteScale, 1.0);
    float c = cos(fragAngle);
    float s = sin(fragAngle);
    vec2 p = mat2(c, -s, s, c) * local;
    if (max(abs(p.x), abs(p.y)) > 1.0)
        discard;

    vec2 markerUV = p * 0.5 + 0.5;
    vec2 uv = mix(fragTexRect.xy, fragTexRect.zw, markerUV);
    vec4 texel = texture(sampler2D(tex, samp), uv);
    float sd = texel.r;
    int encoding = int(glyph.params.y + 0.5);
    if (encoding == GLYPH_ENCODING_MSDF_RGB)
        sd = median3(texel.r, texel.g, texel.b);

    vec2 texels = markerTexels();
    float pixelRange = screenPixelRange(texels);
    vec4 linearColor = semanticColorToLinear(fragColor);
    float alpha = sceneOpaqueAlpha(linearColor.a);
    float opacity = alpha * distanceOpacity(sd, pixelRange, 0.0);
    float halfWidth = 0.5 * glyph.params.z;
    if (encoding == GLYPH_ENCODING_MSDF_RGB && halfWidth > 0.0)
    {
        // Alpha stores true distance for round stroke joins. Composite the edge
        // over the fill in linear light and return straight color for blending.
        float stroke = distanceOpacity(texel.a, pixelRange, halfWidth) -
                       distanceOpacity(texel.a, pixelRange, -halfWidth);
        vec4 edge = glyph.params.w > 0.5 ? linearColor : semanticColorToLinear(glyph.edge);
        float edgeAlpha = sceneOpaqueAlpha(edge.a) * stroke;
        float visibleFill = opacity * (1.0 - edgeAlpha);
        opacity = visibleFill + edgeAlpha;
        linearColor.rgb = (visibleFill * linearColor.rgb + edgeAlpha * edge.rgb) / max(opacity, 1e-8);
    }
    outColor = vec4(linearColor.rgb, opacity);
    if (outColor.a <= 0.0)
        discard;
#ifdef DVZ_SCENE_OCCLUSION
    applySceneOcclusion(outColor);
#endif
#ifdef DVZ_SURFACE_DEPTH_OUTPUT
    writeSurfaceDepthFromDevice();
#endif
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl). The test runs
    // last, after every derivative and implicit-LOD sample (PA5).
    DVZ_POLAR_CLIP_FRAGMENT();
}
