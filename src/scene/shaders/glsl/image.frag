#version 450

#include "color.glsl"
#include "image_sample.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

#include "polar_clip.glsl"

void main()
{
    vec4 texel = textureParams.params.y > 0.5 ? hanningResample(fragUV)
                                              : texture(sampler2D(tex, samp), fragUV);
    outColor = sampledTextureColorToLinear(texel, textureParams.params);
    outColor.a = sceneOpaqueAlpha(outColor.a);
#ifdef DVZ_SCENE_OCCLUSION
    applySceneOcclusion(outColor);
#endif
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl). The test runs
    // last, after every derivative and implicit-LOD sample (PA5).
    DVZ_POLAR_CLIP_FRAGMENT();
}
