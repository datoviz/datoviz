#version 450

layout(location = 0) flat in uint fragId;
layout(location = 1) flat in float fragAlpha;
layout(location = 2) flat in vec2 fragCenter;
layout(location = 3) flat in float fragRadius;

layout(location = 0) out uint outId;

void main()
{
    if (fragId == 0u || !(fragAlpha > 0.0) || isinf(fragAlpha))
        discard;
    if (!(distance(gl_FragCoord.xy, fragCenter) <= fragRadius))
        discard;
    outId = fragId;
}
