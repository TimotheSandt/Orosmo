#version 450
// REN-20a : flou de mouvement (McGuire et al. 2012), passe TileMax : demi-vecteur de flou le plus long de chaque tuile de K × K pixels
// (à égalité, le premier dans l'ordre des lignes, comme la référence CPU `motionBlurTileMax`).
// G1444 : en une passe, quatre pixels par lecture (textureGather), au lieu d'une ligne puis d'une colonne, pixel par pixel.
#include "camera_effects_common.glsl"
#include "motion_blur_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D motionTexture; // AOV motion (RG16F)

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outTile;

const ivec4 kColumn = ivec4(0, 1, 1, 0); // place des quatre pixels de textureGather dans leur carré
const ivec4 kRow = ivec4(1, 1, 0, 0);

void main()
{
    const ivec2 size = textureSize(motionTexture, 0);
    const int k = int(pc.params.z);
    const ivec2 tiles = (size + k - 1) / k;
    const ivec2 first = clamp(ivec2(uv * vec2(tiles)), ivec2(0), tiles - 1) * k;
    const ivec2 count = min(ivec2(k), size - first); // pixels de la tuile dans l'image
    vec2 best = vec2(0.0);
    float bestLength = 0.0;
    int bestOrder = 0;
    for (int y = 0; y < count.y; y += 2)
    {
        for (int x = 0; x < count.x; x += 2)
        {
            const vec2 corner = vec2(first + ivec2(x, y) + 1) / vec2(size);
            const vec4 mx = textureGather(motionTexture, corner, 0);
            const vec4 my = textureGather(motionTexture, corner, 1);
            for (int i = 0; i < 4; ++i)
            {
                const ivec2 at = ivec2(x, y) + ivec2(kColumn[i], kRow[i]);
                const vec2 v = motionBlurHalfVector(vec2(mx[i], my[i]), vec2(size), pc.params.x, pc.params.y);
                const float len = dot(v, v);
                const int order = at.y * k + at.x;
                if (all(lessThan(at, count)) && (len > bestLength || (len == bestLength && order < bestOrder)))
                {
                    best = v;
                    bestLength = len;
                    bestOrder = order;
                }
            }
        }
    }
    outTile = vec4(best, 0.0, 1.0);
}
