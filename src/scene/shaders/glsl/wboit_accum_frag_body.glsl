#include "mesh_fragment_clip_fragment.glsl"
#include "wboit.glsl"

#include "color.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

layout(location = 0) in vec4 fragColor;
layout(location = 0) out vec4 outAccum;
layout(location = 1) out float outWeight;

#include "polar_clip.glsl"

void main()
{
    applyFragmentClip();
    vec4 color = semanticColorToLinear(fragColor);
#ifdef DVZ_SCENE_OCCLUSION
    applySceneOcclusion(color);
#endif
    // Hidden or zero-alpha fragments (including item-state alpha 0) contribute nothing.
    if (!(color.a > 0.0))
        discard;
    outAccum = sceneWboitAccum(color);
    outWeight = sceneWboitWeight(color.a);
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl). The test runs
    // last, after every derivative and implicit-LOD sample (PA5).
    DVZ_POLAR_CLIP_FRAGMENT();
}
