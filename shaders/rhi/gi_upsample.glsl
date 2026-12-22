// G1312 : irradiance des sondes pour un matériau, agrandie depuis la demi-résolution quand GiFeature l'a calculée avant la scène
// (GiSettings::halfResolution, définition OROSMO_GI_HALF) et que le pixel a des voisins sur sa surface ; sinon giIrradiance. À inclure
// après gi.glsl et half_lighting.glsl ; orosmoHalfPrepare est déjà appelée.
#ifndef OROSMO_GI_UPSAMPLE_GLSL
#define OROSMO_GI_UPSAMPLE_GLSL

vec3 giIrradianceUpsampled(vec3 pos, vec3 n, vec3 toEye, out float weight)
{
#ifdef OROSMO_GI_HALF
    if (orosmoHalfUsable)
    {
        const vec4 light = orosmoHalfRead(OROSMO_HALF_GI_TILE); // déjà multipliée par son poids
        weight = light.a;
        return light.a > 0.0 ? light.rgb / light.a : vec3(0.0);
    }
#endif
    return giIrradiance(pos, n, toEye, weight);
}

#endif
