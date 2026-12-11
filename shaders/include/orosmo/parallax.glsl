// Boîte à outils de shaders (REN-22) : parallax occlusion mapping (M10 bis L8, REN-12b). Une seule fonction, qui lit la carte de
// hauteur qu'on lui passe : recherche linéaire par couches, puis un pas de sécante entre la dernière couche au-dessus du relief et
// la première en dessous (exact pour un relief plan ou incliné). Pas de pixel depth offset ni d'ombre propre (G1136).
#ifndef OROSMO_PARALLAX_GLSL
#define OROSMO_PARALLAX_GLSL

#include "math.glsl"

// UV vue à travers le relief. `heightMap` : hauteur dans R (1 = surface, 0 = au fond) ; `viewTs` : direction unitaire vers l'œil en
// espace tangent (x le long de +U, y le long de +V, z la normale) ; `scale` : profondeur du fond en unités d'UV ; `dx`, `dy` :
// dérivées des UV d'origine (textureGrad : pas de dérivée implicite dans la boucle). Nombre de couches : mix(maxSteps, minSteps,
// viewTs.z) arrondi (de face : minSteps ; rasant : maxSteps) ; `layers` le rend, `steps` le nombre de lectures de la boucle. Le
// décalage est borné à celui d'une vue à 87° (viewTs.z ≥ 0,05). Vue par-dessous ou `scale` ≤ 0 : `uv` inchangées. La hauteur lue est
// bornée à [0, 1] (une carte flottante hors bornes ne creuse pas plus loin que le fond) ; la sécante n'interpole qu'entre deux
// lectures qui encadrent le relief, sinon la dernière lecture est gardée : le décalage ne dépasse jamais le segment parcouru.
vec2 parallaxOcclusionUv(sampler2D heightMap, vec2 uv, vec3 viewTs, float scale, int minSteps, int maxSteps, vec2 dx, vec2 dy, out int layers,
                         out int steps)
{
    layers = 0;
    steps = 0;
    if (scale <= 0.0 || viewTs.z <= 0.0)
    {
        return uv;
    }
    layers = max(int(floor(mix(float(maxSteps), float(minSteps), saturate(viewTs.z)) + 0.5)), 1);
    float layerDepth = 1.0 / float(layers);
    vec2 delta = -viewTs.xy / max(viewTs.z, 0.05) * (scale * layerDepth);
    vec2 current = uv;
    float depth = 0.0;
    float surface = 1.0 - saturate(textureGrad(heightMap, current, dx, dy).r);
    vec2 previous = current;
    float previousGap = surface; // relief - rayon à la couche précédente (> 0 : le rayon est encore au-dessus)
    while (steps < layers && depth < surface)
    {
        previous = current;
        previousGap = surface - depth;
        current += delta;
        depth += layerDepth;
        surface = 1.0 - saturate(textureGrad(heightMap, current, dx, dy).r);
        steps++;
    }
    float gap = surface - depth; // ≤ 0 : sous le relief
    float span = previousGap - gap;
    if (gap > 0.0 || span <= 1e-6)
    {
        return current; // budget épuisé sans croiser le relief (arrondi au fond), ou aucune couche parcourue
    }
    return mix(previous, current, clamp(previousGap / span, 0.0, 1.0));
}

#endif
