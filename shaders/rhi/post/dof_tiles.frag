#version 450
// REN-20a : profondeur de champ, tuiles de `tile` × `tile` pixels de demi-résolution. Sorties (G1441) :
//   0. rgb : couleur maximale, a : CoC signé minimal (le plus proche ; négatif : premier plan flou) ;
//   1. rgb : couleur minimale, a : CoC signé maximal.
#include "dof_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D setup; // demi-résolution, alpha = CoC signé

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outHigh;
layout(location = 1) out vec4 outLow;

void main()
{
    const ivec2 halfSize = textureSize(setup, 0);
    const int tile = int(pc.params.y);
    const ivec2 tiles = (halfSize + tile - 1) / tile;
    const ivec2 t = clamp(ivec2(uv * vec2(tiles)), ivec2(0), tiles - 1);
    vec4 high = vec4(0.0, 0.0, 0.0, -1e4);
    vec4 low = vec4(1e4);
    for (int y = 0; y < tile; ++y)
    {
        for (int x = 0; x < tile; ++x)
        {
            const vec4 s = texelFetch(setup, min(t * tile + ivec2(x, y), halfSize - 1), 0); // au bord : le dernier pixel, relu
            high = max(high, s);
            low = min(low, s);
        }
    }
    outHigh = vec4(high.rgb, low.a);
    outLow = vec4(low.rgb, high.a);
}
