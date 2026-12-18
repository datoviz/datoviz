#version 450

#include "common.glsl"
// Prefix matches DvzSceneMaterialParams; scale follows its 224-byte legacy payload.
layout(set = 1, binding = 0, std140) uniform PointDrawParams {
    vec4 legacy[14];
    vec4 sizeScale;
} pointDraw;


layout(location = 0) in vec3 inPos;
layout(location = 1) in uvec2 inIdentity;
layout(location = 2) in float inSize;
layout(location = 0) flat out uint fragId;
layout(location = 1) out float fragSize;

layout(location = 2) out float fragAlpha;
layout(location = 3) flat out vec2 fragCenter;

void main()
{
    gl_Position = transform(inPos);
    // The query MVP moves the requested sample to texel (0, 0). Some devices clip
    // points by center before rasterization. Keep the raster proxy inside the target,
    // but measure coverage against the original center and preserve depth.
    vec2 center = deviceClipToTopLeftPixel(gl_Position);
    fragCenter = viewport.rect.xy + center;
    gl_PointSize = max(inSize * pointDraw.sizeScale.x + 4.0, 1.0);
    vec2 proxy = clamp(center, vec2(0.5), viewport.rect.zw - 0.5);
    if (pointDraw.sizeScale.x == 0.0 || gl_Position.w <= 0.0 ||
        any(greaterThan(abs(center - proxy), vec2(0.5 * gl_PointSize))))
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    else if (any(notEqual(proxy, center)))
        gl_Position = topLeftPixelToDeviceClip(proxy, gl_Position);
    fragId = inIdentity.x;
    fragAlpha = uintBitsToFloat(inIdentity.y);
    fragSize = inSize * pointDraw.sizeScale.x;
}
