#version 450
// ANIM-04 : foule instanciée (anim::CrowdRenderer). Skinning dans le vertex shader avec UNE palette d'os par instance : les palettes
// de toutes les instances sont dans un tampon de stockage (groupe 2), l'instance donne sa matrice monde et le début de sa palette.
// Sorties identiques à mesh_pbr.vert (sans AOV) : à associer à mesh_pbr.frag. Même calcul que anim::skinVertices (CPU).
//
// Sommets : liaison 0 = sommets PBR au repos (emplacements 0 à 4), liaison 1 = influences (5 : os, 6 : poids) ;
// instance (liaison 2, pas d'instance) : 8 à 11 = matrice monde, 12.x = premier os de la palette de l'instance.
//
// M10 L8c : OROSMO_CROWD_SHADOW donne la variante « profondeur seule » des vues d'ombre (anim::CrowdRenderer::recordShadowDraws, avec
// shadow_caster.frag) : même skinning et même palette, la position seule (emplacement 0) ; push constants : clip de la vue d'ombre
// (monde), matrices des instances en monde (pas relatives à la caméra) ; aucune sortie.

layout(location = 0) in vec3 aPos;
#ifndef OROSMO_CROWD_SHADOW
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aTangent;
layout(location = 4) in vec4 aColor;
#endif
layout(location = 5) in uvec4 aJoints;
layout(location = 6) in vec4 aWeights;

layout(location = 8) in vec4 iModel0;
layout(location = 9) in vec4 iModel1;
layout(location = 10) in vec4 iModel2;
layout(location = 11) in vec4 iModel3;
layout(location = 12) in uvec4 iInfo;

#ifdef OROSMO_CROWD_SHADOW
layout(push_constant) uniform Push
{
    mat4 viewProj;
} pc;
#else
layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;
#endif

layout(set = 2, binding = 0, std430) readonly buffer Palettes { mat4 palettes[]; };

#ifndef OROSMO_CROWD_SHADOW

layout(location = 0) out vec3 normal;
layout(location = 1) out vec3 crntPos;
layout(location = 2) out vec2 uv;
layout(location = 7) out vec4 tangent;
layout(location = 8) out vec4 vertexColor;
// API-24 : réglages d'ombre de l'objet lus par shadow_receiver.glsl (bit 0 : ne reçoit pas d'ombre) ; une foule reçoit toujours (G671) ; toujours écrit, que le
// fragment shader soit récepteur ou non.
layout(location = 9) flat out uint shadowFlags;
// API-40 : lueur du dessin lue par shadow_flags.glsl ; aucune ici (toujours écrite, nulle).
layout(location = 10) flat out vec4 drawGlow;
#endif

void main()
{
    const uint base = iInfo.x;
    const mat4 skin = palettes[base + aJoints.x] * aWeights.x + palettes[base + aJoints.y] * aWeights.y +
                      palettes[base + aJoints.z] * aWeights.z + palettes[base + aJoints.w] * aWeights.w;
    const mat4 model = mat4(iModel0, iModel1, iModel2, iModel3) * skin;
#ifdef OROSMO_CROWD_SHADOW
    gl_Position = pc.viewProj * (model * vec4(aPos, 1.0f));
#else
    crntPos = vec3(model * vec4(aPos, 1.0f));
    // Matrice des normales : mat3 du modèle (exact sans échelle non uniforme, comme le skinning en compute) ; normalisée par le fragment.
    normal = mat3(model) * aNormal;
    // Miroir (déterminant négatif) : signe de la bitangente inversé, comme mesh_pbr.vert.
    tangent = vec4(mat3(model) * aTangent.xyz, determinant(mat3(model)) < 0.0 ? -aTangent.w : aTangent.w);
    uv = aUv;
    vertexColor = aColor;
    shadowFlags = 0u;
    drawGlow = vec4(0.0);
    gl_Position = camera.matrix * vec4(crntPos, 1.0f);
#endif
}
