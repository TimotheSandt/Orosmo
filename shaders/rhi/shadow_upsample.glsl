// G1312 : ombre d'une lumière pour un matériau, agrandie depuis la demi-résolution quand ShadowFeature l'a calculée avant la scène
// (ShadowSettings::halfResolution, définition OROSMO_SHADOW_HALF) et que le pixel a des voisins sur sa surface ; sinon
// orosmoLightShadow. À inclure après shadow_receiver.glsl et half_lighting.glsl ; orosmoHalfShadowPrepare suit orosmoHalfPrepare.
#ifndef OROSMO_SHADOW_UPSAMPLE_GLSL
#define OROSMO_SHADOW_UPSAMPLE_GLSL

#if defined(OROSMO_SHADOW_HALF) && defined(OROSMO_HALF_LIGHTING) && defined(OROSMO_SHADOWS) && !defined(OROSMO_CASCADE_DEBUG)
#include "shadow_half_common.glsl"

// Bords rapides et une voie pour chaque lumière ombrée (OROSMO_SHADOW_HALF_ALL, ShadowFeature) : le calcul entier n'est pas dans le programme.
#if defined(OROSMO_HALF_ONLY) && defined(OROSMO_SHADOW_HALF_ALL)
#define OROSMO_SHADOW_HALF_ONLY 1
#endif

// Écart entre voisins au-delà duquel l'ombre a un bord net entre eux : l'agrandir l'étalerait d'un pixel, calcul entier. Une pénombre
// varie moins que cela d'un texel à l'autre.
const float kHalfShadowEdge = 0.5;

vec4 orosmoHalfShadow = vec4(1.0);
bvec4 orosmoHalfShadowSharp = bvec4(false);
ivec4 orosmoHalfShadowLights = ivec4(-1); // lumière de chaque voie, cherchée une fois par pixel
bool orosmoHalfShadowAll = false;         // toutes les lumières ombrées ont une voie : une lumière sans voie n'a pas d'ombre

void orosmoHalfShadowPrepare()
{
    if (!orosmoHalfUsable)
    {
        return;
    }
    for (int channel = 0; channel < OROSMO_SHADOW_HALF_LIGHTS; ++channel)
    {
        orosmoHalfShadowLights[channel] = orosmoHalfShadowLight(channel);
    }
    orosmoHalfShadowAll = 1 + int(orosmoShadows.atlas.z) + int(orosmoShadows.points.x) <= OROSMO_SHADOW_HALF_LIGHTS;
    if ((shadowFlags & 1u) != 0u)
    {
        return; // ne reçoit pas d'ombre
    }
    vec4 sum = vec4(0.0);
    vec4 lowest = vec4(1.0);
    vec4 highest = vec4(0.0);
    for (int k = 0; k < 4; ++k)
    {
        const float w = orosmoHalfWeights[k];
        if (w > 0.0)
        {
            const vec4 v = texelFetch(orosmoHalfLighting, orosmoHalfTexels[k] + ivec2(OROSMO_HALF_SHADOW_TILE * orosmoHalfTile.x, 0), 0);
            sum += w * v;
            lowest = min(lowest, v);
            highest = max(highest, v);
        }
    }
    orosmoHalfShadow = sum;
#ifndef OROSMO_SHADOW_HALF_ONLY
    orosmoHalfShadowSharp = greaterThan(highest - lowest, vec4(kHalfShadowEdge));
#endif
}

float orosmoLightShadowUpsampled(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    if (orosmoHalfUsable)
    {
        const bvec4 mine = equal(orosmoHalfShadowLights, ivec4(lightIndex));
        if (!any(mine))
        {
            if (orosmoHalfShadowAll)
            {
                return 1.0;
            }
        }
        else if (!any(mix(bvec4(false), orosmoHalfShadowSharp, mine)))
        {
            float visibility = dot(orosmoHalfShadow, mix(vec4(0.0), vec4(1.0), mine));
#ifdef OROSMO_CONTACT_SHADOWS
            if (mine.x && visibility > 0.0 && (shadowFlags & 1u) == 0u)
            {
                visibility = min(visibility, orosmoContactShadow(position, n, toLight));
            }
#endif
            return visibility;
        }
    }
#ifdef OROSMO_SHADOW_HALF_ONLY
    return 1.0; // lumière sans ombre
#else
    return orosmoLightShadow(lightIndex, position, n, toLight, eye); // bord net, ou au-delà des quatre voies
#endif
}
#else
void orosmoHalfShadowPrepare() {}
float orosmoLightShadowUpsampled(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    return orosmoLightShadow(lightIndex, position, n, toLight, eye);
}
#endif

#endif
