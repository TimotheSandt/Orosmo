#version 450
// REN-15 : carrés de 64 × 64 pixels qui contiennent au moins un pixel réfléchissant (SsrFeature, marche Hi-Z), au lieu d'un triangle
// plein écran : le reste de l'image n'est parcouru ni par ssr.frag ni par ssr_composite.frag. ssr_hiz.comp marque des carrés de 16 ; un
// carré dessiné en réunit 4 × 4 (plus petit, les bords de ses deux triangles laissent trop de groupes de pixels à moitié vides). Six
// sommets par carré, tous au même point (rien à dessiner) si aucun n'est marqué. Même repère que blit.vert.
layout(set = 1, binding = 6) uniform usampler2D reflectiveTiles;

layout(push_constant) uniform Push
{
    vec4 fades;
    vec4 ray;
    vec4 size;
    vec4 target; // xy : inverse de la taille couverte par la cible, en pixels (bloc de ssr.frag)
} pc;

layout(location = 0) out vec2 uv;

const int kMarkSize = 16; // côté d'un carré marqué, en pixels (kPyramidGroupTexels, ssr.cpp)
const int kMarks = 4;     // carrés marqués par côté d'un carré dessiné (kDrawnTileMarks)
const ivec2 kCorners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));

void main()
{
    ivec2 marks = textureSize(reflectiveTiles, 0);
    int columns = (marks.x + kMarks - 1) / kMarks;
    int index = gl_VertexIndex / 6;
    ivec2 tile = ivec2(index % columns, index / columns);
    uint marked = 0u;
    for (int i = 0; i < kMarks * kMarks; ++i)
    {
        marked |= texelFetch(reflectiveTiles, min(tile * kMarks + ivec2(i % kMarks, i / kMarks), marks - 1), 0).r;
    }
    uv = marked != 0u ? vec2((tile + kCorners[gl_VertexIndex % 6]) * kMarks * kMarkSize) * pc.target.xy : vec2(0.0);
    gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
