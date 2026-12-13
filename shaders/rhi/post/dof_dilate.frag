#version 450
// REN-20a : profondeur de champ, extension des tuiles : maximum sur les (2r + 1)² tuiles voisines, r = ⌈rayon maximal / 16⌉ (une
// tuile couvre 16 pixels de rendu) : un premier plan flou atteint tous les pixels de son disque.
layout(set = 1, binding = 0) uniform sampler2D tiles;

layout(push_constant) uniform Push
{
    vec4 params; // x : r (tuiles)
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outTile;

void main()
{
    const ivec2 size = textureSize(tiles, 0);
    const ivec2 t = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    const int r = int(pc.params.x);
    float m = 0.0;
    for (int y = -r; y <= r; ++y)
    {
        for (int x = -r; x <= r; ++x)
        {
            m = max(m, texelFetch(tiles, clamp(t + ivec2(x, y), ivec2(0), size - 1), 0).r);
        }
    }
    outTile = vec4(m, 0.0, 0.0, 1.0);
}
