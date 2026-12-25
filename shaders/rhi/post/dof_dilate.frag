#version 450
// REN-20a : profondeur de champ, extension des tuiles : maximum sur les (2r + 1)² tuiles voisines, r = ⌈rayon maximal / 16⌉ (une
// tuile couvre 16 pixels de rendu) : un premier plan flou atteint tous les pixels de son disque.
// Sorties : r : CoC proche maximal du voisinage ; g : classe (G1441) ; ba : CoC signé minimal et maximal de la tuile et des huit voisines.
// Un champ proche ne recouvre un pixel que si son rayon dépasse 1, et un pixel ne prend son propre champ que si son |CoC| dépasse 1
// (dof_gather.frag, dof_composite.frag) : sans l'un ni l'autre, la tuile est nette. Si toutes les couleurs à portée du disque sont
// égales à 1/128 près, leur moyenne est celle du pixel (moins d'un niveau sur 255 d'écart) : inutile de les lire.
#include "dof_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D tileHigh; // couleur maximale, CoC signé minimal
layout(set = 1, binding = 1) uniform sampler2D tileLow;  // couleur minimale, CoC signé maximal

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outTile;

void main()
{
    const ivec2 size = textureSize(tileHigh, 0);
    const ivec2 t = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    const int r = max(int(pc.params.z), 1);
    float nearMax = 0.0;
    vec3 high = vec3(0.0);
    vec3 low = vec3(1e30);
    vec2 around = vec2(1e4, -1e4); // CoC signés minimal et maximal de la tuile et des huit voisines
    float own = 0.0;               // plus grand |CoC| de la tuile
    for (int y = -r; y <= r; ++y)
    {
        for (int x = -r; x <= r; ++x)
        {
            const ivec2 q = clamp(t + ivec2(x, y), ivec2(0), size - 1);
            const vec4 h = texelFetch(tileHigh, q, 0);
            const vec4 l = texelFetch(tileLow, q, 0);
            nearMax = max(nearMax, -h.a);
            high = max(high, h.rgb);
            low = min(low, l.rgb);
            if (max(abs(x), abs(y)) <= 1)
            {
                around = vec2(min(around.x, h.a), max(around.y, l.a));
                own = x == 0 && y == 0 ? max(-h.a, l.a) : own;
            }
        }
    }
    float tileClass = max(-around.x, around.y) > 1.0 ? kDofBorder : kDofSharp;
    if (nearMax > 1.0 || own > 1.0)
    {
        tileClass = all(lessThanEqual(high - low, high / 128.0)) ? kDofFlat : kDofBlurred;
    }
    outTile = vec4(nearMax, tileClass, around);
}
