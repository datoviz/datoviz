/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/* Polar clip (ARCH-POLAR-1 option B): DATA draws on a POLAR panel discard the fragments outside
 * the drawn annular sector. Only the DVZ_POLAR_CLIP fragment variants test it; the other variants
 * compile to nothing here. Include it after common.glsl when a shader includes both.
 *
 * The polar draw binds an extended viewport uniform (64 bytes):
 *   rect          raster viewport x, y, width, height (attachment pixels)
 *   polarAffine   attachment pixel -> projected plane (u, v), linear part (m00, m01, m10, m11)
 *   polarOffset   (t0, t1, rho_in, rho_view): (u, v) translation and drawn radius range
 *   polarSector   (theta0, extent, full, 0): angle range in the projected plane
 */

#ifndef DVZ_POLAR_CLIP_GLSL
#define DVZ_POLAR_CLIP_GLSL

#ifdef DVZ_POLAR_CLIP

#ifndef DVZ_COMMON_GLSL
layout(set = 0, binding = 1) uniform Viewport {
    vec4 rect;
    vec4 polarAffine;
    vec4 polarOffset;
    vec4 polarSector;
} viewport;
#endif

bool dvzPolarInside(vec2 fragCoord)
{
    vec2 uv = vec2(dot(viewport.polarAffine.xy, fragCoord),
                   dot(viewport.polarAffine.zw, fragCoord)) +
              viewport.polarOffset.xy;
    float rho = length(uv);
    if (rho < viewport.polarOffset.z || rho > viewport.polarOffset.w)
        return false;
    if (viewport.polarSector.z > 0.5)
        return true;
    float d = mod(atan(uv.y, uv.x) - viewport.polarSector.x, 6.283185307179586);
    return d <= viewport.polarSector.y;
}

#define DVZ_POLAR_CLIP_FRAGMENT()                                                                  \
    if (!dvzPolarInside(gl_FragCoord.xy))                                                          \
    discard

#else

#define DVZ_POLAR_CLIP_FRAGMENT()

#endif

#endif
