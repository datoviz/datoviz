#version 450

layout(location = 0) flat in uint fragId;
layout(location = 1) in float fragSize;
layout(location = 0) out uint outId;

layout(location = 3) flat in vec2 fragCenter;
layout(location = 2) in float fragAlpha;

void main()
{
    if (!(fragAlpha > 0.0) || isinf(fragAlpha) || fragId == 0u)
        discard;
    if (!(distance(gl_FragCoord.xy, fragCenter) <= 0.5 * max(fragSize, 0.0)))
        discard;
    outId = fragId;
}
