// G1312 : lecture de l'éclairage à demi-résolution par un matériau (HalfLighting, half_lighting.hpp ; définition
// OROSMO_HALF_LIGHTING : nombre de tuiles). Quatre texels voisins, pondérés comme un filtre bilinéaire, gardés seulement s'ils sont sur
// la même surface que le pixel : même orientation, et profondeur que le plan de la surface aurait à leur place. Pas assez de voisins
// gardés (bord d'objet, transparent, dessin absent de la pré-passe) : `orosmoHalfUsable` est faux et le matériau fait le calcul entier.
// À inclure après frame_data.glsl.
#ifndef OROSMO_HALF_LIGHTING_GLSL
#define OROSMO_HALF_LIGHTING_GLSL

#include "../include/orosmo/coords.glsl"

layout(set = 0, binding = 13) uniform sampler2D orosmoHalfLighting; // kHalfLightingBinding

#define OROSMO_HALF_GI_TILE 1     // kHalfGiTile
#define OROSMO_HALF_SHADOW_TILE 2 // kHalfShadowTile
const float kHalfPlaneTolerance = 0.005; // écart de profondeur accepté, en part de la distance
const float kHalfNormalCosine = 0.9;     // cos de l'angle accepté entre les normales
// Part du filtre à garder au moins. Le long d'un angle entre deux surfaces, il ne reste que les voisins du côté opposé à l'angle : leur
// valeur, prise plus loin, serait décalée (l'angle paraîtrait trop clair). Sous trois quarts, calcul entier.
const float kHalfMinWeight = 0.75;

bool orosmoHalfUsable = false;
ivec2 orosmoHalfTile;
ivec2 orosmoHalfTexels[4];
vec4 orosmoHalfWeights;

// À appeler une fois par pixel, en flot uniforme (dérivées), avant orosmoHalfRead. `position`, `n` : ceux de l'éclairage (repère des
// shaders, normale unitaire).
void orosmoHalfPrepare(vec3 position, vec3 n)
{
    const float inverseDepth = 1.0 / -(frame.view * vec4(position, 1.0)).z; // affine à l'écran sur un plan
    const vec2 slope = vec2(dFdx(inverseDepth), dFdy(inverseDepth));
    const ivec2 size = textureSize(orosmoHalfLighting, 0);
    orosmoHalfTile = ivec2(size.x / OROSMO_HALF_LIGHTING, size.y);
    const vec2 at = (gl_FragCoord.xy - 0.5) * 0.5; // le texel (x, y) vaut pour le pixel (2x, 2y)
    const vec2 base = floor(at);
    const vec2 f = at - base;
    vec4 weights = vec4(0.0);
    for (int k = 0; k < 4; ++k)
    {
        const vec2 corner = vec2(float(k & 1), float(k >> 1));
        const ivec2 texel = min(ivec2(base + corner), orosmoHalfTile - 1);
        orosmoHalfTexels[k] = texel;
        const vec4 guide = texelFetch(orosmoHalfLighting, texel, 0);
        const vec2 offset = vec2(texel) * 2.0 + 0.5 - gl_FragCoord.xy;
        const float expected = 1.0 / (inverseDepth + dot(slope, offset));
        const vec2 w = mix(vec2(1.0) - f, f, corner);
        const bool same = guide.w > 0.0 && abs(guide.z - expected) < kHalfPlaneTolerance * guide.z && dot(n, octDecode(guide.xy)) > kHalfNormalCosine;
        weights[k] = same ? w.x * w.y : 0.0;
    }
    const float total = weights.x + weights.y + weights.z + weights.w;
    orosmoHalfUsable = total >= kHalfMinWeight;
    orosmoHalfWeights = orosmoHalfUsable ? weights / total : vec4(0.0);
}

// Valeur agrandie de la tuile `tile` (seulement si orosmoHalfUsable).
vec4 orosmoHalfRead(int tile)
{
    vec4 sum = vec4(0.0);
    for (int k = 0; k < 4; ++k)
    {
        sum += orosmoHalfWeights[k] * texelFetch(orosmoHalfLighting, orosmoHalfTexels[k] + ivec2(tile * orosmoHalfTile.x, 0), 0);
    }
    return sum;
}

#endif
