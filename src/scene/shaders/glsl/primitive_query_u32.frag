#version 450

layout(location = 0) flat in uint fragId;
layout(location = 0) out uint outId;

void main()
{
    // ID zero marks content that renders nothing (transparent or hidden); it never occludes.
    if (fragId == 0u)
        discard;
    outId = fragId;
}
