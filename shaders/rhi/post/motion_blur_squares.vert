#version 450
// G1444 : flou de mouvement, carrés d'environ 64 pixels de côté dont au moins une tuile voisine bouge (demi-vecteur d'au moins un
// demi-pixel, le seuil de motion_blur_reconstruct.frag), au lieu d'un triangle plein écran : le reste de l'image n'est ni lu ni écrit.
// Six sommets par carré, tous au même point si rien n'y bouge. Même repère que blit.vert.
#include "motion_blur_common.glsl"

layout(set = 1, binding = 3) uniform sampler2D neighborMax;

layout(location = 0) out vec2 uv;

const ivec2 kCorners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));

void main()
{
    const ivec2 tiles = textureSize(neighborMax, 0);
    const int side = int(pc.squares.x);
    const int columns = (tiles.x + side - 1) / side;
    const int index = gl_VertexIndex / 6;
    const ivec2 square = ivec2(index % columns, index / columns);
    float longest = 0.0;
    for (int i = 0; i < side * side; ++i)
    {
        const vec2 v = texelFetch(neighborMax, min(square * side + ivec2(i % side, i / side), tiles - 1), 0).rg;
        longest = max(longest, dot(v, v));
    }
    uv = longest >= 0.25 ? vec2((square + kCorners[gl_VertexIndex % 6]) * side) * pc.params.z * pc.squares.yz : vec2(0.0);
    gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
