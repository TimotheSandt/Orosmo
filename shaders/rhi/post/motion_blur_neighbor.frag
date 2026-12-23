#version 450
// REN-20a : flou de mouvement, passe NeighborMax : le plus long des demi-vecteurs des 3×3 tuiles voisines (bords bornés ; à
// égalité, le premier dans l'ordre des lignes, comme `motionBlurNeighborMax`).
// Troisième canal (G1447) : longueur du demi-vecteur le plus court des neuf tuiles.
layout(set = 1, binding = 0) uniform sampler2D tiles;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outTile;

void main()
{
    const ivec2 size = textureSize(tiles, 0);
    const ivec2 t = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    vec2 best = vec2(0.0);
    float bestLength = 0.0;
    float shortest = 1e4;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const vec3 tile = texelFetch(tiles, clamp(t + ivec2(x, y), ivec2(0), size - 1), 0).rgb;
            const vec2 v = tile.rg;
            const float len = dot(v, v);
            shortest = min(shortest, tile.b);
            if (len > bestLength)
            {
                best = v;
                bestLength = len;
            }
        }
    }
    outTile = vec4(best, shortest, 1.0);
}
