#version 450
// G1441 : profondeur de champ, carrés de 64 × 64 pixels de rendu dont au moins une tuile est floue (dof_dilate.frag), au lieu d'un
// triangle plein écran : une partie nette de l'image n'est parcourue ni par dof_gather.frag ni par dof_composite.frag. Un carré réunit
// 4 × 4 tuiles (plus petit, les bords de ses deux triangles laissent trop de groupes de pixels à moitié vides). Six sommets par carré,
// tous au même point si rien n'y est flou. Même repère que blit.vert. OROSMO_DOF_REACH (dof_composite.frag seulement) : `reach` et
// `even`, bornes de tout le carré, qui lui épargnent des lectures. OROSMO_DOF_REPLACE (G1493) : tous les carrés, `sharp` dit ceux où
// l'image ne change pas.
#include "dof_common.glsl"

layout(set = 1, binding = 4) uniform sampler2D tileClasses; // dof_dilate.frag

layout(location = 0) out vec2 uv;
#ifdef OROSMO_DOF_REACH
layout(location = 1) flat out vec3 reach; // CoC proche maximal des tuiles floues, CoC signés minimal et maximal
layout(location = 2) flat out float even; // 1 : écarts de CoC tous dans la tolérance de l'agrandissement bilatéral
#endif
#ifdef OROSMO_DOF_REPLACE
layout(location = 3) flat out float sharp;
#endif

const int kTiles = 4; // tuiles par côté d'un carré (kSquareTiles, depth_of_field.cpp)
const ivec2 kCorners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));

void main()
{
    const ivec2 tiles = textureSize(tileClasses, 0);
    const int columns = (tiles.x + kTiles - 1) / kTiles;
    const int index = gl_VertexIndex / 6;
    const ivec2 square = ivec2(index % columns, index / columns);
    float worst = kDofSharp;
    vec3 bounds = vec3(0.0, 1e4, -1e4);
    for (int i = 0; i < kTiles * kTiles; ++i)
    {
        const vec4 tile = texelFetch(tileClasses, min(square * kTiles + ivec2(i % kTiles, i / kTiles), tiles - 1), 0);
        worst = max(worst, tile.g);
        // Une tuile unie n'a pas de champ proche (dof_gather.frag).
        bounds = vec3(max(bounds.x, tile.g == kDofBlurred ? tile.r : 0.0), min(bounds.y, tile.b), max(bounds.z, tile.a));
    }
#ifdef OROSMO_DOF_REACH
    const float smallest = max(max(bounds.y, -bounds.z), 0.0); // plus petit |CoC| du carré
    reach = bounds;
    even = bounds.z - bounds.y <= dofTolerance(smallest) ? 1.0 : 0.0;
#endif
    const float side = float(kTiles) * 2.0 * pc.params.y; // pixels de rendu
    bool drawn = worst > kDofSharp;
#ifdef OROSMO_DOF_REPLACE
    sharp = drawn ? 0.0 : 1.0;
    drawn = true;
#endif
    uv = drawn ? vec2(square + kCorners[gl_VertexIndex % 6]) * side * pc.target.xy : vec2(0.0);
    gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
