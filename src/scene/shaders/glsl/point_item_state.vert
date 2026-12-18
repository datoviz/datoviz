#version 450

#include "common.glsl"
// Prefix matches DvzSceneMaterialParams; scale follows its 224-byte legacy payload.
layout(set = 1, binding = 0, std140) uniform PointDrawParams {
    vec4 legacy[14];
    vec4 sizeScale;
} pointDraw;

#include "item_state_style.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in float inSize;
layout(location = 5) in uint inItemState;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec3 fragCue;
layout(location = 2) out float fragSize;

void main()
{
    vec4 world = mvp.model * vec4(inPos, 1.0);
    vec4 tr = transform(inPos);
    float size = applyItemStateScale(inSize * pointDraw.sizeScale.x, inItemState);
    gl_Position = tr;
    if (pointDraw.sizeScale.x == 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    gl_PointSize = max(size + 4.0, 1.0);
    fragColor = applyItemStateColor(inColor, inItemState);
    fragCue = vec3(
        tr.z / max(abs(tr.w), 1e-6),
        length((mvp.view * world).xyz),
        length(world.xyz));
    fragSize = size;
}
