#version 450
// Éclairage : ambiante, directionnelles, ponctuelles et projecteurs (REN-05, lights.glsl).
// Convention des programmes de maillage : le premier entier du bloc push_constant est le drapeau « fil de fer » (1), ou 2 dans la
// pré-passe de profondeur de SceneRenderer (couleur masquée : le programme peut sauter son éclairage), 3 si la pré-passe écrit aussi
// l'AOV des normales (G1312, éclairage à demi-résolution).
// Variantes : OROSMO_FORWARD_PLUS (REN-04) lit les lumières du cluster du fragment (clusters.glsl, ForwardPlusLighting) au lieu de
// toutes les lumières ; OROSMO_CLUSTER_DEBUG (avec OROSMO_FORWARD_PLUS) affiche le nombre de lumières par cluster ;
// OROSMO_CASCADE_DEBUG (avec OROSMO_SHADOWS, M10 bis G1043) teinte chaque pixel par la cascade d'ombre qui l'ombre.

// Boîte à outils partagée (REN-22) : chemin relatif à ce fichier, sans racine d'inclusion à configurer.
#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "frame_data.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
#ifdef OROSMO_FORWARD_PLUS
#include "clusters.glsl"
#endif
#include "local_lights.glsl"
// Ponctuelles et projecteurs sans ombre dans leur propre boucle (unshadowedLocalLights) : dès que la tuile les porte (G1470), et dans un programme
// sans éclairage global ni ombres. Avec eux et sans tuile, donc peu de lumières ou demi-résolution refusée, elles restent dans la boucle
// commune : 300 instructions de moins dans un programme déjà trop gros pour le SIMD16 (environ 0,1 ms par image, même avec une seule lumière).
#if (defined(OROSMO_AREA_HALF) || (!defined(OROSMO_GI) && !defined(OROSMO_SHADOWS))) && !defined(OROSMO_CASCADE_DEBUG)
#define OROSMO_LOCAL_LIGHTS_APART 1
#endif
// REN-21 : sorties auxiliaires (macros OROSMO_AOV_* : aovShaderDefines) ; sans elles, rien de plus que la couleur.
#include "aov.glsl"
#ifdef OROSMO_GI
// M10 L6 (REN-15) : éclairage global par sondes (GiFeature) : l'ambiante devient l'irradiance de la grille, reflet des sondes.
#include "gi.glsl"
#endif
#ifdef OROSMO_HALF_LIGHTING
#include "half_lighting.glsl" // G1312 : éclairage calculé à demi-résolution avant la scène
#endif
#ifdef OROSMO_GI
#include "gi_upsample.glsl"
#endif
#ifdef OROSMO_AOV_NORMALS
#include "../include/orosmo/coords.glsl"
#endif

layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
#ifdef OROSMO_TEXTURED
// R2D-05 : couleur lue dans une texture (groupe 1, binding 0) au lieu de la couleur des sommets ; à associer à mesh_textured.vert.
layout(location = 2) in vec2 uv;
layout(set = 1, binding = 0) uniform sampler2D albedo;
#else
layout(location = 2) in vec3 color;
#endif
#ifdef OROSMO_INSTANCED
// REN-31 : seuil de tramage par instance (lod.hpp) ; les seuils f et -f de deux niveaux couvrent chaque pixel une fois.
layout(location = 3) flat in float dither;
#endif
#ifdef OROSMO_AOV_MOTION
layout(location = 4) in vec4 currentClip;
layout(location = 5) in vec4 previousClip;
#endif
#ifdef OROSMO_AOV_OBJECT_ID
layout(location = 6) flat in uint objectId;
#endif
#include "shadow_flags.glsl" // API-24 : entrée lue même sans ombres (validation Vulkan)
#ifdef OROSMO_LIGHTMAP
// M10 L7c-6 (REN-16) : lightmap cuite du dessin (LightmapFeature) : elle remplace l'ambiante et la grille de l'éclairage global.
#include "lightmap.glsl"
#endif

layout(location = 0) out vec4 FragColor;
#ifdef OROSMO_OIT
// REN-40 (M10 bis L5) : accumulation de l'OIT pondéré (avec OROSMO_TRANSPARENT, TransparentFeature). OROSMO_OIT vaut 1 :
// accumulation en 0 et révélation en 1 (une passe, independentBlend) ; 2 : accumulation seule ; 3 : révélation seule (en 0).
#include "oit.glsl"
#if OROSMO_OIT == 1
layout(location = 1) out vec4 OitRevealage;
#endif
#endif

#ifdef OROSMO_TRANSPARENT
// REN-32 / REN-37 : matériau à mode de fusion. `mode` suit BlendMode (blend_mode.hpp) : 0 opaque, 1 mask, 2 mask_a2c, 3 dithered,
// 4 blend, 5 additive, 6 premultiplied, 7 transmission. `alpha` est l'opacité de l'objet.
layout(push_constant) uniform Push
{
    int wireframe;
    float alpha;
    float cutoff;
    int mode;
}
pc;
#else
layout(push_constant) uniform Push { int wireframe; }
pc;
#endif

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
}
camera;

// REN-06 à REN-08 : ombres (variante OROSMO_SHADOWS : groupe 1, bindings 6 à 8, voir shadow_receiver.glsl). Sans elle : 1.
#ifdef OROSMO_SHADOWS
#include "shadow_receiver.glsl"
#else
float orosmoLightShadow(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye) { return 1.0; }
#endif
#include "shadow_upsample.glsl" // G1312
#ifdef OROSMO_HALF_LIGHTING
#include "area_upsample.glsl" // G1380
#endif

vec4 wireframeRender() { return vec4(0.0f); }

#ifdef OROSMO_FORWARD_PLUS
LightCluster cluster; // celui du pixel, posé au début de fillRender
#endif

#ifdef OROSMO_AREA_LIGHTS_APART
// `inTile` : celles qui n'ont pas d'ombre sont déjà dans la tuile (G1380).
vec3 areaLights(bool inTile)
{
    vec3 sum = vec3(0.0f);
#ifdef OROSMO_FORWARD_PLUS
    if (cluster.count == 0u || (clusterEntry(cluster.index, cluster.count - 1u) & OROSMO_CLUSTER_APART) == 0u)
    {
        return sum;
    }
#else
    const int end = inTile ? lights.firstUnshadowedArea : lights.size; // elles finissent la chaîne
    if (OROSMO_LIGHTS_END == end)
    {
        return sum;
    }
#endif
    const vec3 n = normalize(normal);
    const AreaView view = areaPhongView(n, normalize(camera.position - crntPos));
    const vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
#ifdef OROSMO_FORWARD_PLUS
    for (uint k = cluster.count; k > 0u; --k)
    {
        const uint entry = clusterEntry(cluster.index, k - 1u);
        if ((entry & OROSMO_CLUSTER_APART) == 0u)
        {
            break;
        }
        if (inTile && (entry & kClusterUnshadowedBit) != 0u)
        {
            continue;
        }
        const int i = int(entry & kClusterRankMask);
#else
    for (int next = OROSMO_LIGHTS_END; next != end;)
    {
        const int i = next;
        next = lights.lights[i].next;
#endif
        const vec3 toLight = lights.lights[i].position - offset - crntPos;
        const float reach = lights.lights[i].reach;
        if (dot(toLight, toLight) >= reach * reach)
        {
            continue; // hors de portée (G1421) : le reste de la lumière n'est pas lu
        }
        vec3 radiance = areaPhongRadiance(lights.lights[i], offset, crntPos, view);
#ifdef OROSMO_AREA_SHADOWS_READY
        radiance *= orosmoLightShadowUpsampled(i, crntPos, n, vec3(0.0f), camera.position); // déjà calculée : une voie à lire
#endif
        sum += radiance;
    }
    return sum;
}
#endif

// Apport de la lumière i, dont la boucle a déjà lu le début (type, position) et vérifié la portée (même fonction en forward et en forward+ :
// même image). Un seul appel à orosmoLightShadow, à la fin : le compilateur du pilote copie la fonction (grande avec les ombres douces,
// ponctuelles et dédiées) à chaque appel, et un programme récepteur se compilait trois fois plus longtemps (G1155).
vec3 lightContribution(int i, int type, vec3 toLight, float distance2, LitPixel pixel)
{
    vec3 radiance = lights.lights[i].color * lights.lights[i].strength;
    if (type == 1)
    {
        return radiance;
    }
    vec3 toSun = vec3(0.0f); // directionnelle seulement
#ifdef OROSMO_AREA_LIGHTS_COMMON
    if (type >= 5)
    {
        const AreaView view = areaPhongView(pixel.n, pixel.toEye);
        radiance = areaPhongRadiance(lights.lights[i], pixel.offset, crntPos, view); // ombre : projecteur au centre (ShadowFeature)
    }
    else
#endif
    if (type == 2)
    {
        toSun = normalize(lights.lights[i].direction);
        radiance *= phongLobes(dot(pixel.n, toSun), dot(pixel.toEye, toSun), pixel.nDotEye, false);
    }
    else
    {
        radiance = localLightPhong(i, toLight, distance2, pixel);
    }
#ifndef OROSMO_CASCADE_DEBUG // la vue « cascades » lit la cascade trouvée par orosmoLightShadow : toujours appelée
    if (radiance == vec3(0.0f))
    {
        return vec3(0.0f); // rien à ombrer : ni recherche ni filtre (G1306)
    }
#endif
    // REN-08, REN-09 : ombre (1 sans OROSMO_SHADOWS ou sans vue d'ombre pour cette lumière).
    return radiance * orosmoLightShadowUpsampled(i, crntPos, pixel.n, toSun, camera.position);
}

#ifdef OROSMO_GI
// Reflet des sondes de reflet pour un dessin réglé par Mesh::setSurface (rugosité, métal : bit 1 de shadowFlags, octets 1 et 2),
// pondéré par la part spéculaire (approximation de Karis, comme le SSR sans IBL) ; rien pour les autres dessins.
vec3 giSurfaceReflection(vec3 base, vec3 n, vec3 toEye)
{
    if ((shadowFlags & 2u) == 0u)
    {
        return vec3(0.0f);
    }
    float roughness = float((shadowFlags >> 8) & 255u) / 255.0f;
    float metal = float((shadowFlags >> 16) & 255u) / 255.0f;
    float cover;
    vec3 probe = giReflection(crntPos, reflect(-toEye, n), roughness, cover);
    vec3 f0 = mix(vec3(0.04f), base, metal);
    return probe * cover * giEnvBrdfApprox(f0, roughness, max(dot(n, toEye), 1e-4f));
}
#endif

vec4 fillRender()
{
#ifdef OROSMO_FORWARD_PLUS
    cluster = clusterAt(crntPos);
#ifdef OROSMO_CLUSTER_DEBUG
    return vec4(clusterHeatColor(cluster.index), 1.0f);
#endif
#endif
    // Les lumières sans ombre d'abord : leurs boucles ne partagent les registres ni avec l'éclairage global, ni avec les ombres (G1364, G1470).
    const LitPixel pixel = litPixelAt(crntPos, normalize(normal), camera.position);
    vec3 unshadowed = vec3(0.0f);
    bool inTile = false; // elles sont toutes dans la tuile (G1380, G1470)
#ifdef OROSMO_AREA_HALF
    orosmoHalfPrepare(crntPos, pixel.n);
#ifndef OROSMO_CASCADE_DEBUG // cette vue parcourt toutes les lumières de surface dans la boucle commune
    inTile = orosmoHalfAreaLights(unshadowed);
#endif
#endif
#ifdef OROSMO_LOCAL_LIGHTS_APART
    if (!inTile)
    {
#ifdef OROSMO_FORWARD_PLUS
        unshadowed = unshadowedLocalLights(pixel, cluster);
#else
        unshadowed = unshadowedLocalLights(pixel);
#endif
    }
#endif
#if defined(OROSMO_AREA_LIGHTS_APART) && !defined(OROSMO_AREA_SHADOWS_READY)
    unshadowed += areaLights(inTile);
#endif
#if defined(OROSMO_HALF_LIGHTING) && !defined(OROSMO_AREA_HALF)
    orosmoHalfPrepare(crntPos, normalize(normal));
#endif
    orosmoHalfShadowPrepare(crntPos, normalize(normal), camera.position);
#ifdef OROSMO_AREA_SHADOWS_READY
    unshadowed += areaLights(inTile); // ombres comprises
#endif
#ifdef OROSMO_GI
    // Dans la grille, l'ambiante est remplacée par la lumière indirecte captée par les sondes (fondu vers l'ambiante au bord).
    vec3 giN = normalize(normal);
    vec3 giToEye = normalize(camera.position - crntPos);
    float giWeight;
#ifdef OROSMO_LIGHTMAP
    // Un dessin avec lightmap ne lit pas la grille (jamais les deux sur un même pixel).
    vec3 giLight;
    vec4 l;
    if (orosmoLightmap(giLight))
    {
        giWeight = 1.0f; // comme mesh_pbr.frag : jamais lu indéfini
        l = vec4(giLight, 1.0f);
    }
    else
    {
        giLight = giIrradianceUpsampled(crntPos, giN, giToEye, giWeight);
        l = vec4(mix(lights.AmbientLightColor.rgb * lights.AmbientLightStrength, giLight, giWeight), 1.0f);
    }
#else
    vec3 giLight = giIrradianceUpsampled(crntPos, giN, giToEye, giWeight);
    vec4 l = vec4(mix(lights.AmbientLightColor.rgb * lights.AmbientLightStrength, giLight, giWeight), 1.0f);
#endif
#else
    vec4 l = vec4(lights.AmbientLightColor.rgb * lights.AmbientLightStrength, 1.0f);
#ifdef OROSMO_LIGHTMAP
    // La lightmap contient le ciel (ambiante comprise) : elle remplace l'ambiante.
    vec3 lightmapLight;
    if (orosmoLightmap(lightmapLight))
    {
        l = vec4(lightmapLight, 1.0f);
    }
#endif
#endif
    // Le reste : directionnelles, lumières qui ont une ombre.
#ifdef OROSMO_FORWARD_PLUS
    for (uint k = 0u; k < cluster.count; k++)
    {
        const uint entry = clusterEntry(cluster.index, k);
        if ((entry & OROSMO_CLUSTER_APART) != 0u)
        {
            break; // la fin de la liste : areaLights
        }
#ifdef OROSMO_LOCAL_LIGHTS_APART
        if ((entry & kClusterLocalBit) != 0u)
        {
#ifdef OROSMO_AREA_LIGHTS_COMMON
            continue; // unshadowedLocalLights ; il reste les lumières de surface ombrées
#else
            break; // unshadowedLocalLights, puis areaLights
#endif
        }
#endif
        const int i = int(entry & kClusterRankMask);
#else
#if !defined(OROSMO_LOCAL_LIGHTS_APART)
    const int end = OROSMO_LIGHTS_END; // lue une fois : dans la condition, elle l'était à chaque tour
    for (int next = lights.first; next != end;)
    {
#elif defined(OROSMO_AREA_LIGHTS_COMMON)
    const int end = OROSMO_LIGHTS_END;
    for (int next = lights.first;;)
    {
        next = next == lights.firstLocal ? lights.firstArea : next; // unshadowedLocalLights
        if (next == end)
        {
            break;
        }
#else
    const int end = lights.firstLocal;
    for (int next = lights.first; next != end;)
    {
#endif
        const int i = next;
        next = lights.lights[i].next;
#endif
        // G1421 : la portée d'abord, avec les seuls 32 premiers octets de la lumière ; le reste n'est lu que si elle atteint le pixel.
        const vec3 toLight = lights.lights[i].position - pixel.offset - crntPos;
        const float distance2 = dot(toLight, toLight);
        const float reach = lights.lights[i].reach;
        if (distance2 < reach * reach)
        {
            l.rgb += lightContribution(i, lights.lights[i].type, toLight, distance2, pixel);
        }
    }

    l.rgb += unshadowed;

#ifdef OROSMO_TEXTURED
    vec3 base = texture(albedo, uv).rgb;
#else
    vec3 base = color;
#endif
#ifdef OROSMO_GI
    vec4 lit = vec4(base, 1.0f) * l;
    lit.rgb += giSurfaceReflection(base, giN, giToEye);
    return lit;
#else
    return vec4(base, 1.0f) * l;
#endif
}

// Rugosité, métal du dessin (Mesh::setSurface : bit 1 de shadowFlags, octets 1 et 2), sinon (0,5 ; 0).
vec2 surfaceMaterial()
{
    return (shadowFlags & 2u) != 0u ? vec2(float((shadowFlags >> 8) & 255u), float((shadowFlags >> 16) & 255u)) / 255.0 : vec2(0.5, 0.0);
}

void writeAovs()
{
#ifdef OROSMO_AOV_MOTION
    aovMotion = aovMotionVector(currentClip, previousClip, frame.jitter);
#endif
#ifdef OROSMO_AOV_NORMALS
    aovNormals = octEncode(normalize(normal));
#endif
#ifdef OROSMO_AOV_MATERIAL
    aovMaterial = surfaceMaterial();
#endif
#ifdef OROSMO_AOV_OBJECT_ID
    aovObjectId = objectId;
#endif
#ifdef OROSMO_AOV_LINEAR_DEPTH
    // Distance le long de l'axe de la vue (aov.hpp) : -z de la position en espace de vue (la caméra regarde vers -z). Juste aussi
    // en projection orthographique, où gl_FragCoord.w vaut 1. `frame.view` est dans le même repère que crntPos (relatif ou monde).
    aovLinearDepth = -(frame.view * vec4(crntPos, 1.0)).z;
#endif
#ifdef OROSMO_AOV_EMISSION
    aovEmission = vec4(drawGlow.rgb, 0.0); // API-40 : la lueur du dessin (sans elle : 0, comme avant)
#endif
#if defined(OROSMO_AOV_ALBEDO) || defined(OROSMO_AOV_REFLECTANCE)
#ifdef OROSMO_TEXTURED
    const vec3 baseColor = texture(albedo, uv).rgb; // variante texturée : la couleur de base est le texel
#else
    const vec3 baseColor = color;
#endif
#endif
#ifdef OROSMO_AOV_ALBEDO
    aovAlbedo = vec4(baseColor, 1.0);
#endif
#ifdef OROSMO_AOV_REFLECTANCE
    const vec2 material = surfaceMaterial();
    aovReflectance = aovReflectanceOf(baseColor, material.y, material.x);
#endif
}

void main()
{
#ifdef OROSMO_INSTANCED
    if (dither != 0.0f)
    {
        const float bayer[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
        const ivec2 p = ivec2(gl_FragCoord.xy) & 3;
        const float n = bayer[p.y * 4 + p.x] / 16.0f;
        if ((dither > 0.0f && n < dither) || (dither < 0.0f && n >= -dither))
        {
            discard;
        }
    }
#endif
    if (pc.wireframe >= 2)
    {
        FragColor = vec4(0.0f); // pré-passe de profondeur (REN-04) : couleur masquée, aucun éclairage à calculer
    }
    else if (pc.wireframe == 1)
    {
        FragColor = wireframeRender();
    }
    else
    {
        FragColor = fillRender();
        FragColor.rgb += drawGlow.rgb; // API-40 : lueur du dessin (Mesh::setGlow ; nulle : couleur inchangée)
#if defined(OROSMO_CASCADE_DEBUG) && defined(OROSMO_SHADOWS)
        // REN-35 (M10 bis, G1043) : vue « cascades » — chaque pixel est teinté par la couleur fixe de la cascade d'ombre qui
        // l'ombre, par-dessus l'image normale (mélange 50 %) ; -1 (aucune cascade, au-delà du fondu...) : image normale.
        if (orosmoDebugCascade >= 0)
        {
            FragColor.rgb = mix(FragColor.rgb, orosmoCascadeDebugColor(orosmoDebugCascade), 0.5);
        }
#endif
    }
#ifdef OROSMO_TRANSPARENT
    float alpha = pc.alpha;
    if (pc.mode == 1 || pc.mode == 2)
    {
        // Seuil : pixel gardé ou rejeté (alpha-to-coverage, pas encore dans le RHI : mask_a2c se comporte comme mask).
        if (alpha < pc.cutoff)
        {
            discard;
        }
        alpha = 1.0f;
    }
    else if (pc.mode == 3)
    {
        // Tramage de Bayer 4x4 : la part de pixels gardés vaut alpha (lissé ensuite par le TAA).
        const float bayerMask[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
        const ivec2 q = ivec2(gl_FragCoord.xy) & 3;
        if ((bayerMask[q.y * 4 + q.x] + 0.5f) / 16.0f > alpha)
        {
            discard;
        }
        alpha = 1.0f;
    }
    else if (pc.mode == 0)
    {
        alpha = 1.0f;
    }
    else if (pc.mode == 6)
    {
        FragColor.rgb *= alpha; // prémultiplié
    }
    FragColor.a = alpha;
#ifdef OROSMO_OIT
    // Couleur prémultipliée (kPremultiplied l'est déjà) × poids ; la révélation reçoit l'opacité (mélange ZERO, 1 − src).
    const vec3 premultiplied = pc.mode == 6 ? FragColor.rgb : FragColor.rgb * alpha;
    const float weight = oitWeight((frame.view * vec4(crntPos, 1.0f)).z, alpha);
#if OROSMO_OIT == 3
    FragColor = vec4(alpha);
#else
    FragColor = vec4(premultiplied, alpha) * weight;
#endif
#if OROSMO_OIT == 1
    OitRevealage = vec4(alpha);
#endif
#endif
#endif
    writeAovs();
}
