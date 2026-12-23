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

vec4 directLight(vec3 lightDirection, vec3 lightColor, float lightIntensity)
{
    // lumière diffuse
    vec3 norm = normalize(normal);
    lightDirection = normalize(lightDirection);
    float diffuse = saturate(dot(norm, lightDirection));

    // lumière spéculaire
    vec3 viexDirection = normalize(camera.position - crntPos);
    vec3 reflectionDirection = reflect(-lightDirection, norm);
    float specAmount = pow(saturate(dot(viexDirection, reflectionDirection)), 16);
    float specularLight = 0.5f;
    float specular = specAmount * specularLight;

    return vec4(lightColor, 1.0f) * (diffuse + specular) * lightIntensity;
}

vec4 wireframeRender() { return vec4(0.0f); }

// REN-42 : apport d'une lumière de surface, sans son ombre : diffus exact (facteur de forme) + spéculaire de Phong 0,5 cos^16 intégré sur la
// surface, approché par le lobe GGX de même largeur (rugosité 0,58) : 1 / 17 de l'intégrale LTC normalisée.
vec3 areaLightRadiance(LightStruct lght, vec3 offset, AreaView view)
{
    vec3 center = lght.position - offset;
    float window = areaLightWindow(lght, center, crntPos);
    if (window <= 0.0f || areaLightFacesAway(lght, center, crntPos))
    {
        return vec3(0.0f);
    }
    float formFactor;
    float specular;
    areaLightLobes(lght, center, crntPos, view, OROSMO_LOBE_POINT, formFactor, specular);
    return lght.color * lght.strength * window * (formFactor + specular / 17.0f);
}

AreaView areaLightView(vec3 n)
{
    vec3 v = normalize(camera.position - crntPos);
    return areaView(n, v, ltcInversePhong16(dot(n, v)));
}

#ifdef OROSMO_AREA_LIGHTS_APART
vec3 areaLights()
{
    const AreaView view = areaLightView(normalize(normal));
    const vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
    vec3 sum = vec3(0.0f);
    for (int i = lights.firstArea; i < lights.size; i = lights.lights[i].next)
    {
        sum += areaLightRadiance(lights.lights[i], offset, view);
    }
    return sum;
}
#endif

// Apport de la lumière i (même fonction en forward et en forward+ : même image). Un seul appel à orosmoLightShadow, à la fin : le
// compilateur du pilote copie la fonction (grande avec les ombres douces, ponctuelles et dédiées) à chaque appel, et un programme
// récepteur se compilait trois fois plus longtemps (G1155).
vec4 lightContribution(int i)
{
    LightStruct lght = lights.lights[i];
    if (lght.type == 1)
    {
        return vec4(lght.color * lght.strength, 1.0f);
    }
    vec4 radiance;
    vec3 toLight = vec3(0.0f); // directionnelle seulement
    vec3 n = normalize(normal);
    if (lght.type == 2)
    {
        radiance = directLight(lght.direction, lght.color, lght.strength);
        toLight = normalize(lght.direction);
    }
    else if (lght.type == 3 || lght.type == 4)
    {
        // Positions des lumières en coordonnées monde, ramenées dans l'espace des shaders (rendu relatif à la caméra, REN-02).
        vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
        const bool spot = lght.type == 4;
        // REN-08, REN-09 : ombre du projecteur ou de la ponctuelle (1 sans OROSMO_SHADOWS ou sans vue d'ombre pour cette lumière).
        radiance = vec4(localLightRadianceInRange(lght.position - offset, lght.color, lght.strength, lght.a, lght.b, lght.range, crntPos,
                                                  normal, camera.position, spot ? 64.0f : 16.0f, lght.direction, lght.outerCone,
                                                  lght.innerCone, spot),
                        0.0f);
    }
#ifndef OROSMO_AREA_LIGHTS_APART
    else if (isAreaLight(lght.type))
    {
        vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
        radiance = vec4(areaLightRadiance(lght, offset, areaLightView(n)), 0.0f); // ombre : projecteur au centre (ShadowFeature)
    }
#endif
    else
    {
        return vec4(0.0f);
    }
#ifndef OROSMO_CASCADE_DEBUG // la vue « cascades » lit la cascade trouvée par orosmoLightShadow : toujours appelée
    if (radiance.rgb == vec3(0.0f))
    {
        return vec4(0.0f); // rien à ombrer : ni recherche ni filtre (G1306)
    }
#endif
    return radiance * orosmoLightShadowUpsampled(i, crntPos, n, toLight, camera.position);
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
#ifdef OROSMO_AREA_LIGHTS_APART
    const vec3 area = areaLights();
    const int lightsEnd = lights.firstArea;
#else
    const vec3 area = vec3(0.0f);
    const int lightsEnd = lights.size;
#endif
#ifdef OROSMO_HALF_LIGHTING
    orosmoHalfPrepare(crntPos, normalize(normal));
    orosmoHalfShadowPrepare(crntPos, normalize(normal), camera.position);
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
#ifdef OROSMO_FORWARD_PLUS
    const uint cluster = clusterIndexAt(crntPos);
#ifdef OROSMO_CLUSTER_DEBUG
    return vec4(clusterHeatColor(cluster), 1.0f);
#endif
    const uint count = clusterLightCount(cluster);
    for (uint k = 0u; k < count; k++)
    {
        l += lightContribution(int(clusterLight(cluster, k)));
    }
#else
    for (int i = lights.first; i != lightsEnd; i = lights.lights[i].next)
    {
        l += lightContribution(i);
    }
#endif

    l.rgb += area;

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
