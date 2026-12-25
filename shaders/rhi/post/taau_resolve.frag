#version 450
// REN-20c (M10 bis L13) : TAAU, résolution d'une image À LA TAILLE DE SORTIE (une invocation par pixel de sortie). Entrées : scène
// courante à la résolution de rendu (jitter de Halton), vecteurs de mouvement (AOV, (NDC courant − NDC précédent) / 2, sans jitter)
// et profondeur (reverse-Z, facultative), historique de l'image précédente à la taille de sortie (couleur et information). Étapes
// (voir include/orosmo/renderer/taau.hpp) :
//   1. les 3 × 3 pixels de rendu autour du pixel de sortie : échantillon de chacun en (i + 0,5 + décalage du jitter) ; poids
//      exp(−2,29 d²), d en pixels de SORTIE (Karis) ; moments YCoCg (boîte de variance) ; pixel le plus proche de la caméra
//      (profondeur maximale en reverse-Z), dont on prend le mouvement ;
//   2. reprojection : uv précédent = uv + (−mouvement.x, mouvement.y) (v descend quand y NDC monte, repère A26) ; hors de l'image :
//      historique rejeté ; historique en Catmull-Rom (5 lectures bilinéaires) ;
//   3. rejet progressif si le mouvement diffère de celui de l'historique ; écrêtage dans la boîte moyenne ± gamma × écart type
//      (∩ min/max), vers son centre ;
//   4. moyenne pondérée : (W·historique + Σ w·échantillon + ε·lissée) / (W + Σ w + ε), W borné ; ε et la reconstruction lissée (la
//      même gaussienne en pixels de RENDU, qui relit les neuf pixels) seulement si W < 0,5.
// Sorties : 0 couleur accumulée (RGBA16F, alpha de la scène), 1 information (poids accumulé, mouvement, 0) ;
// OROSMO_TAAU_OUTPUT : 2, la même couleur dans la sortie.
// G1431 : profondeurs par quatre textureGather, exponentielles par axe, et peu de valeurs vivantes à la fois. Avec les neuf couleurs
// gardées pour la reconstruction lissée, le compilateur d'Intel ne produisait que du SIMD8 (deux fois moins de pixels par fil).
// ATTENTION : sans OROSMO_STABLE_CLIP (G1495), l'historique relu à chaque image est sensible aux arrondis. Réécrire un calcul autrement (échelle des axes YCoCg, taille
// multipliée par son inverse, poids de Catmull-Rom) change des pixels des contours, jusqu'à 45/255, sans rien gagner en qualité.
// Les valeurs sont accumulées telles quelles (image tonemappée, place de la passe « upscale ») : pas de compression 1 / (1 + L).
#include "post_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene;         // résolution de rendu, plus proche
layout(set = 1, binding = 1) uniform sampler2D motionTexture; // résolution de rendu, plus proche
layout(set = 1, binding = 2) uniform sampler2D depthTexture;  // résolution de rendu (flags.y = 0 : non lue)
layout(set = 1, binding = 3) uniform sampler2D historyColor;  // taille de sortie, bilinéaire (Catmull-Rom)
layout(set = 1, binding = 4) uniform sampler2D historyInfo;   // taille de sortie, plus proche

layout(push_constant) uniform Push
{
    vec4 sample0; // xy : décalage de l'échantillon (pixels de rendu) ; z : lectures de la reconstruction lissée (9) ; w : inutilisé
    vec4 params;  // x : poids accumulé maximal, y : gamma de l'écrêtage, z : tolérance de mouvement (pixels de sortie), w : ε du lissage
    vec4 flags;   // x : 1 = historique ignoré, y : 1 = profondeur lue, z : 1 = écrêtage
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outInfo;
#ifdef OROSMO_TAAU_OUTPUT
layout(location = 2) out vec4 outFinal;
#endif

const float kKernel = 2.29; // exp(−2,29 d²) : Blackman-Harris approchée (Karis 2014)
// G1495 : marge de la boîte d'écrêtage. OROSMO_STABLE_CLIP (`stableClip` des réglages) : deux pas d'un demi-flottant proche de 1, pour que
// l'arrondi de l'historique ne l'en sorte pas là où un canal YCoCg ne varie pas ; et le raccourci des zones unies (un
// quart de niveau affiché),
// sauf avec OROSMO_NO_UNIFORM_AREA (référence des tests).
#ifdef OROSMO_STABLE_CLIP
const float kClipMargin = 1e-3;
#ifndef OROSMO_NO_UNIFORM_AREA
#define OROSMO_UNIFORM_AREA (1.0 / 1024.0)
#endif
#else
const float kClipMargin = 1e-5;
#endif

vec3 toYCoCg(vec3 c) { return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b); }
vec3 fromYCoCg(vec3 c) { return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }

// Ramène q dans la boîte [lo, hi] le long du segment vers son centre (Playdead, « Temporal Reprojection Anti-Aliasing in INSIDE »).
vec3 clipToBox(vec3 lo, vec3 hi, vec3 q)
{
    const vec3 center = 0.5 * (hi + lo);
    const vec3 extent = 0.5 * (hi - lo) + kClipMargin;
    const vec3 v = q - center;
    const vec3 unit = abs(v / extent);
    const float m = max(unit.x, max(unit.y, unit.z));
    return m > 1.0 ? center + v / m : q;
}

// Catmull-Rom en 5 lectures bilinéaires (Jimenez, « Filmic SMAA », 2016 ; coins négligés), poids renormalisés.
vec3 sampleHistory(vec2 at, vec2 size)
{
    const vec2 position = at * size;
    const vec2 t1 = floor(position - 0.5) + 0.5;
    const vec2 f = position - t1;
    const vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const vec2 w3 = f * f * (-0.5 + 0.5 * f);
    const vec2 w12 = w1 + w2;
    const vec2 t0 = (t1 - 1.0) / size;
    const vec2 t3 = (t1 + 2.0) / size;
    const vec2 t12 = (t1 + w2 / w12) / size;
    vec3 sum = texture(historyColor, vec2(t12.x, t0.y)).rgb * (w12.x * w0.y);
    sum += texture(historyColor, vec2(t0.x, t12.y)).rgb * (w0.x * w12.y);
    sum += texture(historyColor, t12).rgb * (w12.x * w12.y);
    sum += texture(historyColor, vec2(t3.x, t12.y)).rgb * (w3.x * w12.y);
    sum += texture(historyColor, vec2(t12.x, t3.y)).rgb * (w12.x * w3.y);
    const float total = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / total, vec3(0.0));
}

void main()
{
    const ivec2 renderSize = textureSize(scene, 0);
    const vec2 renderF = vec2(renderSize);
    const vec2 outputF = vec2(textureSize(historyInfo, 0));
    const vec2 toOutput = outputF / renderF; // pixels de sortie par pixel de rendu
    const vec2 offset = pc.sample0.xy;
    // Centre du pixel de sortie en coordonnées continues de rendu (pixel i couvre [i, i + 1]).
    const vec2 x = uv * renderF;
    const ivec2 nearest = ivec2(floor(x - offset)); // son échantillon (i + 0,5 + décalage) est à moins d'un demi-pixel de x

    // Pixel le plus proche de la caméra (z inversé : le plus grand) des 3 × 3, dans l'ordre des lignes : quatre carrés de 2 × 2 texels.
    ivec2 closestP = clamp(nearest, ivec2(0), renderSize - 1);
    if (pc.flags.y > 0.5)
    {
        const vec2 texel = 1.0 / renderF;
        const vec2 corner = vec2(nearest) * texel;
        const vec4 d00 = textureGather(depthTexture, corner); // (x, y, z, w) = bas gauche, bas droite, haut droite, haut gauche
        const vec4 d10 = textureGather(depthTexture, corner + vec2(texel.x, 0.0));
        const vec4 d01 = textureGather(depthTexture, corner + vec2(0.0, texel.y));
        const vec4 d11 = textureGather(depthTexture, corner + texel);
        const float depths[9] = float[9](d00.w, d00.z, d10.z, d00.x, d00.y, d10.y, d01.x, d01.y, d11.y);
        float closest = -1.0;
        int which = 4;
        for (int i = 0; i < 9; ++i)
        {
            if (depths[i] > closest)
            {
                closest = depths[i];
                which = i;
            }
        }
        closestP = clamp(nearest + ivec2(which % 3 - 1, which / 3 - 1), ivec2(0), renderSize - 1);
    }

    // Poids gaussiens : exp(−k (dx² + dy²)) = exp(−k dx²) exp(−k dy²), donc trois exponentielles par axe. Position non bornée : au bord,
    // l'échantillon répété garde sa vraie distance.
    const vec2 d0 = vec2(nearest) + 0.5 + offset - x;
    const vec3 dx = vec3(d0.x - 1.0, d0.x, d0.x + 1.0);
    const vec3 dy = vec3(d0.y - 1.0, d0.y, d0.y + 1.0);
    const vec3 wx = exp(-kKernel * toOutput.x * toOutput.x * dx * dx);
    const vec3 wy = exp(-kKernel * toOutput.y * toOutput.y * dy * dy);
    const vec3 sx = exp(-kKernel * dx * dx);
    const vec3 sy = exp(-kKernel * dy * dy);
    const float sampleWeight = (wx.x + wx.y + wx.z) * (wy.x + wy.y + wy.z);
    const float smoothWeight = max((sx.x + sx.y + sx.z) * (sy.x + sy.y + sy.z), 1e-6);

    // Sommes en YCoCg (la conversion est linéaire).
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 lo = vec3(1e30);
    vec3 hi = vec3(-1e30);
    vec3 sampleSum = vec3(0.0);
    float alpha = 0.0;
    for (int i = 0; i < 9; ++i)
    {
        const vec4 c = texelFetch(scene, clamp(nearest + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), renderSize - 1), 0);
        const vec3 y = toYCoCg(max(c.rgb, vec3(0.0)));
        m1 += y;
        m2 += y * y;
        lo = min(lo, y);
        hi = max(hi, y);
        sampleSum += (wx[i % 3] * wy[i / 3]) * y;
        alpha += (sx[i % 3] * sy[i / 3]) * c.a;
    }
    alpha /= smoothWeight;
    const vec2 motion = texelFetch(motionTexture, closestP, 0).rg;
    const vec2 previousUv = uv + vec2(-motion.x, motion.y);

    bool uniformArea = false;
#ifdef OROSMO_UNIFORM_AREA
    // Voisinage presque uni : l'écrêtage y ramènerait l'historique, et le résultat avec lui. Sa moyenne suffit : ni l'historique ni la
    // reconstruction lissée ne sont lus. Échantillons tous trop loin du pixel (petite échelle de rendu) : leur poids ne dit plus rien.
    uniformArea = pc.flags.z > 0.5 && sampleWeight > 1e-6 && all(lessThanEqual(hi - lo, vec3(OROSMO_UNIFORM_AREA)));
#endif
    float historyWeight = 0.0;
    vec3 history = vec3(0.0);
    const bool inside = all(greaterThanEqual(previousUv, vec2(0.0))) && all(lessThanEqual(previousUv, vec2(1.0)));
    if (pc.flags.x < 0.5 && inside)
    {
        const ivec2 pp = clamp(ivec2(previousUv * outputF), ivec2(0), ivec2(outputF) - 1);
        const vec4 info = texelFetch(historyInfo, pp, 0);
        const float tolerance = max(pc.params.z, 1e-3);
        const float motionDelta = length((info.gb - motion) * outputF);
        const float keep = 1.0 - saturate((motionDelta - tolerance) / tolerance);
        historyWeight = min(info.r, pc.params.x) * keep;
        if (historyWeight > 0.0 && !uniformArea)
        {
            history = toYCoCg(sampleHistory(previousUv, outputF));
            if (pc.flags.z > 0.5)
            {
                const vec3 mean = m1 / 9.0;
                const vec3 sigma = sqrt(max(m2 / 9.0 - mean * mean, vec3(0.0)));
                history = clipToBox(max(lo, mean - pc.params.y * sigma), min(hi, mean + pc.params.y * sigma), history);
            }
        }
    }
    // Lissage seulement tant que l'historique est faible (première image, rejet) : sinon il ajouterait du flou à chaque image. Le nombre
    // de lectures vient de l'application : une constante ferait dérouler la boucle et fusionner ces lectures avec les premières, dont les
    // résultats resteraient alors tous en registre jusqu'ici.
    vec3 sum = historyWeight * history + sampleSum;
    const float smoothFactor = pc.params.w * saturate(1.0 - 2.0 * historyWeight);
    if (smoothFactor > 0.0 && !uniformArea)
    {
        vec3 smoothSum = vec3(0.0);
        for (int i = 0; i < int(pc.sample0.z); ++i)
        {
            const vec3 c = texelFetch(scene, clamp(nearest + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), renderSize - 1), 0).rgb;
            smoothSum += (sx[i % 3] * sy[i / 3]) * toYCoCg(max(c, vec3(0.0)));
        }
        sum += (smoothFactor / smoothWeight) * smoothSum;
    }
    const float total = historyWeight + sampleWeight + smoothFactor;
    const vec3 result = fromYCoCg(uniformArea ? sampleSum / sampleWeight : sum / max(total, 1e-6));
    outColor = vec4(max(result, vec3(0.0)), alpha);
    outInfo = vec4(total, motion, 0.0);
#ifdef OROSMO_TAAU_OUTPUT
    outFinal = outColor;
#endif
}
