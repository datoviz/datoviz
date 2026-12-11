#version 450

#include "color.glsl"
#include "image_sample.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec2 fragScaled;
layout(location = 2) flat in vec4 fragWarpX;
layout(location = 3) flat in vec4 fragWarpY;
layout(location = 4) flat in vec4 fragDataRect;
layout(location = 5) flat in vec4 fragUVRect;
layout(location = 0) out vec4 outColor;

// Inverse axis scale: scaled value to DATA value (log: 10^s; symlog: Matplotlib's inverse).
float inverseScale(vec4 warp, float s)
{
    if (warp.x < 1.5)
        return pow(10.0, s);
    float linthresh = warp.y;
    float slope = warp.z;
    float a = abs(s);
    float x = a <= linthresh * slope ? a / slope
                                     : linthresh * pow(10.0, warp.w * (a / linthresh - slope));
    return s < 0.0 ? -x : x;
}

// Texture coordinate of one axis: linear in DATA across the item's DATA rectangle.
float axisUV(vec4 warp, float s, float d0, float d1, float u0, float u1, float linearUV)
{
    if (warp.x < 0.5)
        return linearUV;
    float t = (inverseScale(warp, s) - d0) / (d1 - d0);
    return mix(u0, u1, t);
}

#include "polar_clip.glsl"

void main()
{
    vec2 uv = vec2(
        axisUV(fragWarpX, fragScaled.x, fragDataRect.x, fragDataRect.y, fragUVRect.x,
               fragUVRect.z, fragUV.x),
        axisUV(fragWarpY, fragScaled.y, fragDataRect.z, fragDataRect.w, fragUVRect.y,
               fragUVRect.w, fragUV.y));
    vec4 texel = textureParams.params.y > 0.5 ? hanningResample(uv)
                                              : texture(sampler2D(tex, samp), uv);
    outColor = sampledTextureColorToLinear(texel, textureParams.params);
    outColor.a = sceneOpaqueAlpha(outColor.a);
#ifdef DVZ_SCENE_OCCLUSION
    applySceneOcclusion(outColor);
#endif
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl). The test runs
    // last, after every derivative and implicit-LOD sample (PA5).
    DVZ_POLAR_CLIP_FRAGMENT();
}
