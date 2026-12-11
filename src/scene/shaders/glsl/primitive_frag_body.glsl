#include "mesh_fragment_clip_fragment.glsl"
#include "color.glsl"
#include "surface_depth.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

layout(location = 0) in vec4 fragColor;
layout(location = 0) out vec4 outColor;

#include "polar_clip.glsl"

void main()
{
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl).
    DVZ_POLAR_CLIP_FRAGMENT();
    applyFragmentClip();
    outColor = semanticColorToLinear(fragColor);
    if (outColor.a <= 0.0) {
        discard;
    }
    outColor.a = sceneOpaqueAlpha(outColor.a);
#ifdef DVZ_SCENE_OCCLUSION
    applySceneOcclusion(outColor);
#endif
#ifdef DVZ_SURFACE_DEPTH_OUTPUT
    writeSurfaceDepthFromDevice();
#endif
}
