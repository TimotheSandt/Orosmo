#version 450
// REN-20a : profondeur de champ, tuiles. Pour chaque tuile de `tile` × `tile` pixels de demi-résolution : CoC proche maximal (rayon
// positif, 0 sans premier plan flou).
layout(set = 1, binding = 0) uniform sampler2D setup; // demi-résolution, alpha = CoC signé

layout(push_constant) uniform Push
{
    vec4 params; // x : côté d'une tuile (pixels de demi-résolution)
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outTile;

void main()
{
    const ivec2 halfSize = textureSize(setup, 0);
    const int tile = int(pc.params.x);
    const ivec2 tiles = (halfSize + tile - 1) / tile;
    const ivec2 t = clamp(ivec2(uv * vec2(tiles)), ivec2(0), tiles - 1);
    float nearMax = 0.0;
    for (int y = 0; y < tile; ++y)
    {
        for (int x = 0; x < tile; ++x)
        {
            const ivec2 q = t * tile + ivec2(x, y);
            if (all(lessThan(q, halfSize)))
            {
                nearMax = max(nearMax, -texelFetch(setup, q, 0).a);
            }
        }
    }
    outTile = vec4(nearMax, 0.0, 0.0, 1.0);
}
