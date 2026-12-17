#version 450
void main()
{
    vec2 p[3] = vec2[](vec2(-1, -1), vec2(3, -1), vec2(-1, 3));
    vec2 position = p[gl_VertexIndex];
    gl_Position = vec4(position, 0, 1);
}
