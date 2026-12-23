// G1380 : lumières de surface sans ombre pour mesh.frag, agrandies depuis la demi-résolution (area_half.comp, définition OROSMO_AREA_HALF :
// SceneRenderer::setHalfAreaLights) quand le pixel a des voisins sur sa surface. À inclure après half_lighting.glsl ; orosmoHalfPrepare est
// déjà appelée.
#ifndef OROSMO_AREA_UPSAMPLE_GLSL
#define OROSMO_AREA_UPSAMPLE_GLSL

// Écart entre voisins, en part de la plus grande valeur, au-delà duquel l'agrandir l'étalerait (pied d'une lampe posée sur une surface). À
// 0,25 : même temps, 59 pixels à plus de 1/255 au lieu de 10 dans la scène `lighting`, 9/255 au plus au lieu de 2.
const float kHalfAreaEdge = 0.06;

// Faux, et `sum` nul : calcul entier (bord d'objet, ou apport qui change trop entre voisins). En bords rapides aussi (OROSMO_HALF_ONLY) : au
// pied d'une lampe, le voisin le plus ressemblant ferait une ligne visible (jusqu'à 105/255), pour 1 à 2 % du temps GPU.
bool orosmoHalfAreaLights(out vec3 sum)
{
    sum = vec3(0.0);
#if defined(OROSMO_AREA_HALF) && defined(OROSMO_HALF_LIGHTING)
    if (!orosmoHalfSameSurface)
    {
        return false;
    }
    vec3 lowest = vec3(1.0e30);
    vec3 highest = vec3(0.0);
    for (int k = 0; k < 4; ++k)
    {
        const float w = orosmoHalfWeights[k];
        if (w > 0.0)
        {
            const vec3 v = texelFetch(orosmoHalfLighting, orosmoHalfTexels[k] + ivec2(OROSMO_HALF_AREA_TILE * orosmoHalfTile.x, 0), 0).rgb;
            sum += w * v;
            lowest = min(lowest, v);
            highest = max(highest, v);
        }
    }
    if (any(greaterThan(highest - lowest, kHalfAreaEdge * highest + vec3(0.01))))
    {
        sum = vec3(0.0);
        return false;
    }
    return true;
#else
    return false;
#endif
}

#endif
