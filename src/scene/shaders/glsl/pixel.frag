#version 450

#include "color.glsl"
#include "surface_depth.glsl"

layout(location = 0) in vec4 fragColor;
layout(location = 0) out vec4 outColor;

#include "polar_clip.glsl"

void main() {
    outColor = semanticColorToLinear(fragColor);
    outColor.a = sceneOpaqueAlpha(outColor.a);
#ifdef DVZ_SURFACE_DEPTH_OUTPUT
    writeSurfaceDepthFromDevice();
#endif
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl). The test runs
    // last, after every derivative and implicit-LOD sample (PA5).
    DVZ_POLAR_CLIP_FRAGMENT();
}
