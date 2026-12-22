// G1312 : ombre d'une lumière pour un matériau, agrandie depuis la demi-résolution quand ShadowFeature l'a calculée avant la scène
// (ShadowSettings::halfResolution, définition OROSMO_SHADOW_HALF) et que le pixel a des voisins sur sa surface ; sinon le calcul
// entier. À inclure après shadow_receiver.glsl et half_lighting.glsl ; orosmoHalfShadowPrepare suit orosmoHalfPrepare.
// G1316 : le calcul entier des quatre voies est fait par orosmoHalfShadowPrepare, avant l'éclairage global et la boucle des lumières :
// ses variables et les leurs ne sont jamais vivantes ensemble (registres : G1311).
#ifndef OROSMO_SHADOW_UPSAMPLE_GLSL
#define OROSMO_SHADOW_UPSAMPLE_GLSL

#if defined(OROSMO_SHADOW_HALF) && defined(OROSMO_HALF_LIGHTING) && defined(OROSMO_SHADOWS) && !defined(OROSMO_CASCADE_DEBUG)
#include "shadow_half_common.glsl"

// Écart entre voisins au-delà duquel l'ombre a un bord net entre eux : l'agrandir l'étalerait d'un pixel, calcul entier. Une pénombre
// varie moins que cela d'un texel à l'autre.
const float kHalfShadowEdge = 0.5;

// Bords rapides et une voie pour chaque lumière ombrée (OROSMO_SHADOW_HALF_ALL, ShadowFeature) : le calcul entier n'est pas dans le programme.
#if defined(OROSMO_HALF_ONLY) && defined(OROSMO_SHADOW_HALF_ALL)
#define OROSMO_SHADOW_HALF_ONLY 1
#endif

vec4 orosmoHalfShadow = vec4(1.0); // visibilité des lumières des quatre voies

// `position`, `n`, `eye` : ceux de l'éclairage (repère des shaders).
void orosmoHalfShadowPrepare(vec3 position, vec3 n, vec3 eye)
{
    if ((shadowFlags & 1u) != 0u)
    {
        return; // ne reçoit pas d'ombre
    }
    bvec4 whole = bvec4(true); // voies à calculer en entier
    if (orosmoHalfUsable)
    {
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
        whole = greaterThan(highest - lowest, vec4(kHalfShadowEdge));
    }
#ifdef OROSMO_SHADOW_HALF_ONLY
    whole = bvec4(false);
#endif
    const vec4 owners = orosmoShadows.owners[0];
    vec3 toSun = vec3(0.0);
    if (owners.x >= 0.0)
    {
        toSun = normalize(lights.lights[int(owners.x)].direction);
    }
#ifdef OROSMO_CONTACT_SHADOWS
    if (!whole.x && owners.x >= 0.0 && orosmoHalfShadow.x > 0.0)
    {
        orosmoHalfShadow.x = min(orosmoHalfShadow.x, orosmoContactShadow(position, n, toSun)); // trop fines pour la demi-résolution
    }
#endif
#ifndef OROSMO_SHADOW_HALF_ONLY
    if (any(whole))
    {
        for (int channel = 0; channel < OROSMO_SHADOW_HALF_LIGHTS; ++channel)
        {
            if (whole[channel] && owners[channel] >= 0.0)
            {
                orosmoHalfShadow[channel] = orosmoSlotShadow(channel, position, n, toSun, eye);
            }
        }
    }
#endif
}

float orosmoLightShadowUpsampled(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    const bvec4 mine = equal(orosmoShadows.owners[0], vec4(float(lightIndex)));
    if (any(mine))
    {
        return dot(orosmoHalfShadow, vec4(mine));
    }
#ifdef OROSMO_SHADOW_HALF_ALL
    return 1.0; // une voie pour chaque lumière ombrée : celle-ci n'a pas d'ombre
#else
    return orosmoLightShadow(lightIndex, position, n, toLight, eye); // au-delà des quatre voies
#endif
}
#else
void orosmoHalfShadowPrepare(vec3 position, vec3 n, vec3 eye) {}
float orosmoLightShadowUpsampled(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    return orosmoLightShadow(lightIndex, position, n, toLight, eye);
}
#endif

#endif
