#version 450
// REN-15 (M10 L3) : réflexions écran (SsrFeature, include/orosmo/renderer/ssr.hpp). Suit le rayon réfléchi de chaque pixel assez
// lisse dans l'image (marche linéaire, ou Hi-Z avec OROSMO_SSR_HIZ) et écrit, là où il touche quelque chose, la scène avec la
// réflexion trouvée (alpha 1 ; ailleurs rien, la cible est effacée à 0 : ssr_composite.frag ne reporte que ces pixels) :
//   couleur + intensité × confiance × S × (touché − E)
// S : part spéculaire du matériau (table BRDF de l'IBL avec OROSMO_SSR_IBL, approximation analytique sinon) ; E : reflet de
// l'environnement déjà reçu par le matériau (0 sans IBL). Confiance nulle (rayon perdu, hors de l'écran) : le pixel ne change pas.
// Groupe 0 : image (FrameData 2 ; IBL 5 à 7). Groupe 1 : scène (0), AOV normales (1) et réflectance (2), profondeur de la scène (3),
// pyramide de la profondeur la plus proche et la plus lointaine (5, OROSMO_SSR_HIZ). Mêmes parcours que
// ssrTraceLinear / ssrTraceHiZ (ssr.cpp). La confiance comprend ssrThicknessFade et ssrTowardCameraFade ; la couleur touchée est
// lue en bilinéaire sur le cône du reflet (ssrConeRadius, neuf lectures fixes).
// Rayons guides : avec OROSMO_SSR_GUIDE, le programme n'écrit que l'uv touchée, pour un pixel sur `target.z` dans chaque sens (−1 :
// rien touché, −2 : ne reflète pas) ; avec OROSMO_SSR_GUIDED, chaque pixel lit les quatre guides qui l'entourent (7) : d'accord entre
// eux, son rayon part juste avant leurs points touchés ; sinon il part du pixel. Le point touché est toujours celui de son propre rayon.

#include "../../include/orosmo/math.glsl"
#include "../../include/orosmo/coords.glsl"
#include "../frame_data.glsl"
#ifdef OROSMO_SSR_IBL
#include "../../include/orosmo/pbr.glsl" // baseReflectance, lue par ibl.glsl
#include "../ibl.glsl"
#endif
#ifdef OROSMO_GI
#include "../gi.glsl" // M10 L6 : sondes de reflet de GiFeature (E les comprend là où elles couvrent le point)
#endif
#include "ssr_common.glsl"

layout(location = 0) in vec2 uv;
#ifdef OROSMO_SSR_GUIDE
layout(location = 0) out vec2 outHit;
#else
layout(location = 0) out vec4 outColor;
#endif

layout(set = 1, binding = 0) uniform sampler2D sceneColor;
layout(set = 1, binding = 1) uniform sampler2D aovNormals;     // octaédrique dans [0, 1] ; < 0 : pas de géométrie
layout(set = 1, binding = 2) uniform sampler2D aovReflectance; // rgb : racine carrée de F0, a : rugosité
layout(set = 1, binding = 3) uniform sampler2D sceneDepth;     // z inversé ; 0 : pas de géométrie
#ifdef OROSMO_SSR_HIZ
layout(set = 1, binding = 5) uniform sampler2D hiz; // ssr_hiz.comp : x la plus proche, y la plus lointaine et l'épaisseur (ssrScreenDepth), à partir du niveau 1
#endif
#ifdef OROSMO_SSR_GUIDED
layout(set = 1, binding = 7) uniform sampler2D guides;
#endif

layout(push_constant) uniform Push
{
    vec4 fades; // x : début de l'atténuation par la rugosité, y : rugosité maximale, z : bord, w : intensité
    vec4 ray;   // x : longueur, y : épaisseur, z : pas, w : dernier niveau de la pyramide
    vec4 size;  // xy : taille de l'image en pixels, zw : son inverse
    vec4 target; // xy : inverse de la taille couverte par la cible, en pixels (ssr_tiles.vert), z : pixels entre deux rayons guides
} pc;

const int kRefineSteps = 6;
const float kGuideAgreement = 6.0; // écart accepté entre les points touchés par quatre guides voisins, en part de leur espacement

ivec2 texelOf(vec2 p, ivec2 size) { return clamp(ivec2(floor(p * vec2(size))), ivec2(0), size - 1); }

// Ce que trouve une marche : rien de plus ne reste vivant pendant la boucle (registres : le shader doit tenir en SIMD16 sur Intel).
struct Hit
{
    float t;           // le long du rayon, -1 : rien
    vec2 uv;           // point touché
    float penetration; // profondeur du rayon derrière la surface touchée
    float pixels;      // longueur du rayon jusque-là, en pixels
};
const Hit kMiss = Hit(-1.0, vec2(0.0), 0.0, 0.0);

bool orthographicView() { return frame.proj[3][3] == 1.0; }

// Profondeur linéaire ; 0 : pas de géométrie.
float linearDepthOf(float depth) { return ssrLinearDepth(depth, ssrDepthTerms(frame.proj), orthographicView()); }

float sceneDepthAt(vec2 p, ivec2 size) { return linearDepthOf(texelFetch(sceneDepth, texelOf(p, size), 0).r); }

float pixelLength(SsrRay ray, ivec2 size)
{
    vec2 d = (ray.s1 - ray.s0) * vec2(size);
    return max(max(abs(d.x), abs(d.y)), 1e-6);
}

#ifndef OROSMO_SSR_HIZ
Hit trace(SsrRay ray, int steps, float thickness)
{
    ivec2 size = ivec2(pc.size.xy);
    float onePixel = 1.0 / pixelLength(ray, size);
    float dt = max(ray.tMax / float(steps), onePixel);
    float previous = 0.0;
    for (int i = 0; i < steps; ++i)
    {
        float t = min(onePixel + dt * float(i), ray.tMax);
        float scene = sceneDepthAt(ssrRayUv(ray, t), size);
        float depth = ssrRayDepth(ray, t);
        if (scene > 0.0 && depth >= scene)
        {
            float stepDepth = abs(depth - ssrRayDepth(ray, previous));
            if (depth - scene <= thickness + stepDepth)
            {
                float lo = previous;
                float hi = t;
                for (int r = 0; r < kRefineSteps; ++r)
                {
                    float mid = 0.5 * (lo + hi);
                    float s = sceneDepthAt(ssrRayUv(ray, mid), size);
                    if (s > 0.0 && ssrRayDepth(ray, mid) >= s)
                    {
                        hi = mid;
                    }
                    else
                    {
                        lo = mid;
                    }
                }
                // Au-delà de l'épaisseur au point trouvé (le pas a sauté derrière un bord) : le rayon continue.
                float penetration = max(ssrRayDepth(ray, hi) - sceneDepthAt(ssrRayUv(ray, hi), size), 0.0);
                if (penetration <= thickness)
                {
                    return Hit(hi, ssrRayUv(ray, hi), penetration, hi * pixelLength(ray, size));
                }
            }
        }
        previous = t;
        if (t >= ray.tMax)
        {
            break;
        }
    }
    return kMiss;
}
#else
// Même parcours que ssrTraceHiZ (ssr.cpp). La boucle fait l'essentiel du coût de la passe (34 itérations par rayon en moyenne) : chaque
// opération y compte. Les profondeurs y sont des ssrScreenDepth : s.x + s.y t le long du rayon, plus grand quand il est plus près.
Hit trace(SsrRay ray, int steps, float thickness)
{
    bool orthographic = orthographicView();
    vec2 terms = ssrDepthTerms(frame.proj);
    precise vec2 p0 = ray.s0 * pc.size.xy; // `precise` : gardés tels quels, le compilateur les recalculerait à chaque itération
    precise vec2 d = (ray.s1 - ray.s0) * pc.size.xy;
    d = mix(d, vec2(1e-6), lessThan(abs(d), vec2(1e-6)));
    vec2 invD = 1.0 / d;
    precise vec2 exit0 = -p0 * invD;
    ivec2 forward = ivec2(greaterThan(d, vec2(0.0))); // bord de sortie d'une case : le suivant, ou celui de la case
    vec2 s = orthographic ? vec2(ray.q0, ray.q1 - ray.q0) : vec2(ray.k0, ray.k1 - ray.k0);
    float invS = 1.0 / (abs(s.y) < 1e-20 ? -1e-20 : s.y);
    float tMax = ray.tMax;
    int maxLevel = int(pc.ray.w);
    float t = min(abs(invD.x), abs(invD.y)); // un pixel
    float nudge = 0.01 * t;                  // passe la frontière d'une case
    ivec2 texel = ivec2(p0 + d * t);
    int level = 2;              // kStartLevel (ssr.cpp)
    bool parentFailed = false; // la case au-dessus a déjà été essayée : inutile d'y remonter avant d'en sortir (G1354)
#ifdef OROSMO_SSR_GUIDED
    vec2 corner = (floor((gl_FragCoord.xy - 0.5) / pc.target.z) + 1.0) / vec2(textureSize(guides, 0)); // entre les quatre guides
    vec4 guideX = textureGather(guides, corner, 0);
    vec4 guideY = textureGather(guides, corner, 1);
    if (all(equal(guideX, vec4(-1.0))))
    {
        return kMiss; // aucun des quatre n'a rien touché
    }
    vec2 lowest = vec2(min(min(guideX.x, guideX.y), min(guideX.z, guideX.w)), min(min(guideY.x, guideY.y), min(guideY.z, guideY.w)));
    vec2 highest = vec2(max(max(guideX.x, guideX.y), max(guideX.z, guideX.w)), max(max(guideY.x, guideY.y), max(guideY.z, guideY.w)));
    vec2 spread = (highest - lowest) * pc.size.xy;
    if (min(lowest.x, lowest.y) >= 0.0 && max(spread.x, spread.y) <= kGuideAgreement * pc.target.z)
    {
        // Le long de ce rayon, le plus proche des quatre points, un pixel avant.
        vec4 along = ((guideX * pc.size.x - p0.x) * d.x + (guideY * pc.size.y - p0.y) * d.y) / dot(d, d);
        t = max(t, min(min(along.x, along.y), min(along.z, along.w)) - t);
        texel = ivec2(p0 + d * t);
        level = 1;
        parentFailed = true;
    }
#endif
    // Deux boucles (G1417) : l'intérieure suit la pyramide jusqu'à ce que chaque rayon du groupe de pixels attende au niveau 0, l'extérieure
    // regarde alors le texel lui-même. En une seule boucle, un groupe payait les deux à chaque tour dès qu'un de ses rayons était au
    // niveau 0. Chaque rayon passe par les mêmes cases, dans le même ordre. Pas de `continue` : voir giIrradiance (Mesa 25.2).
    int left = 2 * steps; // ssrHiZIterations : deux itérations par pas
    while (left > 0 && t < tMax)
    {
        while (level > 0 && left > 0)
        {
            --left;
            ivec2 cell = texel >> level;
            vec2 exits = vec2((cell + forward) << level) * invD + exit0;
            float tExit = max(min(exits.x, exits.y), t);
            float tEnd = min(tExit, tMax);
            vec2 range = texelFetch(hiz, cell, level - 1).rg; // la plus proche, la plus lointaine avec l'épaisseur
            vec2 ends = s.x + s.y * vec2(t, tEnd);
            // Devant tout ce que couvre la case, ou derrière tout au-delà de l'épaisseur : sautée, un niveau plus haut, sauf si la case
            // au-dessus a échoué et que le rayon y est encore.
            if (min(ends.x, ends.y) > range.x || max(ends.x, ends.y) < range.y)
            {
                t = tExit + nudge;
                ivec2 next = ivec2(p0 + d * t);
                ivec2 crossed = next ^ texel;
                parentFailed = parentFailed && ((crossed.x | crossed.y) >> (level + 1)) == 0;
                texel = next;
                level = t < tMax ? (parentFailed ? level : min(level + 1, maxLevel)) : 0; // 0 : bout du rayon, sort des deux boucles
            }
            else
            {
                // Rien à toucher avant la plus proche (ou, en revenant, la plus lointaine) : le rayon y va tout droit, puis descend. À
                // profondeur constante, il peut toucher dès maintenant : il descend sur place.
                float plane = s.y < 0.0 ? range.x : range.y;
                t = abs(s.y) < 1e-20 ? t : min(max(t, (plane - s.x) * invS), tEnd);
                texel = ivec2(p0 + d * t);
                --level;
                parentFailed = true;
            }
        }
        if (left > 0 && t < tMax)
        {
            --left;
            vec2 exits = vec2(texel + forward) * invD + exit0;
            float tExit = max(min(exits.x, exits.y), t);
            float tEnd = min(tExit, tMax);
            vec2 range = ssrScreenRange(texelFetch(sceneDepth, min(texel, ivec2(pc.size.xy) - 1), 0).r, terms, thickness, orthographic);
            vec2 ends = s.x + s.y * vec2(t, tEnd);
            float nearest = max(ends.x, ends.y);
            if (min(ends.x, ends.y) <= range.x && nearest >= range.y)
            {
                // Intersection avec la profondeur du texel, bornée à la traversée du texel.
                t = min(max(t, (range.x - s.x) * invS), tEnd);
                vec2 travelled = d * t;
                vec2 depths = ssrScreenDepth(vec2(nearest, range.x), orthographic);
                return Hit(t, (p0 + travelled) * pc.size.zw, max(depths.x - depths.y, 0.0), max(abs(travelled.x), abs(travelled.y)));
            }
            t = tExit + nudge;
            ivec2 next = ivec2(p0 + d * t);
            ivec2 crossed = next ^ texel;
            parentFailed = parentFailed && ((crossed.x | crossed.y) >> 1) == 0;
            texel = next;
            level = parentFailed ? 0 : 1; // la pyramide a toujours huit niveaux (kPyramidLevels, ssr.cpp), quelle que soit l'image
        }
    }
    return kMiss;
}
#endif

// Position en espace de vue du pixel `p` (uv) à la profondeur linéaire `linearDepth` : l'inverse des lignes x, y et w d'une projection
// sans cisaillement (perspective ou orthographique, décentrée ou non, décalage de l'anticrénelage compris).
vec3 viewPositionAt(vec2 p, float linearDepth)
{
    float w = frame.proj[3][3] - linearDepth * frame.proj[2][3];
    vec2 clip = vec2(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0) * w;
    return vec3((clip + linearDepth * frame.proj[2].xy - frame.proj[3].xy) / vec2(frame.proj[0][0], frame.proj[1][1]), -linearDepth);
}

// z de vue du plan proche (NDC z = 1 : profondeur inversée).
float nearPlaneZ() { return (frame.proj[3][3] - frame.proj[3][2]) / (frame.proj[2][2] - frame.proj[2][3]); }

// Ce qui reflète au pixel, en espace de vue.
struct Mirror
{
    vec3 position;
    vec3 normal;
    vec3 view;      // de la caméra vers le point
    vec3 reflected; // rayon réfléchi
};

Mirror mirrorAt(vec2 p, float linearDepth, vec2 encodedNormal)
{
    Mirror m;
    m.position = viewPositionAt(p, linearDepth);
    m.view = orthographicView() ? vec3(0.0, 0.0, -1.0) : normalize(m.position);
    m.normal = mat3(frame.view) * octDecode(encodedNormal); // unitaire : `view` est une rotation et un déplacement
    m.reflected = reflect(m.view, m.normal);
    return m;
}

// Le pixel peut refléter : assez lisse, avec de la géométrie, réglages non nuls.
bool reflective(ivec2 texel, out float depth, out vec2 encodedNormal)
{
    depth = 0.0;
    encodedNormal = vec2(-1.0);
    if (pc.fades.w <= 0.0 || ssrRoughnessFade(texelFetch(aovReflectance, texel, 0).a, pc.fades.x, pc.fades.y) <= 0.0)
    {
        return false;
    }
    depth = linearDepthOf(texelFetch(sceneDepth, texel, 0).r);
    encodedNormal = texelFetch(aovNormals, texel, 0).rg;
    return depth > 0.0 && encodedNormal.x >= 0.0;
}

Hit traceMirror(Mirror m, float linearDepth)
{
    // Départ décalé le long de la normale (évite de se toucher soi-même), proportionnellement à la distance.
    SsrRay ray = ssrMakeRay(m.position + m.normal * (0.002 * linearDepth), m.reflected, frame.proj, pc.ray.x, nearPlaneZ());
    if (!ray.valid || ray.tMax <= 0.0)
    {
        return kMiss;
    }
    return trace(ray, int(pc.ray.z), pc.ray.y);
}

#ifdef OROSMO_SSR_GUIDE
void main()
{
    ivec2 texel = min(ivec2(gl_FragCoord.xy) * int(pc.target.z), ivec2(pc.size.xy) - 1);
    float depth;
    vec2 encoded;
    if (!reflective(texel, depth, encoded))
    {
        discard;
    }
    Mirror mirror = mirrorAt((vec2(texel) + 0.5) * pc.size.zw, depth, encoded);
    Hit hit = kMiss;
    if (ssrTowardCameraFade(mirror.reflected.z) > 0.0)
    {
        hit = traceMirror(mirror, depth);
    }
    outHit = hit.t < 0.0 ? vec2(-1.0) : hit.uv;
}
#else
void main()
{
    // Rien à refléter, ou rayon qui revient vers la caméra : le pixel n'est pas écrit, la composition le saute.
    ivec2 texel = ivec2(gl_FragCoord.xy);
    float depth;
    vec2 encoded;
    if (!reflective(texel, depth, encoded))
    {
        discard;
    }
    Mirror start = mirrorAt(gl_FragCoord.xy * pc.size.zw, depth, encoded);
    if (ssrTowardCameraFade(start.reflected.z) <= 0.0)
    {
        discard;
    }
    Hit hit = traceMirror(start, depth);
    if (hit.t < 0.0)
    {
        discard; // rien de touché (ou hors de l'écran) : le reflet de l'environnement reste
    }

    // Relu et recalculé depuis `uv`, au lieu de garder ces valeurs en registres pendant la marche.
    vec4 reflectance = textureLod(aovReflectance, uv, 0.0);
    float roughness = reflectance.a;
    Mirror mirror = mirrorAt(uv, linearDepthOf(textureLod(sceneDepth, uv, 0.0).r), textureLod(aovNormals, uv, 0.0).rg);
    vec3 r = mirror.reflected;
    float confidence = ssrRoughnessFade(roughness, pc.fades.x, pc.fades.y) * ssrEdgeFade(hit.uv, pc.fades.z) *
                       ssrDistanceFade(hit.t) * ssrThicknessFade(hit.penetration, pc.ray.y) * ssrTowardCameraFade(r.z);
    vec2 hitNormalEncoded = textureLod(aovNormals, hit.uv, 0.0).rg;
    if (hitNormalEncoded.x >= 0.0)
    {
        vec3 hitNormal = mat3(frame.view) * octDecode(hitNormalEncoded);
        confidence *= clamp(-dot(hitNormal, r) * 4.0, 0.0, 1.0); // face arrière : rien
    }
    if (confidence <= 0.0)
    {
        discard;
    }

    // Part spéculaire du matériau, et reflet de l'environnement qu'il a déjà reçu : seulement pour un rayon qui a touché.
    float nDotV = max(dot(mirror.normal, -mirror.view), 1e-4);
    vec3 f0 = reflectance.rgb * reflectance.rgb;
#ifdef OROSMO_SSR_IBL
    vec2 ab = textureLod(iblBrdfLut, vec2(nDotV, roughness), 0.0).rg;
    vec3 specular = f0 * ab.x + ab.y;
    vec3 worldReflection = mat3(frame.invView) * r;
    vec3 environment = textureLod(iblEnvironment, worldReflection, roughness * ibl.params.z).rgb * ibl.params.y;
#else
    vec3 specular = ssrEnvBrdfApprox(f0, roughness, nDotV);
    vec3 environment = vec3(0.0);
#endif
#ifdef OROSMO_GI
    {
        float cover;
        vec3 probe = giReflection((frame.invView * vec4(mirror.position, 1.0)).xyz, mat3(frame.invView) * r, roughness, cover);
        environment = mix(environment, probe, cover);
    }
#endif

    // Couleur touchée : bilinéaire, moyennée sur le cône du reflet (centre, quatre lectures à mi-rayon, quatre au rayon, tournées
    // de 45 degrés ; motif fixe, sans bruit d'une image à l'autre).
    float radius = ssrConeRadius(roughness, hit.pixels);
    vec3 hitColor = textureLod(sceneColor, hit.uv, 0.0).rgb;
    if (radius >= 0.5)
    {
        const vec2 kTaps[8] = vec2[8](vec2(0.5, 0.0), vec2(0.0, 0.5), vec2(-0.5, 0.0), vec2(0.0, -0.5), vec2(0.7071, 0.7071),
                                      vec2(-0.7071, 0.7071), vec2(-0.7071, -0.7071), vec2(0.7071, -0.7071));
        for (int i = 0; i < 8; ++i)
        {
            hitColor += textureLod(sceneColor, clamp(hit.uv + kTaps[i] * radius * pc.size.zw, vec2(0.0), vec2(1.0)), 0.0).rgb;
        }
        hitColor /= 9.0;
    }
    vec3 reflection = pc.fades.w * confidence * specular * (hitColor - environment);
    outColor = vec4(max(textureLod(sceneColor, uv, 0.0).rgb + reflection, vec3(0.0)), 1.0);
}
#endif
