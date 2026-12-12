#version 450
// REN-20c (M10 bis L13) : TAAU, résolution d'une image À LA TAILLE DE SORTIE (une invocation par pixel de sortie). Entrées : scène
// courante à la résolution de rendu (jitter de Halton), vecteurs de mouvement (AOV, (NDC courant − NDC précédent) / 2, sans jitter)
// et profondeur (reverse-Z, facultative), historique de l'image précédente à la taille de sortie (couleur et information). Étapes
// (voir include/orosmo/renderer/taau.hpp) :
//   1. les 3 × 3 pixels de rendu autour du pixel de sortie : échantillon de chacun en (i + 0,5 + décalage du jitter) ; poids
//      exp(−2,29 d²), d en pixels de SORTIE (Karis) ; moments YCoCg (boîte de variance) ; reconstruction lissée (même gaussienne en
//      pixels de RENDU) ; pixel le plus proche de la caméra (profondeur maximale en reverse-Z), dont on prend le mouvement ;
//   2. reprojection : uv précédent = uv + (−mouvement.x, mouvement.y) (v descend quand y NDC monte, repère A26) ; hors de l'image :
//      historique rejeté ; historique en Catmull-Rom (5 lectures bilinéaires) ;
//   3. rejet progressif si le mouvement diffère de celui de l'historique ; écrêtage dans la boîte moyenne ± gamma × écart type
//      (∩ min/max), vers son centre ;
//   4. moyenne pondérée : (W·historique + Σ w·échantillon + ε·lissée) / (W + Σ w + ε), W borné ; ε seulement si W < 0,5.
// Sorties : 0 couleur accumulée (RGBA16F, alpha de la scène), 1 information (poids accumulé, mouvement, 0).
// Les valeurs sont accumulées telles quelles (image tonemappée, place de la passe « upscale ») : pas de compression 1 / (1 + L).
#include "post_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene;         // résolution de rendu, plus proche
layout(set = 1, binding = 1) uniform sampler2D motionTexture; // résolution de rendu, plus proche
layout(set = 1, binding = 2) uniform sampler2D depthTexture;  // résolution de rendu (flags.y = 0 : non lue)
layout(set = 1, binding = 3) uniform sampler2D historyColor;  // taille de sortie, bilinéaire (Catmull-Rom)
layout(set = 1, binding = 4) uniform sampler2D historyInfo;   // taille de sortie, plus proche

layout(push_constant) uniform Push
{
    vec4 sample0; // xy : décalage de l'échantillon (pixels de rendu) ; zw : inutilisés
    vec4 params;  // x : poids accumulé maximal, y : gamma de l'écrêtage, z : tolérance de mouvement (pixels de sortie), w : ε du lissage
    vec4 flags;   // x : 1 = historique ignoré, y : 1 = profondeur lue, z : 1 = écrêtage
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outInfo;

const float kKernel = 2.29; // exp(−2,29 d²) : Blackman-Harris approchée (Karis 2014)

vec3 toYCoCg(vec3 c) { return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b); }
vec3 fromYCoCg(vec3 c) { return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }

// Ramène q dans la boîte [lo, hi] le long du segment vers son centre (Playdead, « Temporal Reprojection Anti-Aliasing in INSIDE »).
vec3 clipToBox(vec3 lo, vec3 hi, vec3 q)
{
    const vec3 center = 0.5 * (hi + lo);
    const vec3 extent = 0.5 * (hi - lo) + 1e-5;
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

    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 lo = vec3(1e30);
    vec3 hi = vec3(-1e30);
    vec3 sampleSum = vec3(0.0);
    float sampleWeight = 0.0;
    vec4 smoothSum = vec4(0.0);
    float smoothWeight = 0.0;
    float closest = -1.0;
    ivec2 closestP = clamp(nearest, ivec2(0), renderSize - 1);
    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            const ivec2 q = nearest + ivec2(dx, dy);
            const ivec2 qc = clamp(q, ivec2(0), renderSize - 1);
            const vec4 c = texelFetch(scene, qc, 0);
            const vec3 rgb = max(c.rgb, vec3(0.0));
            const vec3 y = toYCoCg(rgb);
            m1 += y;
            m2 += y * y;
            lo = min(lo, y);
            hi = max(hi, y);
            // Distance de l'échantillon (position non bornée : au bord, l'échantillon répété garde sa vraie distance).
            const vec2 d = (vec2(q) + 0.5 + offset) - x;
            const vec2 dOut = d * toOutput;
            const float w = exp(-kKernel * dot(dOut, dOut));
            sampleSum += w * rgb;
            sampleWeight += w;
            const float ws = exp(-kKernel * dot(d, d));
            smoothSum += ws * vec4(rgb, c.a);
            smoothWeight += ws;
            if (pc.flags.y > 0.5)
            {
                const float depth = texelFetch(depthTexture, qc, 0).r; // reverse-Z : plus grand = plus proche
                if (depth > closest)
                {
                    closest = depth;
                    closestP = qc;
                }
            }
        }
    }
    const vec4 smoothColor = smoothSum / max(smoothWeight, 1e-6);
    const vec2 motion = texelFetch(motionTexture, closestP, 0).rg;
    const vec2 previousUv = uv + vec2(-motion.x, motion.y);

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
        if (historyWeight > 0.0)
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
    // Lissage seulement tant que l'historique est faible (première image, rejet) : sinon il ajouterait du flou à chaque image.
    const float smoothFactor = pc.params.w * saturate(1.0 - 2.0 * historyWeight);
    const float total = historyWeight + sampleWeight + smoothFactor;
    const vec3 result = (historyWeight * fromYCoCg(history) + sampleSum + smoothFactor * smoothColor.rgb) / max(total, 1e-6);
    outColor = vec4(max(result, vec3(0.0)), smoothColor.a);
    outInfo = vec4(total, motion, 0.0);
}
