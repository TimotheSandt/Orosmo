// G1312 : irradiance des sondes pour un matériau, agrandie depuis la demi-résolution quand GiFeature l'a calculée avant la scène
// (GiSettings::halfResolution, définition OROSMO_GI_HALF) et que le pixel a des voisins sur sa surface ; sinon giIrradiance. À inclure
// après gi.glsl et half_lighting.glsl ; orosmoHalfPrepare est déjà appelée.
#ifndef OROSMO_GI_UPSAMPLE_GLSL
#define OROSMO_GI_UPSAMPLE_GLSL

vec3 giIrradianceUpsampled(vec3 pos, vec3 n, vec3 toEye, out float weight)
{
#if defined(OROSMO_GI_HALF) && defined(OROSMO_HALF_LIGHTING)
    if (orosmoHalfUsable)
    {
        const vec4 light = orosmoHalfRead(OROSMO_HALF_GI_TILE); // déjà multipliée par son poids
        if (light.a > 0.0 || orosmoHalfHelper())
        {
            weight = light.a;
            return light.rgb / max(light.a, 1.0e-6);
        }
        // Aucun voisin dans une grille : le pixel peut être dans un volume plus étroit que leur écart. Hors de tout volume, le calcul
        // entier s'arrête au test des boîtes.
    }
#endif
    return giIrradiance(pos, n, toEye, weight);
}

#endif
