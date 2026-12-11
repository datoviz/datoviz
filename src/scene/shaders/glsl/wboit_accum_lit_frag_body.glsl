#include "mesh_fragment_clip_fragment.glsl"
#include "wboit.glsl"

#include "scene_material.glsl"
#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) in vec3 fragCameraPos;
layout(location = 4) in float fragDepth;
layout(location = 0) out vec4 outAccum;
layout(location = 1) out float outWeight;

#include "polar_clip.glsl"

void main()
{
    applyFragmentClip();
    vec3 n = normalize(fragNormal);
    if (!gl_FrontFacing)
        n = -n;
    vec4 shaded = evaluateSceneMaterial(fragColor, n, fragWorldPos, fragCameraPos);
    float a = clamp(shaded.a, 0.0, 1.0);
    vec3 cue = vec3(fragDepth, length(fragCameraPos - fragWorldPos), length(fragWorldPos));
    vec3 lit = applyDepthCue(shaded.rgb, cue);
    vec4 color = vec4(lit, a);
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
