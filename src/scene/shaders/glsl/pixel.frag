#version 450

#include "color.glsl"
#include "surface_depth.glsl"

layout(location = 0) in vec4 fragColor;
layout(location = 0) out vec4 outColor;

#include "polar_clip.glsl"

void main() {
    // Polar clip variants discard outside the drawn sector (polar_clip.glsl).
    DVZ_POLAR_CLIP_FRAGMENT();
    outColor = semanticColorToLinear(fragColor);
    outColor.a = sceneOpaqueAlpha(outColor.a);
#ifdef DVZ_SURFACE_DEPTH_OUTPUT
    writeSurfaceDepthFromDevice();
#endif
}
