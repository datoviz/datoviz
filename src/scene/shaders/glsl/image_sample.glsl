// Image texture bindings and Matplotlib-compatible Hanning resampling, shared by the image
// fragment shaders. Include after color.glsl.

layout(set = 1, binding = 0) uniform texture2D tex;
layout(set = 1, binding = 1) uniform sampler samp;
layout(set = 1, binding = 2) uniform TextureParams {
    vec4 params;
} textureParams;

// Agg image_filter_hanning (radius 1), as used by Matplotlib's 'hanning' interpolation.
float hanningWeight(float x)
{
    return abs(x) < 1.0 ? 0.5 + 0.5 * cos(3.14159265358979 * x) : 0.0;
}

// Resample like Agg's span_image_resample_rgba_affine with the Hanning filter, at texel position
// st with the screen-pixel gradients dx and dy in texels. The kernel radius along each texture
// axis is the screen pixel footprint in texels, clamped to at least one texel,
// so upsampling reduces to cosine interpolation between the two nearest texel centres. Edges are
// clamped and colours are averaged with premultiplied alpha, like Matplotlib's RGBA stage.
vec4 hanningResampleTexels(vec2 st, vec2 dx, vec2 dy)
{
    ivec2 size = textureSize(sampler2D(tex, samp), 0);
    vec2 scale = vec2(length(vec2(dx.x, dy.x)), length(vec2(dx.y, dy.y)));
    // Agg's scale limit (span_image_resample_affine::m_scale_limit).
    const float limit = 200.0;
    if (scale.x * scale.y > limit)
    {
        scale.x = scale.x * limit / (scale.x * scale.y);
        scale.y = scale.y * limit / (scale.x * scale.y);
    }
    scale = clamp(scale, vec2(1.0), vec2(limit));

    vec2 center = st - 0.5;
    ivec2 lo = ivec2(ceil(center - scale));
    ivec2 hi = ivec2(floor(center + scale));
    ivec2 last = size - 1;
    vec4 acc = vec4(0.0);
    float total = 0.0;
    for (int j = lo.y; j <= hi.y; j++)
    {
        float wy = hanningWeight((float(j) - center.y) / scale.y);
        int row = clamp(j, 0, last.y);
        for (int i = lo.x; i <= hi.x; i++)
        {
            float w = wy * hanningWeight((float(i) - center.x) / scale.x);
            vec4 t = texelFetch(sampler2D(tex, samp), ivec2(clamp(i, 0, last.x), row), 0);
            acc += w * vec4(t.rgb * t.a, t.a);
            total += w;
        }
    }
    acc /= max(total, 1e-12);
    if (acc.a > 0.0)
        acc.rgb /= acc.a;
    return acc;
}


vec4 hanningResample(vec2 uv)
{
    vec2 st = uv * vec2(textureSize(sampler2D(tex, samp), 0));
    return hanningResampleTexels(st, dFdx(st), dFdy(st));
}


// Hanning resampling with explicit texture-coordinate gradients per screen pixel (for mappings
// whose implicit derivatives jump, such as the angle seam of a projected image).
vec4 hanningResampleGrad(vec2 uv, vec2 duv_dx, vec2 duv_dy)
{
    vec2 size = vec2(textureSize(sampler2D(tex, samp), 0));
    return hanningResampleTexels(uv * size, duv_dx * size, duv_dy * size);
}
