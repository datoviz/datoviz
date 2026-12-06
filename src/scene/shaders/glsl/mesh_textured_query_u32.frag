#version 450

#include "scene_material.glsl"
#include "scene_alpha.glsl"

/*
 * Textured-mesh identity query fragment stage (RC4 scientific 3D, decisions D03/D04).
 *
 * A fragment carries identity and depth only where rendering covers it: the effective alpha is
 * texture x vertex x material, exactly as in mesh_textured.frag, and sceneAlphaCovered() rejects
 * zero alpha and, in mask mode, alpha below the cutoff (equality is covered).
 */

layout(set = 1, binding = 1) uniform texture2D tex;
layout(set = 1, binding = 2) uniform sampler samp;
layout(set = 1, binding = 3) uniform TextureParams {
    vec4 params;
} textureParams;

layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec2 fragUV;
layout(location = 2) in float fragVertexAlpha;
layout(location = 3) in vec3 fragWorldPos;
layout(location = 4) in vec3 fragCameraPos;
layout(location = 5) flat in uint fragId;

layout(location = 0) out uint outId;

void main()
{
    vec4 texel = sampledTextureColorToLinear(
        texture(sampler2D(tex, samp), fragUV), textureParams.params);
    vec4 base = vec4(texel.rgb, texel.a * clamp(fragVertexAlpha, 0.0, 1.0));
    float alpha =
        evaluateSceneMaterialLinearItem(base, fragNormal, fragWorldPos, fragCameraPos).a;
    // ID zero marks content that renders nothing (transparent or hidden); it never occludes.
    if (fragId == 0u || !sceneAlphaCovered(alpha))
        discard;
    outId = fragId;
}
