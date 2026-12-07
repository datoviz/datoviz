#ifndef DVZ_SCENE_ALPHA_GLSL
#define DVZ_SCENE_ALPHA_GLSL

/*
 * Shared effective-alpha validity contract.
 *
 * Requires the SceneMaterial uniform from scene_material.glsl:
 *   material.model.z  alpha-mask cutoff in [0, 1] (default 0.5)
 *   material.model.w  1.0 when the visual alpha mode is DVZ_ALPHA_MASK, 0.0 otherwise
 *
 * Zero or negative effective alpha never contributes color, depth or identity. In mask mode a
 * fragment survives when alpha >= cutoff (equality retained) and is then treated as opaque.
 */

bool sceneAlphaMaskEnabled()
{
    return material.model.w > 0.5;
}

float sceneAlphaMaskCutoff()
{
    return clamp(material.model.z, 0.0, 1.0);
}

// Return whether a fragment with this effective alpha contributes to color/depth/identity.
bool sceneAlphaCovered(float alpha)
{
    if (!(alpha > 0.0))
        return false;
    if (sceneAlphaMaskEnabled() && alpha < sceneAlphaMaskCutoff())
        return false;
    return true;
}

// Return the alpha written by a covered fragment: 1 in mask mode, unchanged otherwise.
// Transparent output (DVZ_OPAQUE_ALPHA_ONE) writes 1 for every covered OPAQUE fragment too.
float sceneAlphaOutput(float alpha)
{
#ifdef DVZ_OPAQUE_ALPHA_ONE
    return 1.0;
#else
    return sceneAlphaMaskEnabled() ? 1.0 : clamp(alpha, 0.0, 1.0);
#endif
}

#endif
