#version 450
// REN-20a : flou de mouvement (McGuire et al. 2012), passe TileMax en deux temps séparables. Demi-vecteur de flou le plus long de
// chaque tuile de K × K pixels (à égalité, le premier dans l'ordre des lignes, comme la référence CPU `motionBlurTileMax`) :
//   - squares.w = 0 (« tiles-x ») : cible de ⌈largeur / K⌉ × hauteur, chaque texel réduit K pixels d'une ligne de l'AOV motion ;
//   - squares.w = 1 (« tiles ») : cible de ⌈largeur / K⌉ × ⌈hauteur / K⌉, chaque texel réduit K lignes du résultat précédent.
// Troisième canal (G1447) : longueur du demi-vecteur le plus court de la tuile.
#include "camera_effects_common.glsl"
#include "motion_blur_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D source; // AOV motion (RG16F) ou réduction en x (RGBA16F)

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outTile;

void main()
{
    const ivec2 size = textureSize(source, 0);
    const int k = int(pc.params.z);
    const bool vertical = pc.squares.w > 0.5;
    const ivec2 target = vertical ? ivec2(size.x, (size.y + k - 1) / k) : ivec2((size.x + k - 1) / k, size.y);
    const ivec2 t = clamp(ivec2(uv * vec2(target)), ivec2(0), target - 1);
    const ivec2 stride = vertical ? ivec2(0, 1) : ivec2(1, 0);
    const ivec2 first = vertical ? ivec2(t.x, t.y * k) : ivec2(t.x * k, t.y);
    vec2 best = vec2(0.0);
    float bestLength = 0.0;
    float shortest = 1e4; // au carré
    for (int i = 0; i < k; ++i)
    {
        const ivec2 q = first + stride * i;
        if (all(lessThan(q, size)))
        {
            const vec3 texel = texelFetch(source, q, 0).rgb;
            const vec2 v = vertical ? texel.rg : motionBlurHalfVector(texel.rg, vec2(size), pc.params.x, pc.params.y);
            const float len = dot(v, v);
            shortest = min(shortest, vertical ? texel.b * texel.b : len);
            if (len > bestLength)
            {
                best = v;
                bestLength = len;
            }
        }
    }
    outTile = vec4(best, sqrt(shortest), 1.0);
}
