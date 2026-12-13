// M10 L7c-6 (REN-16, A138) : lecture des lightmaps cuites (LightmapFeature, include/orosmo/renderer/lightmap_feature.hpp) par un
// matériau. Programmes compilés avec OROSMO_LIGHTMAP (`SceneRenderer::lightmapShaderDefines`), pour les seuls dessins qui ont une
// lightmap (Mesh::setLightmap) et des UV2 : groupe 0, liaison 11, un tableau de pages RGBA16F (une couche par page) ; l'UV de la
// page arrive du vertex shader (emplacement 11 : UV2 × scaleOffset.xy + scaleOffset.zw du bloc du modèle) et la page + 1 dans les
// bits 24 à 31 de `shadowFlags` (`info.y` du bloc du modèle ; 0 : pas de lightmap).
//
// Valeur : irradiance / π, comme la grille de gi.glsl (diffus = albédo × valeur). Un fragment qui lit une lightmap ne lit ni la
// grille de L7 ni l'ambiante ni le diffus de l'IBL (jamais les deux : la lightmap contient déjà le ciel et les rebonds) ; le
// direct des lumières Mixed et Realtime s'ajoute en temps réel, celui des Baked est dans la lightmap (elles sont éteintes).
// Référence CPU : sampleLightmap (src/renderer/lightmap/lightmap_bake.cpp).
#ifndef OROSMO_LIGHTMAP_GLSL
#define OROSMO_LIGHTMAP_GLSL

#include "shadow_flags.glsl"

layout(location = 11) in vec2 lightmapUv;
layout(set = 0, binding = 11) uniform sampler2DArray orosmoLightmaps;

// Vrai si le dessin a une lightmap ; `value` : irradiance / π au fragment.
bool orosmoLightmap(out vec3 value)
{
    uint page = shadowFlags >> 24;
    if (page == 0u)
    {
        value = vec3(0.0);
        return false;
    }
    value = textureLod(orosmoLightmaps, vec3(lightmapUv, float(page - 1u)), 0.0).rgb;
    return true;
}

#endif
