#version 450

#include "common.glsl"

/*
 * Textured-mesh identity query vertex stage (RC4 scientific 3D, decision D03).
 *
 * Mirrors mesh_textured.vert, with the query layout: location 1 carries the flat u32 identity
 * token and location 2 packs the normal with the vertex color alpha in w, so the fragment stage
 * can evaluate the same texture x vertex x material coverage as rendering.
 */

layout(location = 0) in vec3 inPos;
layout(location = 1) in uint inId;
layout(location = 2) in vec4 inNormalAlpha;
layout(location = 3) in vec2 inUV;

layout(location = 0) out vec3 fragNormal;
layout(location = 1) out vec2 fragUV;
layout(location = 2) out float fragVertexAlpha;
layout(location = 3) out vec3 fragWorldPos;
layout(location = 4) out vec3 fragCameraPos;
layout(location = 5) flat out uint fragId;

void main()
{
    vec4 world = mvp.model * vec4(inPos, 1.0);
    gl_Position = transform(inPos);
    fragNormal = transpose(inverse(mat3(mvp.model))) * inNormalAlpha.xyz;
    fragUV = inUV;
    fragVertexAlpha = inNormalAlpha.w;
    fragWorldPos = world.xyz;
    fragCameraPos = (inverse(mvp.view) * vec4(0, 0, 0, 1)).xyz;
    fragId = inId;
}
