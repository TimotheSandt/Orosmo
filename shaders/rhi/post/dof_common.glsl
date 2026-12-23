// G1441 : profondeur de champ, constantes partagées par toutes les passes dof_* (même bloc dans les deux étages : dof_squares.vert).
#ifndef OROSMO_DOF_COMMON_GLSL
#define OROSMO_DOF_COMMON_GLSL

#include "camera_effects_common.glsl"

layout(push_constant) uniform Push
{
    vec4 coc;    // K, S, rayon maximal, -
    vec4 depth;  // linéarisation (linearizeDepth)
    vec4 params; // x : échantillons du disque, y : côté d'une tuile (pixels de demi-résolution), z : rayon d'extension (tuiles),
                 // w : passe des tuiles (0 : huit pixels d'une ligne, 1 : huit lignes)
    vec4 target; // xy : inverse de la taille couverte par la cible, en pixels de rendu (dof_squares.vert)
} pc;

// Classe d'une tuile (dof_dilate.frag, canal g).
const float kDofSharp = 0.0;  // rien de flou n'atteint ses pixels ni ceux des tuiles voisines
const float kDofBorder = 1.0; // nette, mais une tuile voisine est floue et peut lire son bord
const float kDofFlat = 2.0;   // floue, mais tout ce que son disque peut lire a la même couleur
const float kDofBlurred = 3.0;
// Écart de CoC admis entre un pixel de CoC `c` et un texel de demi-résolution (dof_composite.frag).
float dofTolerance(float c) { return max(1.0, 0.5 * abs(c)); }
const float kDofNoCoc = -1000.0; // CoC du champ du pixel là où rien n'est dessiné (kNoCoc, depth_of_field.cpp)

#endif
