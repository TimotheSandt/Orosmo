#version 450
// REN-20a : profondeur de champ, tuiles de 8 × 8 pixels de demi-résolution. Sorties (G1441) :
//   0. rgb : couleur maximale, a : CoC signé minimal (le plus proche ; négatif : premier plan flou) ;
//   1. rgb : couleur minimale, a : CoC signé maximal.
// Deux passes : params.w = 0 (« tiles-x »), huit pixels d'une ligne de la demi-résolution ; params.w = 1 (« tiles »), huit lignes du
// résultat précédent.
#include "dof_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D sourceHigh; // demi-résolution (alpha = CoC signé), ou bornes hautes d'une ligne
layout(set = 1, binding = 1) uniform sampler2D sourceLow;  // seconde passe seulement : bornes basses d'une ligne

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outHigh;
layout(location = 1) out vec4 outLow;

const int kTile = 8; // DepthOfFieldFeature::kTileSize ; constante : boucle déroulée, les huit lectures partent ensemble

void main()
{
    const bool rows = pc.params.w < 0.5;
    const ivec2 size = textureSize(sourceHigh, 0);
    const ivec2 along = rows ? ivec2(1, 0) : ivec2(0, 1);
    const ivec2 target = rows ? ivec2((size.x + kTile - 1) / kTile, size.y) : ivec2(size.x, (size.y + kTile - 1) / kTile);
    const ivec2 first = clamp(ivec2(uv * vec2(target)), ivec2(0), target - 1) * (along * (kTile - 1) + 1);
    vec4 high = vec4(0.0, 0.0, 0.0, 1e4);
    vec4 low = vec4(1e4, 1e4, 1e4, -1e4);
    for (int i = 0; i < kTile; ++i)
    {
        const ivec2 q = min(first + along * i, size - 1); // au bord : le dernier pixel, relu
        const vec4 h = texelFetch(sourceHigh, q, 0);
        const vec4 l = rows ? h : texelFetch(sourceLow, q, 0);
        high = vec4(max(high.rgb, h.rgb), min(high.a, h.a));
        low = vec4(min(low.rgb, l.rgb), max(low.a, l.a));
    }
    outHigh = high;
    outLow = low;
}
