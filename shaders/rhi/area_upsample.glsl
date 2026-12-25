// G1380 : lumières de surface sans ombre pour mesh.frag, agrandies depuis la demi-résolution (area_half.comp, définition OROSMO_AREA_HALF :
// SceneRenderer::setHalfAreaLights) quand le pixel a des voisins sur sa surface. À inclure après half_lighting.glsl ; orosmoHalfPrepare est
// déjà appelée.
#ifndef OROSMO_AREA_UPSAMPLE_GLSL
#define OROSMO_AREA_UPSAMPLE_GLSL

// Faux, et `sum` nul : calcul entier (bord d'objet, ou apport qui change trop entre voisins). En bords rapides aussi (OROSMO_HALF_ONLY) : au
// pied d'une lampe, le voisin le plus ressemblant ferait une ligne visible (jusqu'à 105/255), pour 1 à 2 % du temps GPU.
bool orosmoHalfAreaLights(out vec3 sum)
{
    sum = vec3(0.0);
#if defined(OROSMO_AREA_HALF) && defined(OROSMO_HALF_LIGHTING)
#ifdef OROSMO_AREA_EDGES
    // G1471 : un bord, déjà calculé pour ce pixel (area_edges.comp), si c'est la surface de la pré-passe qui est dessinée.
    const ivec2 inside = ivec2(gl_FragCoord.xy) & 1;
    const int which = inside.x + 2 * inside.y;
    if (which != 0 && !orosmoHalfHelper())
    {
        const ivec2 at = (ivec2(gl_FragCoord.xy) >> 1) + ivec2(0, orosmoHalfTile.y);
        vec4 edge = texelFetch(orosmoHalfLighting, at, 0);
        if ((halfEdgePixels(edge.a) & (1u << (which - 1))) != 0u)
        {
            if (which > 1)
            {
                edge = texelFetch(orosmoHalfLighting, at + ivec2((which - 1) * orosmoHalfTile.x, 0), 0);
            }
            if (abs(edge.a - orosmoHalfDepth) < kHalfEdgeDepthTolerance * orosmoHalfDepth)
            {
                sum = edge.rgb;
                return true;
            }
        }
    }
#endif
    if (!orosmoHalfSameSurface)
    {
        return false;
    }
    vec3 lowest = vec3(1.0e30);
    vec3 highest = vec3(0.0);
    bool sharp = false; // un voisin où la lumière change trop vite (halfTooSharp)
    for (int k = 0; k < 4; ++k)
    {
        const float w = orosmoHalfWeights[k];
        if (w > 0.0)
        {
            const vec4 v = texelFetch(orosmoHalfLighting, orosmoHalfTexels[k] + ivec2(OROSMO_HALF_AREA_TILE * orosmoHalfTile.x, 0), 0);
            sum += w * v.rgb;
            lowest = min(lowest, v.rgb);
            highest = max(highest, v.rgb);
            sharp = sharp || (v.a == 0.0 && w < 1.0); // le pixel du texel lui-même (w = 1) a sa valeur exacte
        }
    }
    if (sharp || halfLightEdge(lowest, highest))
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
