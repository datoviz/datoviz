// Polar clip (ARCH-POLAR-1 option B): DATA draws on a POLAR panel discard the fragments outside
// the drawn annular sector. Only the polar fragment variants include this file, through a
// `//#polar-include` line. In the fragments, lines starting with `//#polar ` are code in polar
// variants and are removed from the others. `//#polar-decl ` lines declare the extended viewport
// for shaders without common.wgsl. See polar_clip.glsl for the uniform layout.

//#polar-decl struct Viewport {
//#polar-decl     rect: vec4f,
//#polar-decl     polar_affine: vec4f,
//#polar-decl     polar_offset: vec4f,
//#polar-decl     polar_sector: vec4f,
//#polar-decl }
//#polar-decl @group(0) @binding(1) var<uniform> viewport: Viewport;

fn dvz_polar_inside(frag_coord: vec2f) -> bool {
    let uv = vec2f(dot(viewport.polar_affine.xy, frag_coord),
                   dot(viewport.polar_affine.zw, frag_coord)) +
             viewport.polar_offset.xy;
    let rho = length(uv);
    if (rho < viewport.polar_offset.z || rho > viewport.polar_offset.w) {
        return false;
    }
    if (viewport.polar_sector.z > 0.5) {
        return true;
    }
    let two_pi = 6.283185307179586;
    let a = atan2(uv.y, uv.x) - viewport.polar_sector.x;
    let d = a - two_pi * floor(a / two_pi);
    return d <= viewport.polar_sector.y;
}
