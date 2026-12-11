#version 450

// Path envelope coverage: the segment stroke coverage with per-instance end caps.

#include "color.glsl"
#include "surface_depth.glsl"

#ifdef DVZ_SCENE_OCCLUSION
#include "scene_occlusion.glsl"
#endif

#include "stroke.glsl"

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragCoord;
layout(location = 2) in float fragLength;
layout(location = 3) in float fragLineWidth;
layout(location = 4) flat in ivec2 fragCaps;

layout(location = 0) out vec4 outColor;

#include "polar_clip.glsl"

void main()
{
    float alpha = dvz_stroke_alpha(fragCoord.y, fragLineWidth);
    if (fragCoord.x < 0.0)
        alpha = dvz_stroke_cap_alpha(fragCaps.x, -fragCoord.x, fragCoord.y, fragLineWidth);
    else if (fragCoord.x > fragLength)
        alpha = dvz_stroke_cap_alpha(
            fragCaps.y, fragCoord.x - fragLength, fragCoord.y, fragLineWidth);

    if (alpha <= 0.0)
        discard;
    vec4 linearColor = semanticColorToLinear(fragColor);
    outColor = vec4(linearColor.rgb, sceneOpaqueAlpha(linearColor.a) * alpha);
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
