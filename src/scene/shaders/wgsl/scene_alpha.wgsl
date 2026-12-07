// Shared effective-alpha validity contract.
//
// Requires the SceneMaterial uniform from scene_material.wgsl:
//   material.model.z  alpha-mask cutoff in [0, 1] (default 0.5)
//   material.model.w  1.0 when the visual alpha mode is DVZ_ALPHA_MASK, 0.0 otherwise
//
// Zero or negative effective alpha never contributes color, depth or identity. In mask mode a
// fragment survives when alpha >= cutoff (equality retained) and is then treated as opaque.

fn scene_alpha_mask_enabled() -> bool {
    return material.model.w > 0.5;
}

fn scene_alpha_mask_cutoff() -> f32 {
    return clamp(material.model.z, 0.0, 1.0);
}

fn scene_alpha_covered(alpha: f32) -> bool {
    if (!(alpha > 0.0)) {
        return false;
    }
    if (scene_alpha_mask_enabled() && alpha < scene_alpha_mask_cutoff()) {
        return false;
    }
    return true;
}

fn scene_alpha_output(alpha: f32) -> f32 {
    // Transparent output writes 1 for every covered OPAQUE fragment too.
    if (DVZ_OPAQUE_ALPHA_ONE || scene_alpha_mask_enabled()) {
        return 1.0;
    }
    return clamp(alpha, 0.0, 1.0);
}
