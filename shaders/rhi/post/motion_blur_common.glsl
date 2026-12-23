// G1444 : flou de mouvement, constantes partagées par la reconstruction et ses carrés (même bloc dans les deux étages).
#ifndef OROSMO_MOTION_BLUR_COMMON_GLSL
#define OROSMO_MOTION_BLUR_COMMON_GLSL

layout(push_constant) uniform Push
{
    vec4 params;  // x : shutter, y : longueur maximale (pixels), z : K, w : échantillons
    vec4 depth;   // linéarisation
    vec4 squares; // x : tuiles par côté d'un carré dessiné, yz : inverse de la taille de l'image (pixels), w : passe TileMax (0 : x, 1 : y)
} pc;

#endif
