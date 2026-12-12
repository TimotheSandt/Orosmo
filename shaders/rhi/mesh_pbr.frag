#version 450
// Matériau PBR métal/rugosité (REN-10) : BRDF GGX / Smith / Schlick de pbr.glsl, lumières de lights.glsl (mêmes types et même
// atténuation que mesh.frag), cartes optionnelles (OROSMO_PBR_*_MAP), alpha masqué ou mélangé, double face, sans éclairage
// (KHR_materials_unlit), éclairage par l'environnement et sondes (OROSMO_IBL, ibl.glsl, REN-13). Groupe 1 : material.hpp. Unités : une lumière de force 1 éclaire une surface blanche mate de face à 1
// (radiance × π × BRDF), comme le diffus de mesh.frag.
// Push constants : premier entier = fil de fer (1) ou pré-passe (2), convention de SceneRenderer.

#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "../include/orosmo/pbr.glsl"
#include "frame_data.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
#ifdef OROSMO_FORWARD_PLUS
#include "clusters.glsl"
#endif
#ifdef OROSMO_IBL
#include "ibl.glsl"
#endif
#ifdef OROSMO_GI
// M10 L6 (REN-15) : éclairage global par sondes (GiFeature) : ambiante et diffus de l'IBL remplacés par la grille, spéculaire de
// l'environnement remplacé par les sondes de reflet (dans ibl.glsl avec l'IBL, approximation de Karis sans elle).
#include "gi.glsl"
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

layout(push_constant) uniform Push
{
    int wireframe;
} pc;

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;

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
} material;

#ifdef OROSMO_SHADOWS
#include "shadow_receiver.glsl"
#else
float orosmoLightShadow(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    return 1.0;
}
#endif

struct Surface
{
    vec3 n;
    vec3 v;
    vec3 albedo;
    float metallic;
    float roughness;
    vec3 ambientResponse; // ce que renvoie une lumière ambiante : albédo × (1 - métal) × occlusion
};

// Radiance de la lumière i vers le point, multipliée par π × BRDF ; une ambiante (type 1) éclaire le diffus seul. Un seul appel à
// orosmoLightShadow, à la fin : le pilote copie la fonction à chaque appel (G1155, voir mesh.frag).
vec3 lightContribution(int i, Surface s)
{
    LightStruct lght = lights.lights[i];
    if (lght.type == 1)
    {
        return lght.color * lght.strength * s.ambientResponse;
    }
    vec3 radiance;
    vec3 toLight = vec3(0.0); // directionnelle seulement
    if (lght.type == 2)
    {
        vec3 l = normalize(lght.direction);
        radiance = lght.color * lght.strength * kPi * brdfGGX(s.n, s.v, l, s.albedo, s.metallic, s.roughness);
        toLight = l;
    }
    else if (lght.type == 3 || lght.type == 4)
    {
        vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
        vec3 toPoint = (lght.position - offset) - crntPos;
        float d = length(toPoint);
        float attenuation = lightAttenuation(d, lght.a, lght.b, lightRange(lght.color, lght.strength, lght.a, lght.b));
        if (attenuation <= 0.0)
        {
            return vec3(0.0);
        }
        vec3 l = d > kEpsilon ? toPoint / d : vec3(0.0, 1.0, 0.0);
        if (lght.type == 4)
        {
            attenuation *= spotCone(lght.direction, l, lght.outerCone, lght.innerCone);
        }
        // REN-08, REN-09 : ombre du projecteur ou de la ponctuelle, plus bas.
        radiance = lght.color * lght.strength * attenuation * kPi * brdfGGX(s.n, s.v, l, s.albedo, s.metallic, s.roughness);
    }
    else if (isAreaLight(lght.type))
    {
        // REN-42 : diffus = albédo × (1 - métal) × facteur de forme ; spéculaire GGX par LTC (area_lights.glsl). Ombre : celle du
        // projecteur placé au centre (ShadowFeature), s'il y en a une.
        vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
        vec3 center = lght.position - offset;
        float window = areaLightWindow(lght, center, crntPos);
        if (window <= 0.0)
        {
            return vec3(0.0);
        }
        float formFactor;
        float specular;
        vec2 magnitude;
        areaLightIntegrals(lght, center, crntPos, s.n, s.v, s.roughness, formFactor, specular, magnitude);
        vec3 f0 = baseReflectance(s.albedo, s.metallic);
        vec3 surface = s.albedo * (1.0 - s.metallic) * formFactor + specular * (f0 * (magnitude.x - magnitude.y) + magnitude.y);
        radiance = lght.color * lght.strength * window * surface;
    }
    else
    {
        return vec3(0.0);
    }
    return radiance * orosmoLightShadow(i, crntPos, s.n, toLight, camera.position);
}

vec4 baseColor()
{
    vec4 c = material.baseColorFactor * vertexColor;
#ifdef OROSMO_PBR_BASE_COLOR_MAP
    c *= texture(baseColorMap, uv); // texture sRGB : lue linéaire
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
        vec3 tn = texture(normalMap, uv).xyz * 2.0 - 1.0;
        tn.xy *= material.params.z;
        n = normalize(mat3(t, b, n) * tn);
    }
#endif
    return n;
}

void main()
{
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
    if (pc.wireframe == 2)
    {
        FragColor = vec4(0.0); // pré-passe de profondeur : couleur masquée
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
    vec4 mr = texture(metallicRoughnessMap, uv);
    metallic *= mr.b;
    roughness *= mr.g;
#endif
    metallic = saturate(metallic);
    roughness = clamp(roughness, 0.03, 1.0);
    vec3 emission = material.emissive.rgb;
#ifdef OROSMO_PBR_EMISSIVE_MAP
    emission *= texture(emissiveMap, uv).rgb;
#endif
    if (drawGlow.a > 0.0)
    {
        emission = drawGlow.rgb; // API-40 : la lueur du dessin remplace l'émission du matériau (Mesh::setGlow)
    }
    vec3 n = shadingNormal();

#ifdef OROSMO_PBR_UNLIT
    vec3 color = base.rgb;
#else
    float occlusion = 1.0;
#ifdef OROSMO_PBR_OCCLUSION_MAP
    occlusion = 1.0 + material.params.w * (texture(occlusionMap, uv).r - 1.0);
#endif
    Surface s;
    s.n = n;
    s.v = normalize(camera.position - crntPos);
    s.albedo = base.rgb;
    s.metallic = metallic;
    s.roughness = roughness;
    // Ambiante : diffuse seulement, sans réflexion (l'IBL l'ajoute) ; un métal pur n'y renvoie rien.
    s.ambientResponse = base.rgb * (1.0 - metallic) * occlusion;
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
        giLight = giIrradiance(crntPos, s.n, s.v, giWeight);
    }
#else
    vec3 giLight = giIrradiance(crntPos, s.n, s.v, giWeight);
#endif
    vec3 color = mix(lights.AmbientLightColor.rgb * lights.AmbientLightStrength, giLight, giWeight) * s.ambientResponse;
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
#ifdef OROSMO_IBL
    color += lightmapped ? iblShadeSpecular(crntPos, s.n, s.v, s.albedo, s.metallic, s.roughness, occlusion)
                         : iblShade(crntPos, s.n, s.v, s.albedo, s.metallic, s.roughness, occlusion);
#endif
#else
    vec3 color = lights.AmbientLightColor.rgb * lights.AmbientLightStrength * s.ambientResponse;
#ifdef OROSMO_IBL
    color += iblShade(crntPos, s.n, s.v, s.albedo, s.metallic, s.roughness, occlusion); // sondes relatives, comme crntPos
#endif
#endif
#endif
#ifdef OROSMO_FORWARD_PLUS
    const uint cluster = clusterIndexAt(crntPos);
    const uint count = clusterLightCount(cluster);
    for (uint k = 0u; k < count; k++)
    {
        color += lightContribution(int(clusterLight(cluster, k)), s);
    }
#else
    for (int i = 0; i < lights.size; i++)
    {
        color += lightContribution(i, s);
    }
#endif
    color += emission;
#endif
    FragColor = vec4(color, alpha);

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
}
