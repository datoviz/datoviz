const int DVZ_STROKE_CAP_NONE = 0;
const int DVZ_STROKE_CAP_TRIANGLE_OUT = 3;
const int DVZ_STROKE_CAP_BUTT = 5;

const float DVZ_STROKE_CLIP_EPS = 1e-5;

/* Half width, in pixels, of the antialiasing ramp of every line coverage: alpha falls from 1 to
 * 0 between distance -DVZ_STROKE_AA_HALF and +DVZ_STROKE_AA_HALF from the edge. The ramp is one
 * pixel wide, close to the area coverage of a one-pixel box filter, so a pixel-snapped line one
 * or two pixels wide covers whole rows. The half-coverage contour stays on the edge.
 */
#ifndef DVZ_STROKE_FILTER_WIDTH
#define DVZ_STROKE_FILTER_WIDTH 1.0
#endif
#define DVZ_STROKE_AA_HALF (0.5 * DVZ_STROKE_FILTER_WIDTH)


/* Strokes narrower than one pixel. Their two edge ramps would overlap, the inner end of each ramp
 * would fold at the centreline, and the ink of a pixel column would depend on the sub-pixel
 * position of the line (0.55 to 0.94 for a 0.69 px line). A sub-pixel stroke is therefore shaded
 * as its authored shape dilated across the line to one pixel, and its coverage is scaled by its
 * width: a column then sums to the width at any phase, and no pixel exceeds it. Caps keep their
 * authored shape and reach along the line. Strokes at least one pixel wide are unchanged.
 */
float dvz_stroke_ramp_width(float lineWidth)
{
    return max(lineWidth, DVZ_STROKE_FILTER_WIDTH);
}


float dvz_stroke_width_opacity(float lineWidth)
{
    return clamp(lineWidth / DVZ_STROKE_FILTER_WIDTH, 0.0, 1.0);
}


/* Dilation across the line, on each side, from the authored to the ramp width. An authored cap
 * distance evaluated at max(|across| - dilation, 0) is the distance to that cap dilated across the
 * line, which meets the body at the ramp width.
 */
float dvz_stroke_ramp_dilation(float lineWidth)
{
    return 0.5 * (dvz_stroke_ramp_width(lineWidth) - max(lineWidth, 0.0));
}


/* Screen-space stroking projects its endpoints through
 * deviceClipToTopLeftPixel(), which divides by max(abs(w), 1e-6). That abs()
 * does not clip a vertex behind the camera, it mirrors it through the viewport
 * centre, and the quad built from that pixel then stretches across the view.
 * Every stroke shader therefore clips its segment in clip space first.
 */
bool dvz_stroke_clip_plane(
    inout vec4 startClip, inout vec4 endClip, float startDist, float endDist)
{
    if (startDist < 0.0 && endDist < 0.0)
        return false;
    if (startDist < 0.0 || endDist < 0.0)
    {
        float t = startDist / (startDist - endDist);
        vec4 clipped = mix(startClip, endClip, clamp(t, 0.0, 1.0));
        if (startDist < 0.0)
            startClip = clipped;
        else
            endClip = clipped;
    }
    return true;
}


/* Clip against the near plane alone. Join neighbours use this: they only supply
 * a direction, and the side planes would slide them along their own segment and
 * bend the join away from the geometry it belongs to.
 */
bool dvz_stroke_clip_near(inout vec4 startClip, inout vec4 endClip)
{
    return dvz_stroke_clip_plane(
        startClip, endClip, startClip.w - DVZ_STROKE_CLIP_EPS,
        endClip.w - DVZ_STROKE_CLIP_EPS);
}


bool dvz_stroke_clip_to_view(
    inout vec4 startClip, inout vec4 endClip, float lateralMarginPx, vec2 viewportSize)
{
    if (!dvz_stroke_clip_near(startClip, endClip))
        return false;
    // The centerline is not the rendered primitive. Expand only the lateral
    // planes by the screen-space footprint so a visible stroke or cap is not
    // rejected before its analytic quad is built.
    vec2 lateralMarginNdc =
        2.0 * max(lateralMarginPx, 0.0) / max(viewportSize, vec2(1.0));
    if (!dvz_stroke_clip_plane(
            startClip, endClip, startClip.x + (1.0 + lateralMarginNdc.x) * startClip.w,
            endClip.x + (1.0 + lateralMarginNdc.x) * endClip.w))
        return false;
    if (!dvz_stroke_clip_plane(
            startClip, endClip, (1.0 + lateralMarginNdc.x) * startClip.w - startClip.x,
            (1.0 + lateralMarginNdc.x) * endClip.w - endClip.x))
        return false;
    if (!dvz_stroke_clip_plane(
            startClip, endClip, startClip.y + (1.0 + lateralMarginNdc.y) * startClip.w,
            endClip.y + (1.0 + lateralMarginNdc.y) * endClip.w))
        return false;
    if (!dvz_stroke_clip_plane(
            startClip, endClip, (1.0 + lateralMarginNdc.y) * startClip.w - startClip.y,
            (1.0 + lateralMarginNdc.y) * endClip.w - endClip.y))
        return false;
    if (!dvz_stroke_clip_plane(startClip, endClip, startClip.z, endClip.z))
        return false;
    return dvz_stroke_clip_plane(
        startClip, endClip, startClip.w - startClip.z, endClip.w - endClip.z);
}


float dvz_stroke_alpha(float distance, float lineWidth)
{
    float halfWidth = dvz_stroke_ramp_width(lineWidth) * 0.5;
    return dvz_stroke_width_opacity(lineWidth) *
           (1.0 - smoothstep(
                      halfWidth - DVZ_STROKE_AA_HALF, halfWidth + DVZ_STROKE_AA_HALF,
                      abs(distance)));
}


float dvz_stroke_outer_half_width(float lineWidth)
{
    // Quad margin beyond the half width: covers the antialiasing ramp with room to spare.
    float margin = 1.5;
    return max(lineWidth, 0.0) * 0.5 + margin;
}


float dvz_stroke_triangle_head_length(float lineWidth)
{
    return max(max(lineWidth, 0.0) * 3.0, dvz_stroke_outer_half_width(lineWidth));
}


float dvz_stroke_triangle_head_half_width(float lineWidth)
{
    return max(max(lineWidth, 0.0) * 1.5, dvz_stroke_outer_half_width(lineWidth));
}


float dvz_stroke_cap_extension(int capType, float lineWidth)
{
    if (capType == DVZ_STROKE_CAP_NONE || capType == DVZ_STROKE_CAP_BUTT)
        return 0.0;
    if (capType == DVZ_STROKE_CAP_TRIANGLE_OUT)
        return dvz_stroke_triangle_head_length(lineWidth) + 1.0;
    return dvz_stroke_outer_half_width(lineWidth);
}


float dvz_stroke_cap_half_width(int capType, float lineWidth)
{
    if (capType == DVZ_STROKE_CAP_TRIANGLE_OUT)
        return dvz_stroke_triangle_head_half_width(lineWidth) + 1.0;
    return dvz_stroke_outer_half_width(lineWidth);
}


float dvz_stroke_cap_clip_radius(int capType, float lineWidth)
{
    float extension = dvz_stroke_cap_extension(capType, lineWidth);
    float halfWidth = dvz_stroke_cap_half_width(capType, lineWidth);
    return length(vec2(extension, halfWidth));
}


float dvz_stroke_miter_length_limit(float lineWidth, float miterLimit)
{
    float halfWidth = dvz_stroke_outer_half_width(lineWidth);
    return max(max(miterLimit, 1.0) * (max(lineWidth, 0.0) * 0.5) + 2.0, halfWidth);
}


float dvz_stroke_cap_distance(int capType, float dx, float dy, float lineWidth)
{
    // Cap geometry, not antialiasing: flat caps reach one pixel past the endpoint.
    float capReach = 1.0;
    float halfWidth = max(lineWidth, 0.0) * 0.5;
    float t = max(halfWidth - capReach, 0.0);
    float x = abs(dx);
    float y = abs(dy);

    if (capType == 0)
        return 1e6;
    if (capType == 1)
        return length(vec2(x, y));
    if (capType == 2)
        return max(y, t + x - y);
    if (capType == 4)
        return max(x, y);
    if (capType == 5)
        return max(x + t, y);
    return max(x + t, y);
}


float dvz_stroke_triangle_out_alpha(float dx, float dy, float lineWidth)
{
    float x = max(dx, 0.0);
    float y = abs(dy);
    float lengthPx = dvz_stroke_triangle_head_length(lineWidth);
    float halfWidth = dvz_stroke_triangle_head_half_width(lineWidth);
    float scale = min(lengthPx, halfWidth);
    float edgeDistance = (x / max(lengthPx, 1e-6) + y / max(halfWidth, 1e-6) - 1.0) * scale;
    float tipDistance = x - lengthPx;
    float distance = max(edgeDistance, tipDistance);
    return 1.0 - smoothstep(-DVZ_STROKE_AA_HALF, DVZ_STROKE_AA_HALF, distance);
}


float dvz_stroke_cap_alpha(int capType, float dx, float dy, float lineWidth)
{
    if (capType == DVZ_STROKE_CAP_TRIANGLE_OUT)
        return dvz_stroke_triangle_out_alpha(dx, dy, lineWidth);
    float dilation = dvz_stroke_ramp_dilation(lineWidth);
    float across = max(abs(dy) - dilation, 0.0);
    return dvz_stroke_alpha(
        dvz_stroke_cap_distance(capType, dx, across, lineWidth) + dilation, lineWidth);
}
