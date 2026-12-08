#version 450

#include "common.glsl"
#include "stroke.glsl"

layout(set = 1, binding = 0) uniform SceneMaterial {
    vec4 params;
    vec4 model;
    vec4 baseColorFactor;
    vec4 standardParams;
    vec4 emissiveRim;
    vec4 depthCue;
    vec4 depthCueColor;
    vec4 depthCueExtra;
} material;

// Storage-pulled rows (see _storage_window.h): set 1 binds one storage window of every input at
// an aligned offset, and the window-local index list gives item vertex_index >> 2, corner & 3.
// vec3 rows are read as packed floats: std430 would pad vec3 arrays to 16 bytes.
layout(std430, set = 1, binding = 5) readonly buffer SegmentStartRows { float startRows[]; };
layout(std430, set = 1, binding = 6) readonly buffer SegmentEndRows { float endRows[]; };
layout(std430, set = 1, binding = 7) readonly buffer SegmentColorRows { uint colorRows[]; };
layout(std430, set = 1, binding = 8) readonly buffer SegmentWidthRows { float widthRows[]; };

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragCoord;
layout(location = 2) out float fragLength;
layout(location = 3) out float fragLineWidth;

void main()
{
    uint item = uint(gl_VertexIndex) >> 2;
    vec3 inPositionStart =
        vec3(startRows[3u * item], startRows[3u * item + 1u], startRows[3u * item + 2u]);
    vec3 inPositionEnd = vec3(endRows[3u * item], endRows[3u * item + 1u], endRows[3u * item + 2u]);
    // Packed RGBA8 rows, matching the former R8G8B8A8_UNORM vertex attribute.
    vec4 inColor = unpackUnorm4x8(colorRows[item]);
    float inLineWidth = widthRows[item];

    vec4 startClip = transform(inPositionStart);
    vec4 endClip = transform(inPositionEnd);
    float strokeWidth = max(inLineWidth, 0.0);
    int startCap = int(round(material.params.x));
    int endCap = int(round(material.params.y));
    float lateralMarginPx = max(
        dvz_stroke_cap_clip_radius(startCap, strokeWidth),
        dvz_stroke_cap_clip_radius(endCap, strokeWidth));
    if (!dvz_stroke_clip_to_view(
            startClip, endClip, lateralMarginPx, viewport.rect.zw))
    {
        gl_Position = vec4(2.0, 2.0, 1.0, 1.0);
        fragColor = vec4(0.0);
        fragCoord = vec2(0.0);
        fragLength = 0.0;
        fragLineWidth = 0.0;
        return;
    }

    vec2 startPx = deviceClipToTopLeftPixel(startClip);
    vec2 endPx = deviceClipToTopLeftPixel(endClip);

    vec2 tangent = endPx - startPx;
    float lengthPx = length(tangent);
    if (lengthPx <= 1e-6)
        tangent = vec2(1.0, 0.0);
    else
        tangent /= lengthPx;
    vec2 normal = vec2(-tangent.y, tangent.x);

    float startExtension = dvz_stroke_cap_extension(startCap, strokeWidth);
    float endExtension = dvz_stroke_cap_extension(endCap, strokeWidth);
    float startHalfWidth = dvz_stroke_cap_half_width(startCap, strokeWidth);
    float endHalfWidth = dvz_stroke_cap_half_width(endCap, strokeWidth);
    int vertex = gl_VertexIndex & 3;
    vec2 pixel = startPx;
    vec4 clip = startClip;

    if (vertex == 0)
    {
        pixel = startPx - tangent * startExtension + normal * startHalfWidth;
        fragCoord = vec2(-startExtension, startHalfWidth);
    }
    else if (vertex == 1)
    {
        pixel = startPx - tangent * startExtension - normal * startHalfWidth;
        fragCoord = vec2(-startExtension, -startHalfWidth);
    }
    else if (vertex == 2)
    {
        pixel = endPx + tangent * endExtension - normal * endHalfWidth;
        fragCoord = vec2(lengthPx + endExtension, -endHalfWidth);
        clip = endClip;
    }
    else
    {
        pixel = endPx + tangent * endExtension + normal * endHalfWidth;
        fragCoord = vec2(lengthPx + endExtension, endHalfWidth);
        clip = endClip;
    }

    gl_Position = topLeftPixelToDeviceClip(pixel, clip);
    fragColor = inColor;
    fragLength = lengthPx;
    fragLineWidth = strokeWidth;
}
