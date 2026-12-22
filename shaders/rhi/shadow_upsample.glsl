// G1312 : ombre d'une lumière pour un matériau, agrandie depuis la demi-résolution quand ShadowFeature l'a calculée avant la scène
// (ShadowSettings::halfResolution, définition OROSMO_SHADOW_HALF) et que le pixel a des voisins sur sa surface ; sinon
// orosmoLightShadow. À inclure après shadow_receiver.glsl et half_lighting.glsl ; orosmoHalfShadowPrepare suit orosmoHalfPrepare.
#ifndef OROSMO_SHADOW_UPSAMPLE_GLSL
#define OROSMO_SHADOW_UPSAMPLE_GLSL

#if defined(OROSMO_SHADOW_HALF) && defined(OROSMO_SHADOWS) && !defined(OROSMO_CASCADE_DEBUG)
#include "shadow_half_common.glsl"

vec4 orosmoHalfShadow = vec4(1.0);

void orosmoHalfShadowPrepare()
{
    if (orosmoHalfUsable && (shadowFlags & 1u) == 0u)
    {
        orosmoHalfShadow = orosmoHalfRead(OROSMO_HALF_SHADOW_TILE);
    }
}

float orosmoLightShadowUpsampled(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    if (orosmoHalfUsable)
    {
        for (int channel = 0; channel < OROSMO_SHADOW_HALF_LIGHTS; ++channel)
        {
            if (orosmoHalfShadowLight(channel) == lightIndex)
            {
                float visibility = orosmoHalfShadow[channel];
#ifdef OROSMO_CONTACT_SHADOWS
                if (channel == 0 && visibility > 0.0 && (shadowFlags & 1u) == 0u)
                {
                    visibility = min(visibility, orosmoContactShadow(position, n, toLight));
                }
#endif
                return visibility;
            }
        }
    }
    return orosmoLightShadow(lightIndex, position, n, toLight, eye); // aussi au-delà des quatre voies
}
#else
void orosmoHalfShadowPrepare() {}
float orosmoLightShadowUpsampled(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    return orosmoLightShadow(lightIndex, position, n, toLight, eye);
}
#endif

#endif
