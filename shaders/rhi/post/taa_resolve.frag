#version 450
// REN-19 : TAA, résolution d'une image. Entrées : scène courante (jitter de Halton, HDR ou LDR), vecteurs de mouvement (AOV, REN-21),
// profondeur (AOV linéaire, ou celle de la scène : G1436), historique de l'image précédente (couleur accumulée et information). Étapes :
//   1. voisinage 3×3 de la scène : moments dans l'espace YCoCg des couleurs compressées c / (1 + L) (poids anti-lucioles,
//      réversible : l'accumulation reste en HDR), et texel le plus proche (profondeur minimale) dont on prend le mouvement ;
//   2. reprojection : uv précédent = uv - mouvement (le mouvement est (NDC courant - NDC précédent) / 2, sans jitter ; v descend
//      quand y NDC monte, repère A26) ; hors de l'image : historique rejeté ;
//   3. rejet : aucune profondeur de l'historique (3×3 autour du point reprojeté) à moins de `depthTolerance` (relatif) de celle du
//      pixel (désocclusion, coupure de scène), ou mouvement trop différent de celui de l'historique (rejet progressif) ;
//   4. écrêtage de l'historique dans la boîte moyenne ± gamma × écart type (∩ min/max), vers son centre ;
//   5. mélange : poids de l'image courante 1 / n (n images accumulées, au plus maxAccumulatedFrames ; 1 après un rejet).
// Sorties : couleur accumulée (RGBA16F, alpha de la scène), information (RGBA16F : profondeur gardée du pixel, son mouvement, n) ;
// OROSMO_TAA_SCENE_OUTPUT : avant elles, la même couleur dans la couleur de rechange de la scène, ou dans l'image affichée (G1492).
// G1430 : ce sont les calculs qui coûtent, plus que les lectures. D'où : profondeurs 3×3 par quatre textureGather, dans l'ordre d'avant (à
// profondeur égale, le premier texel gagne) ; celles de l'historique seulement si le texel reprojeté ne suffit pas (« au moins une des
// 9 » est décidé par la première qui convient) ; bords bornés par l'échantillonneur ; divisions faites une fois par l'application.
// ATTENTION : sans OROSMO_STABLE_CLIP (G1495), l'historique relu à chaque image est sensible aux arrondis. Écrire autrement le passage en YCoCg (facteurs réunis, axes à une
// autre échelle) ou l'ordre des sommes du voisinage changeait 380 à 450 pixels des contours dans `--scene anim`, jusqu'à 18/255.
#include "post_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D scene; // échantillonneurs au plus proche, bords bornés, sauf historyColor
layout(set = 1, binding = 1) uniform sampler2D motionTexture;
layout(set = 1, binding = 2) uniform sampler2D depthTexture; // profondeur de la scène, ou AOV de profondeur linéaire (voir plus bas)
layout(set = 1, binding = 3) uniform sampler2D historyColor; // échantillonneur linéaire
layout(set = 1, binding = 4) uniform sampler2D historyInfo;

layout(push_constant) uniform Push
{
    vec4 params; // x : images accumulées au plus, y : gamma de l'écrêtage, z : inverse de la tolérance de mouvement (px), w : inutilisé
    vec4 flags;  // x : 1 = historique ignoré (réinitialisation), y : 1 = écrêtage
    vec4 depth;  // xy : profondeur gardée d'une profondeur lue (packDepth) ; zw : bornes tolérées, en facteurs de cette valeur (taa.cpp)
    vec4 size;   // xy : taille de la scène, zw : son inverse
} pc;

layout(location = 0) in vec2 uv;
#ifdef OROSMO_TAA_SCENE_OUTPUT
layout(location = 0) out vec4 outScene;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec4 outInfo;
#else
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outInfo;
#endif

// G1495 : marge de la boîte d'écrêtage. OROSMO_STABLE_CLIP (`stableClip` des réglages) : deux pas d'un demi-flottant proche de 1, pour que
// l'arrondi de l'historique ne l'en sorte pas là où un canal YCoCg ne varie pas ; et le raccourci des zones unies (écart relatif à la
// luminance : un demi-niveau affiché),
// sauf avec OROSMO_NO_UNIFORM_AREA (référence des tests).
#ifdef OROSMO_STABLE_CLIP
const float kClipMargin = 1e-3;
#ifndef OROSMO_NO_UNIFORM_AREA
#define OROSMO_UNIFORM_AREA (1.0 / 256.0)
#endif
#else
const float kClipMargin = 1e-5;
#endif

// Couleur compressée c / (1 + L), en YCoCg.
vec3 encode(vec3 color)
{
    vec3 c = max(color, vec3(0.0));
    c = c / (1.0 + luminance(c));
    return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}
// 1 - L vaut 1 / (1 + L_hdr) : la borne 2^-16 couvre jusqu'au maximum de RGBA16F (65504), sans écraser les valeurs HDR.
vec3 decode(vec3 y)
{
    const vec3 t = vec3(y.x + y.y - y.z, y.x + y.z, y.x - y.y - y.z);
    return t / max(1.0 - luminance(t), 1.0 / 65536.0);
}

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

// Profondeur gardée dans un demi-flottant (taa.cpp, `packedDepth`) : proportionnelle à l'inverse de la profondeur linéaire (à la
// profondeur en projection orthographique). 0 : pas de géométrie.
#ifdef OROSMO_TAA_LINEAR_DEPTH
// AOV de profondeur linéaire (défaut, `TaaSettings::sceneDepth` faux) : la plus petite est la plus proche, 0 sans géométrie.
const float kNothing = 1e30;
bool nearer(float depth, float than) { return depth > 0.0 && depth < than; }
float packDepth(float depth) { return depth > 0.0 && depth < kNothing ? min(pc.depth.x / depth + pc.depth.y * depth, 65504.0) : 0.0; }
#else
// Profondeur de la scène, z inversé : la plus grande est la plus proche, 0 sans géométrie. La profondeur gardée en est affine.
const float kNothing = 0.0;
bool nearer(float depth, float than) { return depth > than; }
float packDepth(float depth) { return depth > 0.0 ? min(pc.depth.x + pc.depth.y * depth, 65504.0) : 0.0; }
#endif

// Une des profondeurs gardées est-elle à moins de `depthTolerance` (relatif) ? `range` : milieu et demi-largeur de l'intervalle.
bool anyInRange(vec4 packedDepths, vec2 range) { return any(lessThanEqual(abs(packedDepths - range.x), vec4(range.y))); }

void main()
{
    const vec2 texel = pc.size.zw;
    const ivec2 p = ivec2(uv * pc.size.xy);
    const vec2 corner = vec2(p) * texel;
    // Quatre carrés de 2 × 2 texels autour des coins de p : (x, y, z, w) = bas gauche, bas droite, haut droite, haut gauche.
    const vec4 d00 = textureGather(depthTexture, corner);
    const vec4 d10 = textureGather(depthTexture, vec2(corner.x + texel.x, corner.y));
    const vec4 d01 = textureGather(depthTexture, vec2(corner.x, corner.y + texel.y));
    const vec4 d11 = textureGather(depthTexture, corner + texel);
    const float depths[9] = float[9](d00.w, d00.z, d10.z, d00.x, d00.y, d10.y, d01.x, d01.y, d11.y);

    // Avant les couleurs, dans une boucle à part : les seize profondeurs ne restent pas en registre pendant leurs lectures (sinon le
    // compilateur d'Intel n'arrive plus au SIMD16).
    float closest = kNothing;
    vec2 closestOffset = vec2(0.0);
    for (int i = 0; i < 9; ++i)
    {
        if (nearer(depths[i], closest))
        {
            closest = depths[i];
            closestOffset = vec2(i % 3 - 1, i / 3 - 1);
        }
    }
    const float ownDepth = packDepth(depths[4]);
    const float reference = packDepth(closest);

    // Centres des trois colonnes et des trois lignes.
    const vec3 columns = vec3(uv.x - texel.x, uv.x, uv.x + texel.x);
    const vec3 rows = vec3(uv.y - texel.y, uv.y, uv.y + texel.y);
    const vec4 center = textureLod(scene, uv, 0.0);
    const vec3 current = encode(center.rgb);
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    vec3 lo = vec3(1e30);
    vec3 hi = vec3(-1e30);
    for (int i = 0; i < 9; ++i)
    {
        const vec3 c = encode(textureLod(scene, vec2(columns[i % 3], rows[i / 3]), 0.0).rgb);
        m1 += c;
        m2 += c * c;
        lo = min(lo, c);
        hi = max(hi, c);
    }
    const vec2 ownMotion = textureLod(motionTexture, uv, 0.0).rg;
    const vec2 motion = textureLod(motionTexture, uv + closestOffset * texel, 0.0).rg;
    const vec2 previousUv = uv + vec2(-motion.x, motion.y);

    float frames = 1.0;
    vec3 result = center.rgb; // historique rejeté : la couleur courante sort telle quelle (sans compression puis expansion)
    if (pc.flags.x < 0.5 && previousUv == clamp(previousUv, 0.0, 1.0))
    {
        const vec4 info = textureLod(historyInfo, previousUv, 0.0);
        const vec2 bounds = reference * pc.depth.zw;
        const vec2 range = vec2(0.5 * (bounds.x + bounds.y), 0.5 * (bounds.y - bounds.x));
        bool depthOk = abs(info.r - range.x) <= range.y;
        if (!depthOk) // une des neuf autour du texel reprojeté
        {
            const vec2 around = floor(previousUv * pc.size.xy);
            for (int i = 0; i < 4 && !depthOk; ++i)
            {
                depthOk = anyInRange(textureGather(historyInfo, (around + vec2(i & 1, i >> 1)) * texel), range);
            }
        }
        const float motionDelta = length((info.gb - motion) * pc.size.xy);
        const float reject = depthOk ? saturate(motionDelta * pc.params.z - 1.0) : 1.0;
        bool uniformArea = false;
#ifdef OROSMO_UNIFORM_AREA
        // Voisinage presque uni : l'écrêtage y ramènerait l'historique, la couleur du pixel suffit, sans le lire.
        uniformArea = pc.flags.y > 0.5 && all(lessThanEqual(hi - lo, vec3(hi.x * OROSMO_UNIFORM_AREA)));
        frames = uniformArea ? mix(min(info.a + 1.0, pc.params.x), 1.0, reject) : 1.0;
#endif
        if (reject < 1.0 && !uniformArea)
        {
            vec3 history = encode(textureLod(historyColor, previousUv, 0.0).rgb);
            if (pc.flags.y > 0.5)
            {
                const vec3 mean = m1 * (1.0 / 9.0);
                const vec3 sigma = sqrt(max(m2 * (1.0 / 9.0) - mean * mean, vec3(0.0)));
                history = clipToBox(max(lo, mean - pc.params.y * sigma), min(hi, mean + pc.params.y * sigma), history);
            }
            const float accumulated = min(info.a + 1.0, pc.params.x);
            result = decode(mix(history, current, mix(1.0 / accumulated, 1.0, reject)));
            frames = mix(accumulated, 1.0, reject);
        }
    }
    outColor = vec4(result, center.a);
    outInfo = vec4(ownDepth, ownMotion, frames);
#ifdef OROSMO_TAA_SCENE_OUTPUT
    outScene = outColor;
#endif
}
