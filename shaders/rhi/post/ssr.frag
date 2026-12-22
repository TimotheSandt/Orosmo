#version 450
// REN-15 (M10 L3) : réflexions écran (SsrFeature, include/orosmo/renderer/ssr.hpp). Suit le rayon réfléchi de chaque pixel assez
// lisse dans l'image (marche linéaire, ou Hi-Z avec OROSMO_SSR_HIZ) et écrit la scène avec la réflexion trouvée :
//   couleur + intensité × confiance × S × (touché − E)
// S : part spéculaire du matériau (table BRDF de l'IBL avec OROSMO_SSR_IBL, approximation analytique sinon) ; E : reflet de
// l'environnement déjà reçu par le matériau (0 sans IBL). Confiance nulle (rayon perdu, hors de l'écran) : le pixel ne change pas.
// Groupe 0 : image (FrameData 2 ; IBL 5 à 7). Groupe 1 : scène (0), AOV normales (1), matériau (2), profondeur linéaire (3),
// albédo (4), pyramides de la profondeur la plus proche (5) et la plus lointaine (6) (OROSMO_SSR_HIZ). Mêmes parcours que
// ssrTraceLinear / ssrTraceHiZ (ssr.cpp). La confiance comprend ssrThicknessFade et ssrTowardCameraFade ; la couleur touchée est
// lue en bilinéaire sur le cône du reflet (ssrConeRadius, neuf lectures fixes).

#include "../../include/orosmo/math.glsl"
#include "../../include/orosmo/pbr.glsl"
#include "../../include/orosmo/coords.glsl"
#include "../frame_data.glsl"
#ifdef OROSMO_SSR_IBL
#include "../ibl.glsl"
#endif
#ifdef OROSMO_GI
#include "../gi.glsl" // M10 L6 : sondes de reflet de GiFeature (E les comprend là où elles couvrent le point)
#endif
#include "ssr_common.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 0) uniform sampler2D sceneColor;
layout(set = 1, binding = 1) uniform sampler2D aovNormals;  // octaédrique dans [0, 1] ; < 0 : pas de géométrie
layout(set = 1, binding = 2) uniform sampler2D aovMaterial; // rugosité, métal
layout(set = 1, binding = 3) uniform sampler2D aovDepth;    // profondeur linéaire ; 0 : pas de géométrie
layout(set = 1, binding = 4) uniform sampler2D aovAlbedo;
#ifdef OROSMO_SSR_HIZ
layout(set = 1, binding = 5) uniform sampler2D hiz;    // minimum de la profondeur linéaire (kSsrFar sans géométrie), à partir du niveau 1
layout(set = 1, binding = 6) uniform sampler2D hizFar; // maximum (0 sans géométrie), mêmes mips
#endif

layout(push_constant) uniform Push
{
    vec4 fades; // x : début de l'atténuation par la rugosité, y : rugosité maximale, z : bord, w : intensité
    vec4 ray;   // x : longueur, y : épaisseur, z : pas, w : niveaux de la pyramide
} pc;

const int kRefineSteps = 6;

ivec2 texelOf(vec2 p, ivec2 size) { return clamp(ivec2(floor(p * vec2(size))), ivec2(0), size - 1); }

float sceneDepthAt(vec2 p, ivec2 size) { return texelFetch(aovDepth, texelOf(p, size), 0).r; }

float pixelLength(SsrRay ray, ivec2 size)
{
    vec2 d = (ray.s1 - ray.s0) * vec2(size);
    return max(max(abs(d.x), abs(d.y)), 1e-6);
}

// Rend le t du point touché, ou -1 ; `penetration` : profondeur du rayon derrière la surface touchée.
float traceLinear(SsrRay ray, ivec2 size, int steps, float thickness, out float penetration)
{
    penetration = 0.0;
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
                penetration = max(ssrRayDepth(ray, hi) - sceneDepthAt(ssrRayUv(ray, hi), size), 0.0);
                if (penetration <= thickness)
                {
                    return hi;
                }
            }
        }
        previous = t;
        if (t >= ray.tMax)
        {
            break;
        }
    }
    return -1.0;
}

#ifdef OROSMO_SSR_HIZ
float traceHiZ(SsrRay ray, ivec2 size, int steps, float thickness, int levels, out float penetration)
{
    penetration = 0.0;
    vec2 size0 = vec2(size);
    vec2 d0 = (ray.s1 - ray.s0) * size0;
    float onePixel = 1.0 / pixelLength(ray, size);
    float nudge = 0.01 * onePixel;
    int maxLevel = levels - 1;
    float t = onePixel;
    int level = 0;
    for (int i = 0; i < 2 * steps && t < ray.tMax; ++i) // ssrHiZIterations : deux itérations par pas
    {
        // Taille du niveau calculée (chaîne complète : max(taille >> niveau, 1)), comme ssr_hiz.comp.
        ivec2 levelSize = max(size >> level, ivec2(1));
        vec2 p = ssrRayUv(ray, t) * size0;
        ivec2 texel0 = texelOf(p / size0, size);
        ivec2 cell = min(texel0 >> level, levelSize - 1);
        vec2 lo = vec2(cell << level);
        vec2 hi = vec2(cell.x == levelSize.x - 1 ? size0.x : float((cell.x + 1) << level),
                       cell.y == levelSize.y - 1 ? size0.y : float((cell.y + 1) << level));
        float exitT = 3.0e38;
        for (int axis = 0; axis < 2; ++axis)
        {
            if (d0[axis] > 0.0)
            {
                exitT = min(exitT, (hi[axis] - p[axis]) / d0[axis]);
            }
            else if (d0[axis] < 0.0)
            {
                exitT = min(exitT, (lo[axis] - p[axis]) / d0[axis]);
            }
        }
        float tExit = t + max(exitT, 0.0);
        float tEnd = min(tExit, ray.tMax);
        float closest;
        float farthest;
        if (level == 0)
        {
            farthest = texelFetch(aovDepth, cell, 0).r; // 0 : pas de géométrie
            closest = farthest > 0.0 ? farthest : kSsrFar;
        }
        else
        {
            closest = texelFetch(hiz, cell, level - 1).r;
            farthest = texelFetch(hizFar, cell, level - 1).r;
        }
        float r0 = ssrRayDepth(ray, t);
        float r1 = ssrRayDepth(ray, tEnd);
        // Devant tout ce que couvre la case, ou derrière tout au-delà de l'épaisseur : sautée, un niveau plus haut.
        if (max(r0, r1) < closest || min(r0, r1) - farthest > thickness)
        {
            t = tExit + nudge;
            level = min(level + 1, maxLevel);
            continue;
        }
        if (level > 0)
        {
            --level;
            continue;
        }
        penetration = max(min(r0, r1) - closest, 0.0);
        return clamp(ssrRayTAtDepth(ray, closest, t), t, tEnd);
    }
    return -1.0;
}
#endif

// Position en espace de vue du pixel `p` (uv) à la profondeur linéaire `linearDepth` : deux points de la droite de vue du pixel
// (plans NDC z = 1, le plan proche en reverse-Z, et z = 0,5), juste en perspective comme en orthographique.
vec3 viewPositionAt(vec2 p, float linearDepth, out float nearZ)
{
    vec2 ndc = vec2(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0);
    vec4 a = frame.invProj * vec4(ndc, 1.0, 1.0);
    vec4 b = frame.invProj * vec4(ndc, 0.5, 1.0);
    a /= a.w;
    b /= b.w;
    nearZ = a.z;
    float s = (-linearDepth - a.z) / (b.z - a.z);
    return a.xyz + s * (b.xyz - a.xyz);
}

void main()
{
    vec4 scene = texture(sceneColor, uv);
    outColor = scene;
    ivec2 size = textureSize(aovDepth, 0);
    ivec2 texel = texelOf(uv, size);
    float linearDepth = texelFetch(aovDepth, texel, 0).r;
    vec2 encodedNormal = texelFetch(aovNormals, texel, 0).rg;
    if (!(linearDepth > 0.0) || encodedNormal.x < 0.0)
    {
        return; // pas de géométrie
    }
    vec2 roughMetal = texelFetch(aovMaterial, texel, 0).rg;
    float roughnessFade = ssrRoughnessFade(roughMetal.x, pc.fades.x, pc.fades.y);
    if (roughnessFade <= 0.0 || pc.fades.w <= 0.0)
    {
        return;
    }
    vec3 albedo = texelFetch(aovAlbedo, texel, 0).rgb;
    float nearZ;
    vec3 position = viewPositionAt(uv, linearDepth, nearZ);
    bool orthographic = frame.proj[3][3] == 1.0;
    vec3 v = orthographic ? vec3(0.0, 0.0, -1.0) : normalize(position); // de la caméra vers le point
    vec3 worldNormal = octDecode(encodedNormal);
    vec3 n = normalize(mat3(frame.view) * worldNormal);
    vec3 r = reflect(v, n);
    float nDotV = max(dot(n, -v), 1e-4);
    vec3 f0 = baseReflectance(albedo, roughMetal.y);

#ifdef OROSMO_SSR_IBL
    vec2 ab = textureLod(iblBrdfLut, vec2(nDotV, roughMetal.x), 0.0).rg;
    vec3 specular = f0 * ab.x + ab.y;
    vec3 worldReflection = mat3(frame.invView) * r;
    vec3 environment = textureLod(iblEnvironment, worldReflection, roughMetal.x * ibl.params.z).rgb * ibl.params.y;
#else
    vec3 specular = ssrEnvBrdfApprox(f0, roughMetal.x, nDotV);
    vec3 environment = vec3(0.0);
#endif
#ifdef OROSMO_GI
    {
        float cover;
        vec3 probe = giReflection((frame.invView * vec4(position, 1.0)).xyz, mat3(frame.invView) * r, roughMetal.x, cover);
        environment = mix(environment, probe, cover);
    }
#endif

    // Départ décalé le long de la normale (évite de se toucher soi-même), proportionnellement à la distance.
    vec3 origin = position + n * (0.002 * linearDepth);
    SsrRay ray = ssrMakeRay(origin, r, frame.proj, pc.ray.x, nearZ);
    if (!ray.valid || ray.tMax <= 0.0)
    {
        return;
    }
    int steps = int(pc.ray.z);
    float penetration;
#ifdef OROSMO_SSR_HIZ
    float hitT = traceHiZ(ray, size, steps, pc.ray.y, int(pc.ray.w), penetration);
#else
    float hitT = traceLinear(ray, size, steps, pc.ray.y, penetration);
#endif
    if (hitT < 0.0)
    {
        return; // rien de touché (ou hors de l'écran) : le reflet de l'environnement reste
    }
    vec2 hitUv = ssrRayUv(ray, hitT);
    ivec2 hitTexel = texelOf(hitUv, size);
    vec2 hitNormalEncoded = texelFetch(aovNormals, hitTexel, 0).rg;
    float confidence = roughnessFade * ssrEdgeFade(hitUv, pc.fades.z) * ssrDistanceFade(hitT) *
                       ssrThicknessFade(penetration, pc.ray.y) * ssrTowardCameraFade(r.z);
    if (hitNormalEncoded.x >= 0.0)
    {
        vec3 hitNormal = normalize(mat3(frame.view) * octDecode(hitNormalEncoded));
        confidence *= clamp(-dot(hitNormal, r) * 4.0, 0.0, 1.0); // face arrière : rien
    }
    // Couleur touchée : bilinéaire, moyennée sur le cône du reflet (centre, quatre lectures à mi-rayon, quatre au rayon, tournées
    // de 45 degrés ; motif fixe, sans bruit d'une image à l'autre).
    float radius = ssrConeRadius(roughMetal.x, hitT * pixelLength(ray, size));
    vec3 hitColor = textureLod(sceneColor, hitUv, 0.0).rgb;
    if (radius >= 0.5)
    {
        vec2 texelSize = 1.0 / vec2(size);
        const vec2 kTaps[8] = vec2[8](vec2(0.5, 0.0), vec2(0.0, 0.5), vec2(-0.5, 0.0), vec2(0.0, -0.5), vec2(0.7071, 0.7071),
                                      vec2(-0.7071, 0.7071), vec2(-0.7071, -0.7071), vec2(0.7071, -0.7071));
        for (int i = 0; i < 8; ++i)
        {
            hitColor += textureLod(sceneColor, clamp(hitUv + kTaps[i] * radius * texelSize, vec2(0.0), vec2(1.0)), 0.0).rgb;
        }
        hitColor /= 9.0;
    }
    vec3 reflection = pc.fades.w * confidence * specular * (hitColor - environment);
    outColor = vec4(max(scene.rgb + reflection, vec3(0.0)), scene.a);
}
