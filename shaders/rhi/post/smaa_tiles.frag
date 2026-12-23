#version 450
// G1434 : marque les carrés de 8 × 8 pixels que les passes 2 et 3 du SMAA ont à traiter (cible d'un texel par carré) : 1 si un contour
// touche un pixel du carré, ou la colonne à sa droite ou la ligne sous lui (smaa_blend.frag lit les poids de ces voisins). Une lecture
// bilinéaire au coin de quatre texels les réunit : 5 × 5 lectures couvrent 10 × 10 texels. Petits carrés, pour que beaucoup de fils se
// partagent les lectures ; smaa_tiles.vert les dessine par 4 × 4.
layout(set = 1, binding = 0) uniform sampler2D edgesTexture; // échantillonneur linéaire, bords bornés

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 FragColor;

const int kMarkSize = 8; // kSmaaMarkSize (antialiasing.cpp), smaa_tiles.vert

void main()
{
    const ivec2 size = textureSize(edgesTexture, 0);
    const vec2 texel = 1.0 / vec2(size);
    const ivec2 mark = ivec2(uv * vec2((size + kMarkSize - 1) / kMarkSize));
    const vec2 first = vec2(mark * kMarkSize + 1);
    vec2 edges = vec2(0.0);
    for (int i = 0; i < 25; ++i)
    {
        edges += textureLod(edgesTexture, (first + 2.0 * vec2(i % 5, i / 5)) * texel, 0.0).rg;
    }
    FragColor = vec4(edges.x + edges.y > 0.0 ? 1.0 : 0.0);
}
