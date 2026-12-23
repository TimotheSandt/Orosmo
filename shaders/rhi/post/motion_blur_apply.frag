#version 450
// G1444 : flou de mouvement, carrés reconstruits remis dans la scène (motion_blur_squares.vert).
layout(set = 1, binding = 0) uniform sampler2D blurred;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

void main()
{
    const ivec2 size = textureSize(blurred, 0);
    outColor = texelFetch(blurred, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0);
}
