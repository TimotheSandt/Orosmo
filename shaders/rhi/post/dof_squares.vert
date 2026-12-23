#version 450
// G1441 : profondeur de champ, carrés de 64 × 64 pixels de rendu dont au moins une tuile est floue (dof_dilate.frag), au lieu d'un
// triangle plein écran : une partie nette de l'image n'est parcourue ni par dof_gather.frag ni par dof_composite.frag. Un carré réunit
// 4 × 4 tuiles (plus petit, les bords de ses deux triangles laissent trop de groupes de pixels à moitié vides). Six sommets par carré,
// tous au même point si rien n'y est flou. Même repère que blit.vert. `reach` : bornes de tout le carré, qui épargnent des lectures à
// dof_composite.frag.
#include "dof_common.glsl"

layout(set = 1, binding = 4) uniform sampler2D tileClasses; // dof_dilate.frag

layout(location = 0) out vec2 uv;
layout(location = 1) flat out vec3 reach; // CoC proche maximal, CoC signés minimal et maximal

const int kTiles = 4; // tuiles par côté d'un carré (kSquareTiles, depth_of_field.cpp)
const ivec2 kCorners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));

void main()
{
    const ivec2 tiles = textureSize(tileClasses, 0);
    const int columns = (tiles.x + kTiles - 1) / kTiles;
    const int index = gl_VertexIndex / 6;
    const ivec2 square = ivec2(index % columns, index / columns);
    float worst = kDofSharp;
    reach = vec3(0.0, 1e4, -1e4);
    for (int i = 0; i < kTiles * kTiles; ++i)
    {
        const vec4 tile = texelFetch(tileClasses, min(square * kTiles + ivec2(i % kTiles, i / kTiles), tiles - 1), 0);
        worst = max(worst, tile.g);
        reach = vec3(max(reach.x, tile.r), min(reach.y, tile.b), max(reach.z, tile.a));
    }
    const float side = float(kTiles) * 2.0 * pc.params.y; // pixels de rendu
    uv = worst > kDofSharp ? vec2(square + kCorners[gl_VertexIndex % 6]) * side * pc.target.xy : vec2(0.0);
    gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
