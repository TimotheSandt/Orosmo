// Boîte à outils de shaders (REN-22) : transmission et volume en espace écran (M10 bis L9, REN-12c, REN-38 ; KHR_materials_transmission,
// KHR_materials_volume, KHR_materials_ior). Mêmes formules que le Khronos glTF Sample Viewer et Filament : le rayon réfracté traverse
// l'épaisseur de l'objet, son point de sortie est projeté à l'écran et la copie de la scène opaque y est lue, floue selon la
// rugosité (niveau de mip) ; la lumière traversée est atténuée par la loi de Beer-Lambert. Fonctions pures (aucune liaison) : la
// référence CPU (include/orosmo/renderer/transmission.hpp) suit les mêmes formules, comparées par un test.
#ifndef OROSMO_TRANSMISSION_GLSL
#define OROSMO_TRANSMISSION_GLSL

#include "math.glsl"

// Rugosité vue à travers la surface : nulle pour un ior de 1 (l'air ne dévie pas), entière à partir de 1,5 (Sample Viewer).
float transmissionRoughness(float roughness, float ior)
{
    return roughness * clamp(ior * 2.0 - 2.0, 0.0, 1.0);
}

// Niveau de mip de la copie de la scène : 0 (net) pour une surface lisse, log2(largeur) (une seule couleur) pour une rugosité 1.
float transmissionLod(float roughness, float ior, float width)
{
    return log2(max(width, 1.0)) * transmissionRoughness(roughness, ior);
}

// Trajet dans le volume : direction réfractée (loi de Snell, air -> ior) × épaisseur × échelle du modèle (l'épaisseur est donnée
// dans l'espace du maillage, glTF). Épaisseur 0 : paroi fine (thin-walled), aucun décalage.
vec3 transmissionRay(vec3 n, vec3 v, float thickness, float ior, vec3 modelScale)
{
    vec3 refracted = refract(-v, normalize(n), 1.0 / max(ior, 1.0));
    if (!(dot(refracted, refracted) > 0.0)) // aussi NaN (normale nulle après interpolation)
    {
        refracted = -v; // réflexion totale impossible depuis l'air ; garde-fou numérique
    }
    return normalize(refracted) * thickness * modelScale;
}

// Coordonnées dans la copie de la scène d'un point en espace de découpage (repère du RHI, A26 : y = +1 en haut, ligne 0 en haut).
vec2 transmissionUv(vec4 clip)
{
    vec2 ndc = clip.xy / max(clip.w, 1e-6);
    return vec2(0.5 + 0.5 * ndc.x, 0.5 - 0.5 * ndc.y);
}

// Beer-Lambert (KHR_materials_volume) : la lumière garde `attenuationColor` après `attenuationDistance` ; distance 0 = infinie
// (pas d'atténuation, défaut de Khronos).
vec3 volumeAttenuation(vec3 radiance, float distance, vec3 attenuationColor, float attenuationDistance)
{
    if (attenuationDistance <= 0.0)
    {
        return radiance;
    }
    return pow(max(attenuationColor, vec3(0.0)), vec3(distance / attenuationDistance)) * radiance;
}

// Réflectance moyenne de l'environnement (approximation analytique de Karis, « Physically Based Shading on Mobile ») : ce que la
// surface renvoie et ne laisse donc pas passer.
vec3 transmissionEnvBrdf(vec3 f0, float roughness, float nDotV)
{
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * nDotV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

#endif
