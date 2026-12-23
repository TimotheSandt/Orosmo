#version 450
// G1434 : les carrés de 32 × 32 pixels qui ont un contour, au lieu d'un triangle plein écran : le reste de l'image n'est parcouru ni par
// smaa_weights.frag ni par le mélange. Un carré dessiné réunit 4 × 4 carrés marqués par smaa_tiles.frag (plus petit, les bords de ses
// deux triangles laissent trop de groupes de pixels à moitié vides). Six sommets par carré, tous au même point (rien à dessiner) si aucun
// n'est marqué. `params.w` = 1 (mélange et retour dans la scène) : compte aussi la colonne de carrés marqués à droite et la ligne du
// dessous, car smaa_blend.frag lit les poids du pixel de droite et du pixel du dessous. Même repère que blit.vert.
layout(set = 1, binding = 3) uniform sampler2D marksTexture;

layout(push_constant) uniform Push
{
    vec4 params; // xyz : réglages de smaa_weights.frag, w : 1 = avec les voisins de droite et du dessous
    vec4 target; // xy : inverse de la taille de la cible
} pc;

layout(location = 0) out vec2 uv;

const int kMarkSize = 8; // kSmaaMarkSize (antialiasing.cpp), smaa_tiles.frag
const int kMarks = 4;    // kSmaaDrawnMarks (antialiasing.cpp)
const ivec2 kCorners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));

void main()
{
    const ivec2 marks = textureSize(marksTexture, 0);
    const int columns = (marks.x + kMarks - 1) / kMarks;
    const int index = gl_VertexIndex / 6;
    const ivec2 tile = ivec2(index % columns, index / columns);
    const int side = kMarks + int(pc.params.w);
    float marked = 0.0;
    for (int i = 0; i < side * side; ++i)
    {
        marked += texelFetch(marksTexture, min(tile * kMarks + ivec2(i % side, i / side), marks - 1), 0).r;
    }
    uv = marked > 0.5 ? vec2((tile + kCorners[gl_VertexIndex % 6]) * kMarks * kMarkSize) * pc.target.xy : vec2(0.0);
    gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
