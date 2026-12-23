#version 450
// REN-07/08 : caster d'ombre d'un maillage (Mesh). Seule la position (emplacement 0) est lue ; push constants : clip de la vue
// d'ombre × modèle (monde), calculé sur le CPU. Profondeur classique [0, 1] (0 près de la lumière).
// OROSMO_SHADOW_MERGED (G1482) : la même matrice, lue par instance : les casters d'une même géométrie se suivent sans rien relier.
layout(location = 0) in vec3 aPos;

#ifdef OROSMO_SHADOW_MERGED
layout(location = 8) in vec4 iMatrix0;
layout(location = 9) in vec4 iMatrix1;
layout(location = 10) in vec4 iMatrix2;
layout(location = 11) in vec4 iMatrix3;
#else
// OROSMO_SHADOW_ALPHA (REN-39, casters transparents) : le bloc contient en plus alpha, seuil et mode (lus par shadow_caster.frag).
layout(push_constant) uniform Push
{
    mat4 matrix;
#ifdef OROSMO_SHADOW_ALPHA
    vec4 alphaParams;
#endif
} pc;
#endif

void main()
{
#ifdef OROSMO_SHADOW_MERGED
    gl_Position = mat4(iMatrix0, iMatrix1, iMatrix2, iMatrix3) * vec4(aPos, 1.0);
#else
    gl_Position = pc.matrix * vec4(aPos, 1.0);
#endif
}
