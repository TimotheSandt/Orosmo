#version 450
// Matériau PBR métal/rugosité (REN-10) : BRDF GGX / Smith / Schlick de pbr.glsl, lumières de lights.glsl (mêmes types et même
// atténuation que mesh.frag), cartes optionnelles (OROSMO_PBR_*_MAP), alpha masqué ou mélangé, double face, sans éclairage
// (KHR_materials_unlit), éclairage par l'environnement et sondes (OROSMO_IBL, ibl.glsl, REN-13). Groupe 1 : material.hpp. Unités : une
// lumière de force 1 éclaire une surface blanche mate de face à 1 (radiance × π × BRDF), comme le diffus de mesh.frag. M10 bis L8
// (REN-12b), seulement dans les variantes qui les demandent (un matériau sans ces extensions compile le même code) : vernis
// (OROSMO_PBR_CLEARCOAT, KHR_materials_clearcoat : lobe GGX de F0 0,04 sur la normale du vernis, la couche du dessous atténuée par facteur
// × Fresnel), tissu (OROSMO_PBR_SHEEN, KHR_materials_sheen : Charlie, couche de base atténuée par 1 - max(couleur) × albédo analytique),
// parallaxe (OROSMO_PBR_PARALLAX : parallax occlusion mapping, toutes les cartes lues aux UV décalées). Les deux couches reçoivent les
// mêmes lumières, ombres, ambiante, grille, lightmap et environnement que la base. M10 bis L9 (REN-12c, REN-38), seulement dans la variante
// OROSMO_PBR_TRANSMISSION (dessinée par la passe « transmission » de SceneRenderer, après la copie de la scène opaque) : transmission
// (KHR_materials_transmission), volume (KHR_materials_volume) et ior : le diffus de la base est remplacé, pour la part `transmission`, par
// la scène lue derrière l'objet dans la copie, au point de sortie du rayon réfracté (épaisseur × échelle du modèle), floue selon la
// rugosité (niveau de mip) et atténuée par Beer-Lambert (transmission.glsl). OROSMO_OIT (1, 2, 3) : accumulation de l'OIT pondéré
// (TransparentFeature, M10 bis L9), comme mesh.frag. Push constants : premier entier = fil de fer (1) ou pré-passe (2), convention de
// SceneRenderer.

#ifdef OROSMO_PBR_TRANSMISSION
// G1413 : le verre n'est pas dans la pré-passe : la demi-résolution porte la lumière de ce qui est derrière lui, et chaque pixel ferait
// le calcul entier des quatre voies d'ombre avant de savoir si elles servent (orosmoHalfShadowPrepare).
#undef OROSMO_HALF_LIGHTING
#endif

#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "../include/orosmo/pbr.glsl"
#ifdef OROSMO_PBR_PARALLAX
#include "../include/orosmo/parallax.glsl"
#endif
#ifdef OROSMO_PBR_TRANSMISSION
#include "../include/orosmo/transmission.glsl"
#endif
#if defined(OROSMO_PBR_CLEARCOAT) || defined(OROSMO_PBR_SHEEN)
#define OROSMO_PBR_LAYERS
#endif
#include "frame_data.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
#ifdef OROSMO_FORWARD_PLUS
#include "clusters.glsl"
#endif
#include "local_lights.glsl"
// Ponctuelles et projecteurs sans ombre dans leur propre boucle : même choix que mesh.frag (pas avec l'éclairage global ou les ombres, le
// programme est alors déjà trop gros) ; toujours pour un verre, qui les calcule toutes à chaque pixel.
#if (defined(OROSMO_PBR_TRANSMISSION) || (!defined(OROSMO_GI) && !defined(OROSMO_SHADOWS))) && !defined(OROSMO_CASCADE_DEBUG)
#define OROSMO_LOCAL_LIGHTS_APART 1
#endif
#ifdef OROSMO_IBL
#include "ibl.glsl"
#endif
#ifdef OROSMO_GI
// M10 L6 (REN-15) : éclairage global par sondes (GiFeature) : ambiante et diffus de l'IBL remplacés par la grille, spéculaire de
// l'environnement remplacé par les sondes de reflet (dans ibl.glsl avec l'IBL, approximation de Karis sans elle).
#include "gi.glsl"
#endif
#ifdef OROSMO_HALF_LIGHTING
#include "half_lighting.glsl" // G1312 : éclairage calculé à demi-résolution avant la scène
#endif
#ifdef OROSMO_GI
#include "gi_upsample.glsl"
#endif
#include "aov.glsl"
#ifdef OROSMO_AOV_NORMALS
#include "../include/orosmo/coords.glsl"
#endif

layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec2 uv;
#ifdef OROSMO_AOV_MOTION
layout(location = 4) in vec4 currentClip;
layout(location = 5) in vec4 previousClip;
#endif
#ifdef OROSMO_AOV_OBJECT_ID
layout(location = 6) flat in uint objectId;
#endif
layout(location = 7) in vec4 tangent;
layout(location = 8) in vec4 vertexColor;
#include "shadow_flags.glsl" // API-24 : entrée lue même sans ombres (validation Vulkan)
#ifdef OROSMO_LIGHTMAP
// M10 L7c-6 (REN-16) : lightmap cuite du dessin (LightmapFeature) : elle remplace l'ambiante, la grille et le diffus de l'IBL.
#include "lightmap.glsl"
#endif

layout(location = 0) out vec4 FragColor;
#ifdef OROSMO_OIT
// M10 bis L9 (G1101) : accumulation de l'OIT pondéré des matériaux PBR mélangés (TransparentFeature). Mêmes conventions que
// mesh.frag : 1 = accumulation en 0 et révélation en 1 ; 2 = accumulation seule ; 3 = révélation seule (en 0).
#include "oit.glsl"
#if OROSMO_OIT == 1
layout(location = 1) out vec4 OitRevealage;
#endif
#endif

layout(push_constant) uniform Push { int wireframe; }
pc;

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
}
camera;

layout(set = 1, binding = 0) uniform sampler2D baseColorMap;
layout(set = 1, binding = 1) uniform sampler2D metallicRoughnessMap;
layout(set = 1, binding = 2) uniform sampler2D normalMap;
layout(set = 1, binding = 3) uniform sampler2D occlusionMap;
layout(set = 1, binding = 4) uniform sampler2D emissiveMap;
layout(set = 1, binding = 5, std140) uniform MaterialBlock
{
    vec4 baseColorFactor;
    vec4 emissive;
    vec4 params; // métal, rugosité, échelle de normale, force d'occlusion
    vec4 alpha;  // x : seuil
    uvec4 flags;
    vec4 clearcoat; // M10 bis L8 : facteur, rugosité, échelle de la normale du vernis
    vec4 sheen;     // couleur (linéaire), rugosité
    vec4 parallax;  // profondeur (unités d'UV), couches de face, couches en vue rasante
#ifdef OROSMO_PBR_TRANSMISSION
    vec4 transmission; // M10 bis L9 : facteur, ior, épaisseur (espace du maillage), distance d'atténuation (0 : infinie)
    vec4 attenuation;  // couleur d'atténuation (linéaire)
#endif
}
material;
// M10 bis L8 : cartes des extensions (liaisons 9 à 14, déclarées seulement par les variantes qui les lisent ; material.hpp).
#ifdef OROSMO_PBR_CLEARCOAT_MAP
layout(set = 1, binding = 9) uniform sampler2D clearcoatMap; // R : facteur ; G : rugosité si OROSMO_PBR_CLEARCOAT_ROUGHNESS_PACKED
#endif
#ifdef OROSMO_PBR_CLEARCOAT_ROUGHNESS_MAP
layout(set = 1, binding = 10) uniform sampler2D clearcoatRoughnessMap; // G
#endif
#ifdef OROSMO_PBR_CLEARCOAT_NORMAL_MAP
layout(set = 1, binding = 11) uniform sampler2D clearcoatNormalMap;
#endif
#ifdef OROSMO_PBR_SHEEN_COLOR_MAP
layout(set = 1, binding = 12) uniform sampler2D sheenColorMap; // RGB (sRGB) ; A : rugosité si OROSMO_PBR_SHEEN_ROUGHNESS_PACKED
#endif
#ifdef OROSMO_PBR_SHEEN_ROUGHNESS_MAP
layout(set = 1, binding = 13) uniform sampler2D sheenRoughnessMap; // A
#endif
#if defined(OROSMO_PBR_TRANSMISSION_MAP) || defined(OROSMO_PBR_THICKNESS_MAP)
layout(set = 1, binding = 15) uniform sampler2D transmissionMap; // M10 bis L9 : R transmission, G épaisseur
#endif
#ifdef OROSMO_PBR_TRANSMISSION
// Copie de la couleur de la scène opaque, avec mips (SceneRenderer, kTransmissionColorBinding) ; échelle du modèle (mesh_pbr.vert).
layout(set = 0, binding = 12) uniform sampler2D orosmoTransmissionColor;
layout(location = 3) flat in vec3 modelScale;
#endif
#ifdef OROSMO_PBR_PARALLAX
layout(set = 1, binding = 14) uniform sampler2D heightMap; // R : hauteur (1 = surface)
vec2 surfaceUv;                                            // UV vues à travers le relief, posées au début de main()
#else
#define surfaceUv uv
#endif

#ifdef OROSMO_SHADOWS
#include "shadow_receiver.glsl"
#else
float orosmoLightShadow(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye) { return 1.0; }
#endif
#include "shadow_upsample.glsl" // G1312

struct Surface
{
    vec3 n;
    vec3 v;
    vec3 albedo;
    float metallic;
    float roughness;
    vec3 ambientResponse; // ce que renvoie une lumière ambiante : albédo × (1 - métal) × occlusion
#ifdef OROSMO_PBR_SHEEN
    vec3 sheenColor;
    float sheenRoughness;
    vec3 sheenAlbedo;   // couleur × albédo directionnel E(n · v) : ce que le tissu renvoie d'une lumière qui vient de partout
    vec3 sheenResponse; // sheenAlbedo × occlusion (ambiante, grille, lightmap, diffus de l'environnement)
#endif
#ifdef OROSMO_PBR_CLEARCOAT
    vec3 coatN; // normale du vernis : géométrique, ou sa propre carte (pas celle de la base, spec glTF)
    float coatRoughness;
    float coat; // facteur × Fresnel(n_vernis · v) : poids du lobe du vernis, et ce qu'il retire à ce qui est dessous
#endif
};

#ifdef OROSMO_PBR_LAYERS
// M10 bis L8 : contributions des couches, accumulées à part (main() les compose) : tissu (sous le vernis) et vernis.
vec3 sheenLight = vec3(0.0);
vec3 coatLight = vec3(0.0);

// Une lumière de radiance `radiance` (× π, sans l'ombre) venant de `l` : lobe du tissu et lobe du vernis, ajoutés à `sheen` et
// `coat` ; lightContribution les multiplie par l'ombre une seule fois (G1155).
void layerLight(vec3 radiance, vec3 l, Surface s, inout vec3 sheen, inout vec3 coat)
{
#ifdef OROSMO_PBR_SHEEN
    sheen += radiance * brdfSheen(s.n, s.v, l, s.sheenColor, s.sheenRoughness);
#endif
#ifdef OROSMO_PBR_CLEARCOAT
    coat += radiance * (s.coat * brdfClearcoat(s.coatN, s.v, l, s.coatRoughness));
#endif
}

// Lumière diffuse `light` (ambiante, grille, lightmap, irradiance de l'environnement, déjà × occlusion côté tissu) : le tissu
// la renvoie selon son albédo ; le vernis n'en renvoie rien (comme le spéculaire de la base).
void layerDiffuse(vec3 light, Surface s)
{
#ifdef OROSMO_PBR_SHEEN
    sheenLight += light * s.sheenResponse;
#endif
}
#endif

// REN-42 : ce que les lumières de surface lisent du matériau, une fois par pixel : lobe de la base, et celui du vernis.
struct AreaSurface
{
    AreaView view;
    vec2 magnitude;
#ifdef OROSMO_PBR_CLEARCOAT
    AreaView coatView;
    vec2 coatMagnitude;
#endif
};

AreaSurface areaSurface(Surface s)
{
    AreaSurface a;
    mat3 inverse = ltcInverse(s.roughness, dot(s.n, s.v), a.magnitude);
    a.view = areaView(s.n, s.v, inverse);
#ifdef OROSMO_PBR_CLEARCOAT
    inverse = ltcInverse(s.coatRoughness, dot(s.coatN, s.v), a.coatMagnitude);
    a.coatView = areaView(s.coatN, s.v, inverse);
#endif
    return a;
}

#if defined(OROSMO_PBR_TRANSMISSION) && !defined(OROSMO_PBR_LAYERS)
// G1413 : un verre entièrement transmissif ne diffuse rien : une lumière de surface n'y compte que là où elle se reflète. Vrai si elle est
// tout entière (sphère englobante) hors du cône du reflet, où le lobe GGX vaut moins de 1 / (4 K²) : sin²(angle / 2) = K alpha. K grandit
// avec la radiance de la lumière et leur nombre au-delà de quatre : ce qu'on laisse vaut moins de 0,001 en tout, quelle que soit leur force.
const float kMirrorConeScale = 32.0; // K d'une lumière de radiance 1 : moins de 0,00025
bool areaLightOffMirror(LightStruct lght, vec3 center, Surface s)
{
    float radiance = max(lght.color.r, max(lght.color.g, lght.color.b)) * lght.strength * max(0.25 * float(lights.size), 1.0);
    float cosCone = 1.0 - 2.0 * kMirrorConeScale * sqrt(max(radiance, 1.0)) * s.roughness * s.roughness;
    vec3 toCenter = center - crntPos;
    float inverse = 1.0 / max(length(toCenter), 1e-6);
    float sinRadius = lght.boundingRadius * inverse;
    if (cosCone <= 0.0 || sinRadius >= 0.7 || dot(s.n, s.v) < 0.1)
    {
        return false; // surface trop rugueuse, lumière trop proche, ou vue rasante (le lobe s'écarte du reflet)
    }
    // cos(angle avec le reflet) < cos(cône + rayon angulaire) : les deux sont sous 90 degrés
    float cosRadius = sqrt(1.0 - sinRadius * sinRadius);
    float sinCone = sqrt(1.0 - cosCone * cosCone);
    return dot(reflect(-s.v, s.n), toCenter) * inverse < cosCone * cosRadius - sinCone * sinRadius;
}
#endif

#if defined(OROSMO_PBR_TRANSMISSION) && !defined(OROSMO_PBR_LAYERS)
// G1472 : la même chose pour une ponctuelle ou un projecteur, sans rayon : le cosinus entre le reflet et la lumière s'écrit avec n et v, et
// rien d'autre ne reste en registre (le programme garde ses 16 pixels à la fois). `brightest` : majorant de sa radiance au point.
bool localLightOffMirror(vec3 toLight, float distance2, float brightest, Surface s)
{
    const float nDotV = dot(s.n, s.v);
    const float along = 2.0 * nDotV * dot(s.n, toLight) - dot(s.v, toLight); // distance × cosinus
    const float radiance = brightest * max(0.25 * float(lights.size), 1.0);
    const float cosCone = 1.0 - 2.0 * kMirrorConeScale * sqrt(max(radiance, 1.0)) * s.roughness * s.roughness;
    return cosCone > 0.0 && nDotV >= 0.1 && (along <= 0.0 || along * along < cosCone * cosCone * distance2);
}
#endif

// Apport d'une lumière de surface, sans son ombre : diffus = albédo × (1 - métal) × facteur de forme ; spéculaire GGX par LTC
// (area_lights.glsl). Couches ajoutées à `sheen` et `coat`.
vec3 areaLightRadiance(LightStruct lght, vec3 offset, Surface s, AreaSurface a, inout vec3 sheen, inout vec3 coat)
{
    vec3 center = lght.position - offset;
    float window = areaLightWindow(lght, center, crntPos);
    if (window <= 0.0 || areaLightFacesAway(lght, center, crntPos))
    {
        return vec3(0.0);
    }
#if defined(OROSMO_PBR_TRANSMISSION) && !defined(OROSMO_PBR_LAYERS)
    if (s.albedo == vec3(0.0) && areaLightOffMirror(lght, center, s))
    {
        return vec3(0.0);
    }
#endif
    float formFactor;
    float specular;
    areaLightLobes(lght, center, crntPos, a.view, OROSMO_LOBE_FINE, formFactor, specular);
    vec3 f0 = baseReflectance(s.albedo, s.metallic);
    vec3 surface = s.albedo * (1.0 - s.metallic) * formFactor + specular * (f0 * (a.magnitude.x - a.magnitude.y) + a.magnitude.y);
    vec3 incoming = lght.color * lght.strength * window;
    // Tissu : son albédo × le facteur de forme (comme un diffus) ; vernis : le même LTC avec sa normale et sa rugosité, sans Fresnel
    // (porté par s.coat).
#ifdef OROSMO_PBR_SHEEN
    sheen += incoming * formFactor * s.sheenAlbedo;
#endif
#ifdef OROSMO_PBR_CLEARCOAT
    float coatForm;
    float coatSpecular;
    areaLightLobes(lght, center, crntPos, a.coatView, OROSMO_LOBE_FINE, coatForm, coatSpecular);
    coat += incoming * (s.coat * coatSpecular * a.coatMagnitude.x);
#endif
    return incoming * surface;
}

#ifdef OROSMO_FORWARD_PLUS
LightCluster cluster; // celui du pixel, posé dans main avant la première lumière
#endif

#ifdef OROSMO_AREA_LIGHTS_APART
vec3 areaLights(Surface s)
{
#ifdef OROSMO_FORWARD_PLUS
    if (cluster.count == 0u || (clusterEntry(cluster.index, cluster.count - 1u) & OROSMO_CLUSTER_APART) == 0u)
#else
    if (OROSMO_LIGHTS_END == lights.size)
#endif
    {
        return vec3(0.0);
    }
    const AreaSurface a = areaSurface(s);
    const vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
    vec3 sum = vec3(0.0);
    vec3 sheen = vec3(0.0);
    vec3 coat = vec3(0.0);
#ifdef OROSMO_FORWARD_PLUS
    for (uint k = cluster.count; k > 0u; --k)
    {
        const uint entry = clusterEntry(cluster.index, k - 1u);
        if ((entry & OROSMO_CLUSTER_APART) == 0u)
        {
            break;
        }
        const int i = int(entry & kClusterRankMask);
#else
    for (int next = OROSMO_LIGHTS_END; next < lights.size;)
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
#ifdef OROSMO_AREA_SHADOWS_READY
        vec3 sheenHere = vec3(0.0);
        vec3 coatHere = vec3(0.0);
        const vec3 radiance = areaLightRadiance(lights.lights[i], offset, s, a, sheenHere, coatHere);
        const float shadow = orosmoLightShadowUpsampled(i, crntPos, s.n, vec3(0.0), camera.position); // déjà calculée : une voie à lire
        sum += radiance * shadow;
        sheen += sheenHere * shadow;
        coat += coatHere * shadow;
#else
        sum += areaLightRadiance(lights.lights[i], offset, s, a, sheen, coat);
#endif
    }
#ifdef OROSMO_PBR_LAYERS
    sheenLight += sheen;
    coatLight += coat;
#endif
    return sum;
}
#endif

// Apport d'une ponctuelle ou d'un projecteur à portée du point, sans son ombre : radiance × π × BRDF. Couches ajoutées à `sheen` et `coat`.
vec3 localLightRadiancePbr(int i, vec3 toLight, float distance2, Surface s, inout vec3 sheen, inout vec3 coat)
{
    vec3 incoming = lights.lights[i].color * lights.lights[i].strength;
#if defined(OROSMO_PBR_TRANSMISSION) && !defined(OROSMO_PBR_LAYERS)
    // G1472 : avant tout autre calcul ; atténuation sans la fenêtre de portée, qui la réduit encore.
    if (s.albedo == vec3(0.0) &&
        localLightOffMirror(toLight, distance2, max(incoming.r, max(incoming.g, incoming.b)) / (1.0 + lights.lights[i].a * distance2), s))
    {
        return vec3(0.0);
    }
#endif
    const vec3 l = directionToLight(toLight, distance2);
    incoming *= kPi * lightFalloff(distance2, lights.lights[i].a, lights.lights[i].b, lights.lights[i].range);
    if (lights.lights[i].type == 4)
    {
        incoming *= spotCone(lights.lights[i].direction, l, lights.lights[i].outerCone, lights.lights[i].innerCone);
    }
#ifdef OROSMO_PBR_LAYERS
    layerLight(incoming, l, s, sheen, coat);
#endif
    return incoming * brdfGGX(s.n, s.v, l, s.albedo, s.metallic, s.roughness);
}

// Ponctuelles et projecteurs sans ombre, dans leur boucle, avant l'éclairage global et les ombres (G1470), quatre par quatre (G1473).
vec3 unshadowedLocalLightsPbr(Surface s)
{
    const vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
    vec3 sum = vec3(0.0);
    vec3 sheen = vec3(0.0);
    vec3 coat = vec3(0.0);
#ifdef OROSMO_FORWARD_PLUS
    for (uint k = 0u; k < cluster.count; ++k)
    {
        const uint entry = clusterEntry(cluster.index, k);
        if ((entry & kClusterLocalBit) == 0u)
        {
            if ((entry & kClusterAreaBit) != 0u)
            {
                break;
            }
            continue;
        }
        const int i = int(entry & kClusterRankMask);
        const vec3 toLight = lights.lights[i].position - offset - crntPos;
        const float distance2 = dot(toLight, toLight);
        const float reach = lights.lights[i].reach;
        if (distance2 < reach * reach)
        {
            sum += localLightRadiancePbr(i, toLight, distance2, s, sheen, coat);
        }
    }
#else
    const int end = lights.size + lights.localGroups;
    for (int g = lights.size; g < end; ++g)
    {
        const uint near = localGroupInReach(g, crntPos, offset);
        [[dont_unroll]] // une seule copie du calcul : quatre alourdissaient un programme déjà trop gros
        for (int k = 0; k < 4 && (near >> k) != 0u; ++k)
        {
            if ((near & (1u << k)) != 0u)
            {
                const int i = localGroupRank(g, k);
                const vec3 toLight = lights.lights[i].position - offset - crntPos;
                sum += localLightRadiancePbr(i, toLight, dot(toLight, toLight), s, sheen, coat);
            }
        }
    }
#endif
#ifdef OROSMO_PBR_LAYERS
    sheenLight += sheen;
    coatLight += coat;
#endif
    return sum;
}

// Radiance de la lumière i vers le point, multipliée par π × BRDF ; une ambiante (type 1) éclaire le diffus seul. Un seul appel à
// orosmoLightShadow, à la fin : le pilote copie la fonction à chaque appel (G1155, voir mesh.frag). Les couches (tissu, vernis)
// sont accumulées sans l'ombre, puis multipliées par elle avec la base. `negligible` : G1413 : sur un verre, une
// lumière qui apporte moins que cela est laissée de côté, sans lire son ombre (son reflet est ailleurs) ; calculé dans main.
vec3 lightContribution(int i, int type, vec3 toLight, float distance2, vec3 offset, Surface s, vec3 negligible)
{
    vec3 incoming = lights.lights[i].color * lights.lights[i].strength;
    if (type == 1)
    {
#ifdef OROSMO_PBR_LAYERS
        layerDiffuse(incoming, s);
#endif
        return incoming * s.ambientResponse;
    }
    vec3 radiance;
    vec3 toSun = vec3(0.0); // directionnelle seulement
#ifdef OROSMO_PBR_LAYERS
    vec3 sheenHere = vec3(0.0);
    vec3 coatHere = vec3(0.0);
#endif
#ifdef OROSMO_AREA_LIGHTS_COMMON
    if (type >= 5)
    {
        // Ombre : projecteur au centre (ShadowFeature).
#ifdef OROSMO_PBR_LAYERS
        radiance = areaLightRadiance(lights.lights[i], offset, s, areaSurface(s), sheenHere, coatHere);
#else
        vec3 none = vec3(0.0);
        radiance = areaLightRadiance(lights.lights[i], offset, s, areaSurface(s), none, none);
#endif
    }
    else
#endif
    if (type == 2)
    {
        toSun = normalize(lights.lights[i].direction);
        incoming *= kPi;
#ifdef OROSMO_PBR_LAYERS
        layerLight(incoming, toSun, s, sheenHere, coatHere);
#endif
        radiance = incoming * brdfGGX(s.n, s.v, toSun, s.albedo, s.metallic, s.roughness);
    }
    else
    {
#ifdef OROSMO_PBR_LAYERS
        radiance = localLightRadiancePbr(i, toLight, distance2, s, sheenHere, coatHere);
#else
        vec3 none = vec3(0.0);
        radiance = localLightRadiancePbr(i, toLight, distance2, s, none, none);
#endif
    }
#ifndef OROSMO_CASCADE_DEBUG // la vue « cascades » lit la cascade trouvée par orosmoLightShadow : toujours appelée
    vec3 unshadowed = radiance;
#ifdef OROSMO_PBR_LAYERS
    unshadowed += sheenHere + coatHere; // toutes positives ou nulles
#endif
#ifdef OROSMO_PBR_TRANSMISSION
    if (all(lessThanEqual(unshadowed, negligible)))
#else
    if (unshadowed == vec3(0.0))
#endif
    {
        return vec3(0.0); // rien à ombrer : ni recherche ni filtre (G1306)
    }
#endif
    const float shadow = orosmoLightShadowUpsampled(i, crntPos, s.n, toSun, camera.position);
#ifdef OROSMO_PBR_LAYERS
    sheenLight += sheenHere * shadow;
    coatLight += coatHere * shadow;
#endif
    return radiance * shadow;
}

vec4 baseColor()
{
    vec4 c = material.baseColorFactor * vertexColor;
#ifdef OROSMO_PBR_BASE_COLOR_MAP
    c *= texture(baseColorMap, surfaceUv); // texture sRGB : lue linéaire
#endif
    return c;
}

vec3 shadingNormal()
{
    vec3 n = normalize(normal);
#ifdef OROSMO_PBR_DOUBLE_SIDED
    if (!gl_FrontFacing)
    {
        n = -n;
    }
#endif
#ifdef OROSMO_PBR_NORMAL_MAP
    vec3 t = tangent.xyz - n * dot(n, tangent.xyz); // Gram-Schmidt : la tangente interpolée n'est plus orthogonale
    if (dot(t, t) > 1e-8)
    {
        t = normalize(t);
        vec3 b = cross(n, t) * (tangent.w < 0.0 ? -1.0 : 1.0);
#ifdef OROSMO_PBR_DOUBLE_SIDED
        if (!gl_FrontFacing)
        {
            b = -b;
        }
#endif
        vec3 tn = texture(normalMap, surfaceUv).xyz * 2.0 - 1.0;
        tn.xy *= material.params.z;
        n = normalize(mat3(t, b, n) * tn);
    }
#endif
    return n;
}

#if defined(OROSMO_PBR_PARALLAX) || defined(OROSMO_PBR_CLEARCOAT_NORMAL_MAP)
// M10 bis L8 : repère tangent de la surface géométrique (même construction que shadingNormal) ; faux sans tangente utilisable.
bool tangentFrame(out vec3 t, out vec3 b, out vec3 n)
{
    n = normalize(normal);
#ifdef OROSMO_PBR_DOUBLE_SIDED
    if (!gl_FrontFacing)
    {
        n = -n;
    }
#endif
    t = tangent.xyz - n * dot(n, tangent.xyz);
    if (dot(t, t) <= 1e-8)
    {
        b = vec3(0.0);
        return false;
    }
    t = normalize(t);
    b = cross(n, t) * (tangent.w < 0.0 ? -1.0 : 1.0);
#ifdef OROSMO_PBR_DOUBLE_SIDED
    if (!gl_FrontFacing)
    {
        b = -b;
    }
#endif
    return true;
}
#endif

#ifdef OROSMO_PBR_PARALLAX
// UV vues à travers le relief de la carte de hauteur (parallax occlusion mapping) ; `uv` sans tangente ou vue par-dessous.
vec2 parallaxUv(vec2 dx, vec2 dy)
{
    vec3 t;
    vec3 b;
    vec3 n;
    if (!tangentFrame(t, b, n))
    {
        return uv;
    }
    vec3 v = normalize(camera.position - crntPos);
    vec3 viewTs = vec3(dot(v, t), dot(v, b), dot(v, n));
    int layers;
    int steps;
    return parallaxOcclusionUv(heightMap, uv, viewTs, material.parallax.x, int(material.parallax.y), int(material.parallax.z), dx, dy,
                               layers, steps);
}
#endif

#ifdef OROSMO_PBR_CLEARCOAT
// Normale du vernis : la normale géométrique, ou celle de sa carte (clearcoatNormalTexture, échelle material.clearcoat.z).
vec3 clearcoatNormal()
{
#ifdef OROSMO_PBR_CLEARCOAT_NORMAL_MAP
    vec3 t;
    vec3 b;
    vec3 n;
    if (tangentFrame(t, b, n))
    {
        vec3 tn = texture(clearcoatNormalMap, surfaceUv).xyz * 2.0 - 1.0;
        tn.xy *= material.clearcoat.z;
        return normalize(mat3(t, b, n) * tn);
    }
    return n;
#else
    vec3 n = normalize(normal);
#ifdef OROSMO_PBR_DOUBLE_SIDED
    if (!gl_FrontFacing)
    {
        n = -n;
    }
#endif
    return n;
#endif
}
#endif

#ifdef OROSMO_PBR_LAYERS
// Reflet de l'environnement pour le lobe du vernis (rugosité et normale du vernis, sans Fresnel) : la même source que le
// spéculaire de la base (cube préfiltré de l'IBL, sondes de reflet de la grille là où elles couvrent le point), × occlusion.
vec3 coatEnvironment(Surface s, float occlusion)
{
#ifdef OROSMO_PBR_CLEARCOAT
    float nDotV = max(dot(s.coatN, s.v), 1e-4);
    vec3 r = reflect(-s.v, s.coatN);
#if defined(OROSMO_IBL)
    vec2 ab = textureLod(iblBrdfLut, vec2(nDotV, s.coatRoughness), 0.0).rg;
    vec3 light = textureLod(iblEnvironment, r, s.coatRoughness * ibl.params.z).rgb * ibl.params.y;
#ifdef OROSMO_GI
    float cover;
    vec3 probe = giReflection(crntPos, r, s.coatRoughness, cover);
    light = mix(light, probe, cover);
#endif
    return light * (s.coat * (ab.x + ab.y) * occlusion);
#elif defined(OROSMO_GI)
    float cover;
    vec3 probe = giReflection(crntPos, r, s.coatRoughness, cover);
    return probe * cover * (s.coat * giEnvBrdfApprox(vec3(1.0), s.coatRoughness, nDotV).x * occlusion);
#else
    return vec3(0.0);
#endif
#else
    return vec3(0.0);
#endif
}
#endif

#ifdef OROSMO_PBR_TRANSMISSION
// M10 bis L9 : lumière transmise à travers la surface (part `transmission` du diélectrique) : la scène opaque derrière l'objet, lue
// au point de sortie du rayon réfracté, floue selon la rugosité, atténuée dans le volume, teintée par la couleur de base, moins ce
// que la surface réfléchit. `baseColor` : couleur de base d'avant la réduction du diffus.
vec3 transmittedLight(Surface s, vec3 baseColor, float transmission, float thickness)
{
    float ior = material.transmission.y;
    vec3 ray = transmissionRay(s.n, s.v, thickness, ior, modelScale);
    // Point de sortie derrière le plan de la caméra (verre épais tout proche) : les UV s'inverseraient ; on lit la scène au fragment.
    vec4 exitClip = camera.matrix * vec4(crntPos + ray, 1.0);
    vec2 screenUv = transmissionUv(exitClip.w > 1e-4 ? exitClip : camera.matrix * vec4(crntPos, 1.0));
    float lod = transmissionLod(s.roughness, ior, float(textureSize(orosmoTransmissionColor, 0).x));
    vec3 behind = textureLod(orosmoTransmissionColor, screenUv, lod).rgb;
    behind = volumeAttenuation(behind, length(ray), material.attenuation.rgb, material.transmission.w);
    vec3 reflected = transmissionEnvBrdf(baseReflectance(baseColor, s.metallic), s.roughness, max(dot(s.n, s.v), 1e-4));
    return (transmission * (1.0 - s.metallic)) * (vec3(1.0) - reflected) * behind * baseColor;
}
#endif

void main()
{
#ifdef OROSMO_PBR_PARALLAX
    surfaceUv = parallaxUv(dFdx(uv), dFdy(uv)); // dérivées prises en flot uniforme, avant toute branche
#endif
    vec4 base = baseColor();
#ifdef OROSMO_PBR_ALPHA_MASK
    if (base.a < material.alpha.x)
    {
        discard;
    }
#endif
    float alpha = 1.0;
#ifdef OROSMO_PBR_ALPHA_BLEND
    alpha = base.a;
#endif
    if (pc.wireframe >= 2)
    {
        FragColor = vec4(0.0); // pré-passe de profondeur : couleur masquée
#ifdef OROSMO_AOV_NORMALS
        if (pc.wireframe == 3)
        {
            aovNormals = octEncode(shadingNormal()); // G1312 : lues par l'éclairage à demi-résolution
        }
#endif
        return;
    }
    if (pc.wireframe == 1)
    {
        FragColor = vec4(0.0);
        return;
    }

    float metallic = material.params.x;
    float roughness = material.params.y;
#ifdef OROSMO_PBR_METALLIC_ROUGHNESS_MAP
    vec4 mr = texture(metallicRoughnessMap, surfaceUv);
    metallic *= mr.b;
    roughness *= mr.g;
#endif
    metallic = saturate(metallic);
    roughness = clamp(roughness, 0.03, 1.0);
    vec3 emission = material.emissive.rgb;
#ifdef OROSMO_PBR_EMISSIVE_MAP
    emission *= texture(emissiveMap, surfaceUv).rgb;
#endif
    if (drawGlow.a > 0.0)
    {
        emission = drawGlow.rgb; // API-40 : la lueur du dessin remplace l'émission du matériau (Mesh::setGlow)
    }
    vec3 n = shadingNormal();
#ifdef OROSMO_PBR_TRANSMISSION
    float transmission = material.transmission.x;
    float thickness = material.transmission.z;
#if defined(OROSMO_PBR_TRANSMISSION_MAP) || defined(OROSMO_PBR_THICKNESS_MAP)
    vec4 transmissionTexel = texture(transmissionMap, surfaceUv);
#ifdef OROSMO_PBR_TRANSMISSION_MAP
    transmission *= transmissionTexel.r;
#endif
#ifdef OROSMO_PBR_THICKNESS_MAP
    thickness *= transmissionTexel.g;
#endif
#endif
    transmission = saturate(transmission);
#endif

#ifdef OROSMO_PBR_UNLIT
    vec3 color = base.rgb;
#else
    float occlusion = 1.0;
#ifdef OROSMO_PBR_OCCLUSION_MAP
    occlusion = 1.0 + material.params.w * (texture(occlusionMap, surfaceUv).r - 1.0);
#endif
    Surface s;
    s.n = n;
    s.v = normalize(camera.position - crntPos);
    s.albedo = base.rgb;
    s.metallic = metallic;
    s.roughness = roughness;
#ifdef OROSMO_PBR_TRANSMISSION
    // M10 bis L9 : la part transmise ne diffuse plus (diffus × (1 − transmission) ; le reflet d'un métal s'assombrit aussi, G1161).
    s.albedo *= 1.0 - transmission;
    s.ambientResponse = s.albedo * (1.0 - metallic) * occlusion;
#else
    // Ambiante : diffuse seulement, sans réflexion (l'IBL l'ajoute) ; un métal pur n'y renvoie rien.
    s.ambientResponse = base.rgb * (1.0 - metallic) * occlusion;
#endif
#ifdef OROSMO_PBR_SHEEN
    s.sheenColor = material.sheen.rgb;
    s.sheenRoughness = material.sheen.a;
#ifdef OROSMO_PBR_SHEEN_COLOR_MAP
    vec4 sheenTexel = texture(sheenColorMap, surfaceUv); // sRGB : lue linéaire ; l'alpha reste linéaire
    s.sheenColor *= sheenTexel.rgb;
#ifdef OROSMO_PBR_SHEEN_ROUGHNESS_PACKED
    s.sheenRoughness *= sheenTexel.a;
#endif
#endif
#ifdef OROSMO_PBR_SHEEN_ROUGHNESS_MAP
    s.sheenRoughness *= texture(sheenRoughnessMap, surfaceUv).a;
#endif
    s.sheenRoughness = clamp(s.sheenRoughness, kSheenMinRoughness, 1.0);
    float sheenE = sheenAlbedo(max(dot(s.n, s.v), 1e-4), s.sheenRoughness);
    s.sheenAlbedo = s.sheenColor * sheenE;
    s.sheenResponse = s.sheenAlbedo * occlusion;
    // Ce que le tissu laisse à la couche de base (glTF : 1 - max(couleur) × E), appliqué à toute la base à la fin.
    float sheenScaling = saturate(1.0 - max(s.sheenColor.r, max(s.sheenColor.g, s.sheenColor.b)) * sheenE);
#endif
#ifdef OROSMO_PBR_CLEARCOAT
    float coatFactor = material.clearcoat.x;
    s.coatRoughness = material.clearcoat.y;
#ifdef OROSMO_PBR_CLEARCOAT_MAP
    vec4 coatTexel = texture(clearcoatMap, surfaceUv);
    coatFactor *= coatTexel.r;
#ifdef OROSMO_PBR_CLEARCOAT_ROUGHNESS_PACKED
    s.coatRoughness *= coatTexel.g;
#endif
#endif
#ifdef OROSMO_PBR_CLEARCOAT_ROUGHNESS_MAP
    s.coatRoughness *= texture(clearcoatRoughnessMap, surfaceUv).g;
#endif
    coatFactor = saturate(coatFactor);
    s.coatRoughness = clamp(s.coatRoughness, 0.03, 1.0);
    s.coatN = clearcoatNormal();
    s.coat = coatFactor * clearcoatFresnel(max(dot(s.coatN, s.v), 1e-4));
#endif
#ifdef OROSMO_FORWARD_PLUS
    cluster = clusterAt(crntPos);
#endif
    // Les lumières sans ombre d'abord : leurs boucles ne partagent les registres ni avec l'éclairage global, ni avec les ombres (G1364, G1470).
#ifdef OROSMO_LOCAL_LIGHTS_APART
    vec3 unshadowed = unshadowedLocalLightsPbr(s);
#else
    vec3 unshadowed = vec3(0.0);
#endif
#if defined(OROSMO_AREA_LIGHTS_APART) && !defined(OROSMO_AREA_SHADOWS_READY)
    unshadowed += areaLights(s);
#endif
#ifdef OROSMO_HALF_LIGHTING
    orosmoHalfPrepare(crntPos, s.n);
    orosmoHalfShadowPrepare(crntPos, s.n, camera.position);
#endif
#ifdef OROSMO_AREA_SHADOWS_READY
    unshadowed += areaLights(s); // ombres comprises
#endif
#ifdef OROSMO_GI
    float giWeight;
#ifdef OROSMO_LIGHTMAP
    // Un dessin avec lightmap ne lit pas la grille (jamais les deux sur un même pixel) ; poids 1 : pas de diffus de l'IBL non plus.
    vec3 giLight;
    if (orosmoLightmap(giLight))
    {
        giWeight = 1.0;
    }
    else
    {
        giLight = giIrradianceUpsampled(crntPos, s.n, s.v, giWeight);
    }
#elif defined(OROSMO_PBR_TRANSMISSION) && !defined(OROSMO_PBR_LAYERS)
    vec3 giLight = vec3(0.0);
    giWeight = 1.0;
    if (s.ambientResponse != vec3(0.0)) // G1413 : verre entièrement transmissif : rien à multiplier par la lumière indirecte
    {
        giLight = giIrradianceUpsampled(crntPos, s.n, s.v, giWeight);
    }
#else
    vec3 giLight = giIrradianceUpsampled(crntPos, s.n, s.v, giWeight);
#endif
    vec3 color = mix(lights.AmbientLightColor.rgb * lights.AmbientLightStrength, giLight, giWeight) * s.ambientResponse;
#ifdef OROSMO_PBR_LAYERS
    layerDiffuse(mix(lights.AmbientLightColor.rgb * lights.AmbientLightStrength, giLight, giWeight), s);
#ifdef OROSMO_IBL
    layerDiffuse(iblIrradiance(crntPos, s.n) * (ibl.params.x * (1.0 - giWeight)), s);
#endif
#endif
#ifdef OROSMO_IBL
    color += iblShadeWeighted(crntPos, s.n, s.v, s.albedo, s.metallic, s.roughness, occlusion, 1.0 - giWeight);
#else
    {
        float cover;
        vec3 probe = giReflection(crntPos, reflect(-s.v, s.n), s.roughness, cover);
        color += probe * cover * giEnvBrdfApprox(baseReflectance(s.albedo, s.metallic), s.roughness, max(dot(s.n, s.v), 1e-4)) * occlusion;
    }
#endif
#else
#ifdef OROSMO_LIGHTMAP
    // Sans éclairage global : la lightmap remplace l'ambiante et le diffus de l'IBL (le ciel est déjà dedans) ; le reflet de l'IBL reste.
    vec3 lightmapLight;
    bool lightmapped = orosmoLightmap(lightmapLight);
    vec3 color = (lightmapped ? lightmapLight : lights.AmbientLightColor.rgb * lights.AmbientLightStrength) * s.ambientResponse;
#ifdef OROSMO_PBR_LAYERS
    layerDiffuse(lightmapped ? lightmapLight : lights.AmbientLightColor.rgb * lights.AmbientLightStrength, s);
#ifdef OROSMO_IBL
    if (!lightmapped)
    {
        layerDiffuse(iblIrradiance(crntPos, s.n) * ibl.params.x, s);
    }
#endif
#endif
#ifdef OROSMO_IBL
    color += lightmapped ? iblShadeSpecular(crntPos, s.n, s.v, s.albedo, s.metallic, s.roughness, occlusion)
                         : iblShade(crntPos, s.n, s.v, s.albedo, s.metallic, s.roughness, occlusion);
#endif
#else
    vec3 color = lights.AmbientLightColor.rgb * lights.AmbientLightStrength * s.ambientResponse;
#ifdef OROSMO_PBR_LAYERS
    layerDiffuse(lights.AmbientLightColor.rgb * lights.AmbientLightStrength, s);
#ifdef OROSMO_IBL
    layerDiffuse(iblIrradiance(crntPos, s.n) * ibl.params.x, s);
#endif
#endif
#ifdef OROSMO_IBL
    color += iblShade(crntPos, s.n, s.v, s.albedo, s.metallic, s.roughness, occlusion); // sondes relatives, comme crntPos
#endif
#endif
#endif
    color += unshadowed;
#ifdef OROSMO_PBR_TRANSMISSION
    color += transmittedLight(s, base.rgb, transmission, thickness); // partie de la base : sous le tissu et le vernis
#endif
#ifdef OROSMO_PBR_TRANSMISSION
    // Seuil fixé avant la boucle, sur la lumière qui traverse et celle des lampes de surface : il ne dépend pas de l'ordre des lumières, ni
    // de l'exposition. Divisé par leur nombre au-delà de quatre : toutes ensemble, celles qu'on laisse valent moins d'un millième du pixel.
    vec3 negligible = color / (1024.0 * max(float(lights.size), 4.0));
#ifdef OROSMO_PBR_CLEARCOAT
    negligible *= 1.0 - s.coat; // part de la base qui reste sous le vernis
#endif
#else
    const vec3 negligible = vec3(0.0);
#endif
    const vec3 lightOffset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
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
            continue; // unshadowedLocalLightsPbr ; il reste les lumières de surface ombrées
#else
            break; // unshadowedLocalLightsPbr, puis areaLights
#endif
        }
#endif
        const int i = int(entry & kClusterRankMask);
#else
#if !defined(OROSMO_LOCAL_LIGHTS_APART)
    const int end = OROSMO_LIGHTS_END;
    for (int next = lights.first; next != end;)
    {
#elif defined(OROSMO_AREA_LIGHTS_COMMON)
    const int end = OROSMO_LIGHTS_END;
    for (int next = lights.first;;)
    {
        next = next == lights.firstLocal ? lights.firstArea : next; // unshadowedLocalLightsPbr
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
        // G1421 : la portée d'abord, avec les seuls premiers octets de la lumière.
        const vec3 toLight = lights.lights[i].position - lightOffset - crntPos;
        const float distance2 = dot(toLight, toLight);
        const float reach = lights.lights[i].reach;
        if (distance2 < reach * reach)
        {
            color += lightContribution(i, lights.lights[i].type, toLight, distance2, lightOffset, s, negligible);
        }
    }
#ifdef OROSMO_PBR_LAYERS
    // M10 bis L8 : base × part laissée par le tissu, + tissu ; le tout (émission comprise) sous le vernis, + vernis.
#ifdef OROSMO_PBR_SHEEN
    color = color * sheenScaling + sheenLight;
#endif
    color += emission;
#ifdef OROSMO_PBR_CLEARCOAT
    color = color * (1.0 - s.coat) + coatLight + coatEnvironment(s, occlusion);
#endif
#else
    color += emission;
#endif
#endif
    FragColor = vec4(color, alpha);
#ifdef OROSMO_OIT
    // M10 bis L9 (G1101) : couleur prémultipliée × poids ; la révélation reçoit l'opacité (mélange ZERO, 1 − src), comme mesh.frag.
    {
        const float weight = oitWeight((frame.view * vec4(crntPos, 1.0f)).z, alpha);
#if OROSMO_OIT == 3
        FragColor = vec4(alpha);
#else
        FragColor = vec4(color * alpha, alpha) * weight;
#endif
#if OROSMO_OIT == 1
        OitRevealage = vec4(alpha);
#endif
    }
#endif

#ifdef OROSMO_AOV_MOTION
    aovMotion = aovMotionVector(currentClip, previousClip, frame.jitter);
#endif
#ifdef OROSMO_AOV_NORMALS
    aovNormals = octEncode(n);
#endif
#ifdef OROSMO_AOV_MATERIAL
    aovMaterial = vec2(roughness, metallic);
#endif
#ifdef OROSMO_AOV_OBJECT_ID
    aovObjectId = objectId;
#endif
#ifdef OROSMO_AOV_LINEAR_DEPTH
    aovLinearDepth = -(frame.view * vec4(crntPos, 1.0)).z;
#endif
#ifdef OROSMO_AOV_EMISSION
    aovEmission = vec4(emission, 1.0);
#endif
#ifdef OROSMO_AOV_ALBEDO
    aovAlbedo = vec4(base.rgb, 1.0);
#endif
#ifdef OROSMO_AOV_REFLECTANCE
    aovReflectance = aovReflectanceOf(base.rgb, metallic, roughness);
#endif
}
