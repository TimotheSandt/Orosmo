#version 450
// REN-20a : flou de mouvement (McGuire et al. 2012), passe TileMax en deux temps séparables. Demi-vecteur de flou le plus long de
// chaque tuile de K × K pixels (à égalité, le premier dans l'ordre des lignes, comme la référence CPU `motionBlurTileMax`) :
//   - params.w = 0 (« tiles-x ») : cible de ⌈largeur / K⌉ × hauteur, chaque texel réduit K pixels d'une ligne de l'AOV motion ;
//   - params.w = 1 (« tiles ») : cible de ⌈largeur / K⌉ × ⌈hauteur / K⌉, chaque texel réduit K lignes du résultat précédent.
#include "camera_effects_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D source; // AOV motion (RG16F) ou demi-vecteurs réduits en x (RG16F)

layout(push_constant) uniform Push
{
    vec4 params; // x : shutter, y : longueur maximale (pixels), z : K, w : 0 = réduction en x depuis l'AOV, 1 = réduction en y
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outTile;

void main()
{
    const ivec2 size = textureSize(source, 0);
    const int k = int(pc.params.z);
    const bool vertical = pc.params.w > 0.5;
    const ivec2 target = vertical ? ivec2(size.x, (size.y + k - 1) / k) : ivec2((size.x + k - 1) / k, size.y);
    const ivec2 t = clamp(ivec2(uv * vec2(target)), ivec2(0), target - 1);
    const ivec2 stride = vertical ? ivec2(0, 1) : ivec2(1, 0);
    const ivec2 first = vertical ? ivec2(t.x, t.y * k) : ivec2(t.x * k, t.y);
    vec2 best = vec2(0.0);
    float bestLength = 0.0;
    for (int i = 0; i < k; ++i)
    {
        const ivec2 q = first + stride * i;
        if (all(lessThan(q, size)))
        {
            const vec2 texel = texelFetch(source, q, 0).rg;
            const vec2 v = vertical ? texel : motionBlurHalfVector(texel, vec2(size), pc.params.x, pc.params.y);
            const float len = dot(v, v);
            if (len > bestLength)
            {
                best = v;
                bestLength = len;
            }
        }
    }
    outTile = vec4(best, 0.0, 1.0);
}
