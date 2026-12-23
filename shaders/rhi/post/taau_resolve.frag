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
// G1431 : ce sont les calculs qui coûtent, plus que les lectures : bords bornés par l'échantillonneur, profondeurs par quatre
// textureGather, divisions faites une fois par l'application, exponentielles par axe. Et peu de valeurs vivantes à la fois : avec les
// neuf couleurs gardées pour la reconstruction lissée, le compilateur d'Intel ne produisait que du SIMD8 (deux fois moins de pixels par
// fil).
// Les valeurs sont accumulées telles quelles (image tonemappée, place de la passe « upscale ») : pas de compression 1 / (1 + L).
#include "post_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene;         // résolution de rendu, plus proche, bords bornés (comme les autres)
layout(set = 1, binding = 1) uniform sampler2D motionTexture; // résolution de rendu, plus proche
layout(set = 1, binding = 2) uniform sampler2D depthTexture;  // résolution de rendu (flags.y = 0 : non lue)
layout(set = 1, binding = 3) uniform sampler2D historyColor;  // taille de sortie, bilinéaire (Catmull-Rom)
layout(set = 1, binding = 4) uniform sampler2D historyInfo;   // taille de sortie, plus proche

layout(push_constant) uniform Push
{
    vec4 sample0;    // xy : décalage de l'échantillon (pixels de rendu) ; z : lectures de la reconstruction lissée (9) ; w : inutilisé
    vec4 params;     // x : poids accumulé maximal, y : gamma de l'écrêtage, z : inverse de la tolérance de mouvement (px de sortie), w : ε
    vec4 flags;      // x : 1 = historique ignoré, y : 1 = profondeur lue, z : 1 = écrêtage
    vec4 renderSize; // xy : taille de rendu, zw : son inverse
    vec4 outputSize; // xy : taille de sortie, zw : son inverse
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outInfo;
#ifdef OROSMO_TAAU_OUTPUT
layout(location = 2) out vec4 outFinal;
#endif

const float kKernel = 2.29; // exp(−2,29 d²) : Blackman-Harris approchée (Karis 2014)

// YCoCg à l'échelle (4, 2, 4) : la boîte ne dépend pas de l'échelle de ses axes, et ces entiers évitent des multiplications par échantillon.
vec3 encode(vec3 color)
{
    const vec3 c = max(color, vec3(0.0));
    const float rb = c.r + c.b;
    return vec3(2.0 * c.g + rb, c.r - c.b, 2.0 * c.g - rb);
}
vec3 decode(vec3 y)
{
    const float rb = 0.25 * (y.x - y.z); // (r + b) / 2
    return vec3(rb + 0.5 * y.y, 0.25 * (y.x + y.z), rb - 0.5 * y.y);
}

// Ramène q dans la boîte [lo, hi] le long du segment vers son centre (Playdead, « Temporal Reprojection Anti-Aliasing in INSIDE »).
vec3 clipToBox(vec3 lo, vec3 hi, vec3 q)
{
    const vec3 center = 0.5 * (hi + lo);
    const vec3 extent = 0.5 * (hi - lo) + vec3(4e-5, 2e-5, 4e-5);
    const vec3 v = q - center;
    const vec3 unit = abs(v / extent);
    const float m = max(unit.x, max(unit.y, unit.z));
    return m > 1.0 ? center + v / m : q;
}

// Catmull-Rom en 5 lectures bilinéaires (Jimenez, « Filmic SMAA », 2016 ; coins négligés), poids renormalisés.
vec3 sampleHistory(vec2 at)
{
    const vec2 texel = pc.outputSize.zw;
    const vec2 position = at * pc.outputSize.xy;
    const vec2 t1 = floor(position - 0.5) + 0.5;
    const vec2 f = position - t1;
    const vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const vec2 w3 = f * f * (-0.5 + 0.5 * f);
    const vec2 w12 = 1.0 - w0 - w3; // les quatre poids ont pour somme 1
    const vec2 t0 = (t1 - 1.0) * texel;
    const vec2 t3 = (t1 + 2.0) * texel;
    const vec2 t12 = (t1 + w2 / w12) * texel;
    vec3 sum = textureLod(historyColor, vec2(t12.x, t0.y), 0.0).rgb * (w12.x * w0.y);
    sum += textureLod(historyColor, vec2(t0.x, t12.y), 0.0).rgb * (w0.x * w12.y);
    sum += textureLod(historyColor, t12, 0.0).rgb * (w12.x * w12.y);
    sum += textureLod(historyColor, vec2(t3.x, t12.y), 0.0).rgb * (w3.x * w12.y);
    sum += textureLod(historyColor, vec2(t12.x, t3.y), 0.0).rgb * (w12.x * w3.y);
    const float total = w12.x + w12.y - w12.x * w12.y; // 1 − les quatre coins négligés
    return sum / total;
}

void main()
{
    const vec2 texel = pc.renderSize.zw;
    const vec2 offset = pc.sample0.xy;
    // Centre du pixel de sortie en coordonnées continues de rendu (pixel i couvre [i, i + 1]).
    const vec2 x = uv * pc.renderSize.xy;
    const vec2 nearest = floor(x - offset); // son échantillon (i + 0,5 + décalage) est à moins d'un demi-pixel de x
    const vec2 middle = (nearest + 0.5) * texel;

    // Pixel le plus proche de la caméra (z inversé : le plus grand) des 3 × 3, dans l'ordre des lignes : quatre carrés de 2 × 2 texels.
    vec2 closestOffset = vec2(0.0);
    if (pc.flags.y > 0.5)
    {
        const vec2 corner = nearest * texel;
        const vec4 d00 = textureGather(depthTexture, corner); // (x, y, z, w) = bas gauche, bas droite, haut droite, haut gauche
        const vec4 d10 = textureGather(depthTexture, vec2(corner.x + texel.x, corner.y));
        const vec4 d01 = textureGather(depthTexture, vec2(corner.x, corner.y + texel.y));
        const vec4 d11 = textureGather(depthTexture, corner + texel);
        const float depths[9] = float[9](d00.w, d00.z, d10.z, d00.x, d00.y, d10.y, d01.x, d01.y, d11.y);
        float closest = -1.0;
        for (int i = 0; i < 9; ++i)
        {
            if (depths[i] > closest)
            {
                closest = depths[i];
                closestOffset = vec2(i % 3 - 1, i / 3 - 1);
            }
        }
    }

    // Poids gaussiens : exp(−k (dx² + dy²)) = exp(−k dx²) exp(−k dy²), donc trois exponentielles par axe. Position non bornée : au bord,
    // l'échantillon répété garde sa vraie distance.
    const vec2 d0 = nearest + 0.5 + offset - x;
    const vec2 toOutput = pc.outputSize.xy * texel; // pixels de sortie par pixel de rendu
    const vec3 dx = vec3(d0.x - 1.0, d0.x, d0.x + 1.0);
    const vec3 dy = vec3(d0.y - 1.0, d0.y, d0.y + 1.0);
    const vec3 dx2 = -kKernel * dx * dx;
    const vec3 dy2 = -kKernel * dy * dy;
    const vec3 wx = exp(toOutput.x * toOutput.x * dx2);
    const vec3 wy = exp(toOutput.y * toOutput.y * dy2);
    const vec3 sx = exp(dx2);
    const vec3 sy = exp(dy2);
    const float sampleWeight = (wx.x + wx.y + wx.z) * (wy.x + wy.y + wy.z);
    const float smoothScale = 1.0 / max((sx.x + sx.y + sx.z) * (sy.x + sy.y + sy.z), 1e-6);

    // Sommes en YCoCg (la conversion est linéaire).
    const vec3 columns = vec3(middle.x - texel.x, middle.x, middle.x + texel.x);
    const vec3 rows = vec3(middle.y - texel.y, middle.y, middle.y + texel.y);
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 lo = vec3(1e30);
    vec3 hi = vec3(-1e30);
    vec3 sampleSum = vec3(0.0);
    float alpha = 0.0;
    for (int j = 0; j < 3; ++j)
    {
        vec3 rowSum = vec3(0.0);
        float rowAlpha = 0.0;
        for (int i = 0; i < 3; ++i)
        {
            const vec4 c = textureLod(scene, vec2(columns[i], rows[j]), 0.0);
            const vec3 y = encode(c.rgb);
            m1 += y;
            m2 += y * y;
            lo = min(lo, y);
            hi = max(hi, y);
            rowSum += wx[i] * y;
            rowAlpha += sx[i] * c.a;
        }
        sampleSum += wy[j] * rowSum;
        alpha += sy[j] * rowAlpha;
    }
    alpha *= smoothScale;
    const vec2 motion = textureLod(motionTexture, middle + closestOffset * texel, 0.0).rg;
    const vec2 previousUv = uv + vec2(-motion.x, motion.y);

    float historyWeight = 0.0;
    vec3 sum = sampleSum;
    if (pc.flags.x < 0.5 && previousUv == clamp(previousUv, 0.0, 1.0))
    {
        const vec3 info = textureLod(historyInfo, previousUv, 0.0).rgb;
        const float motionDelta = length((info.gb - motion) * pc.outputSize.xy);
        const float keep = saturate(2.0 - motionDelta * pc.params.z);
        historyWeight = min(info.r, pc.params.x) * keep;
        if (historyWeight > 0.0)
        {
            vec3 history = encode(sampleHistory(previousUv));
            if (pc.flags.z > 0.5)
            {
                const vec3 mean = m1 * (1.0 / 9.0);
                const vec3 sigma = sqrt(max(m2 * (1.0 / 9.0) - mean * mean, vec3(0.0)));
                history = clipToBox(max(lo, mean - pc.params.y * sigma), min(hi, mean + pc.params.y * sigma), history);
            }
            sum += historyWeight * history;
        }
    }
    // Lissage seulement tant que l'historique est faible (première image, rejet) : sinon il ajouterait du flou à chaque image. Le nombre
    // de lectures vient de l'application : une constante ferait dérouler la boucle et fusionner ces lectures avec les premières, dont les
    // résultats resteraient alors tous en registre jusqu'ici.
    const float smoothFactor = pc.params.w * saturate(1.0 - 2.0 * historyWeight);
    if (smoothFactor > 0.0)
    {
        vec3 smoothSum = vec3(0.0);
        for (int i = 0; i < int(pc.sample0.z); ++i)
        {
            smoothSum += (sx[i % 3] * sy[i / 3]) * encode(textureLod(scene, vec2(columns[i % 3], rows[i / 3]), 0.0).rgb);
        }
        sum += (smoothFactor * smoothScale) * smoothSum;
    }
    const float total = historyWeight + sampleWeight + smoothFactor;
    outColor = vec4(max(decode(sum / max(total, 1e-6)), vec3(0.0)), alpha);
    outInfo = vec4(total, motion, 0.0);
#ifdef OROSMO_TAAU_OUTPUT
    outFinal = outColor;
#endif
}
