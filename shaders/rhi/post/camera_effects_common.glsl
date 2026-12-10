// REN-20a (M10 bis L2) : fonctions communes de la profondeur de champ et du flou de mouvement. Mêmes formules que les références
// CPU de include/orosmo/renderer/camera_effects.hpp (src/renderer/post/depth_of_field.cpp, motion_blur.cpp). Fonctions pures.
#ifndef OROSMO_CAMERA_EFFECTS_COMMON_GLSL
#define OROSMO_CAMERA_EFFECTS_COMMON_GLSL

#include "../../include/orosmo/math.glsl"

// Distance le long de l'axe de la vue d'une profondeur reverse-Z `d` (0 au loin, 1 au plan proche). `p` = (proj[3][2], proj[2][2],
// 1 si perspective, 0 si orthographique). Perspective : d = proj[3][2] / z − proj[2][2], donc z = proj[3][2] / (d + proj[2][2]) ;
// sans géométrie avec un plan lointain infini (d = 0), z est immense (1e30 au plus). Orthographique : d = proj[2][2] · (−z) + proj[3][2].
float linearizeDepth(float d, vec4 p)
{
    if (p.z > 0.5)
    {
        return min(p.x / max(d + p.y, 1e-30), 1e30);
    }
    return (p.x - d) / p.y;
}

// Rayon signé du cercle de confusion (pixels) : coc = (K, S, rayon maximal, -), voir camera_effects.hpp.
float dofCocRadius(vec4 coc, float z) { return clamp(coc.x * (1.0 - coc.y / max(z, 1e-6)), -coc.z, coc.z); }

// Bruit à gradient entrelacé (Jimenez 2014) : déterministe, dans [0, 1).
float interleavedGradientNoise(vec2 pixel) { return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))); }

// Demi-vecteur de flou (pixels, y vers le bas) d'un mouvement AOV : déplacement × shutter, borné à maxBlur, divisé par deux.
// `size` = taille de l'image ; mouvement = (NDC courant − NDC précédent) / 2, v descend quand y NDC monte (repère A26).
vec2 motionBlurHalfVector(vec2 motion, vec2 size, float shutter, float maxBlur)
{
    vec2 v = vec2(motion.x, -motion.y) * size * shutter;
    const float len = length(v);
    if (len > maxBlur)
    {
        v *= maxBlur / len;
    }
    return 0.5 * v;
}

#endif
