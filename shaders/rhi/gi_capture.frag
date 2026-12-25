#version 450
// M10 L6 (REN-15) : éclairage d'un texel de capture de sonde (GiFeature). Sortie : rgb = radiance renvoyée vers la sonde, a =
// distance à la sonde (négative sur une face arrière, dont la radiance est noire). Radiance = albédo × (lumières directes, ombres
// comprises si le dessin est récepteur + irradiance de la grille de l'image précédente : rebonds multiples progressifs) + émission
// (lueur du dessin, émission du matériau PBR). Diffus seulement : ce que voit la sonde ne dépend pas du point de vue.
// Variantes : OROSMO_GI_CAPTURE_ALBEDO_MAP (texture de couleur en groupe 1, 0), OROSMO_GI_CAPTURE_PBR (bloc du matériau en 5),
// OROSMO_SHADOWS (atlas en 6 et 8, bloc en 7), OROSMO_IBL (repli hors de la grille sur l'irradiance de l'environnement).

#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "frame_data.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
#include "shadow_flags.glsl"
#ifdef OROSMO_IBL
#include "../include/orosmo/pbr.glsl"
#include "frame_data.glsl"
#include "ibl.glsl"
#endif
#include "gi.glsl"

layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 uv;

layout(location = 0) out vec4 captured;

layout(push_constant) uniform Push
{
    mat4 viewProj;
    vec4 probe;
} pc;

#ifdef OROSMO_GI_CAPTURE_ALBEDO_MAP
layout(set = 1, binding = 0) uniform sampler2D albedoMap;
#endif
#ifdef OROSMO_GI_CAPTURE_PBR
layout(set = 1, binding = 5, std140) uniform MaterialBlock
{
    vec4 baseColorFactor;
    vec4 emissive;
    vec4 params; // métal, rugosité, échelle de normale, force d'occlusion
} material;
#endif

#ifdef OROSMO_SHADOWS
#include "shadow_receiver.glsl"
#else
float orosmoLightShadow(int lightIndex, vec3 position, vec3 n, vec3 toLight, vec3 eye)
{
    return 1.0;
}
#endif

// Lumière directe reçue (diffus de mesh.frag : couleur × force × n·l, mêmes atténuations et ombres). Un seul appel à
// orosmoLightShadow, à la fin de la boucle : le pilote copie la fonction à chaque appel (G1155, voir mesh.frag).
vec3 directLight(vec3 n, vec3 eye)
{
    vec3 offset = (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz;
    vec3 sum = vec3(0.0);
    for (int next = lights.first; next < lights.size;)
    {
        const int i = next;
        next = lights.lights[i].next;
        // G1421 : la portée d'abord, avec les seuls 32 premiers octets de la lumière (infinie : ambiante, directionnelle).
        const vec3 toPoint = lights.lights[i].position - offset - crntPos;
        const float reach = lights.lights[i].reach;
        if (!(dot(toPoint, toPoint) < reach * reach))
        {
            continue;
        }
        LightStruct l = lights.lights[i];
        if (l.type == 1)
        {
            sum += l.color * l.strength;
            continue;
        }
        vec3 radiance;
        vec3 toLight = vec3(0.0); // directionnelle seulement
        if (l.type == 2)
        {
            toLight = normalize(l.direction);
            radiance = l.color * l.strength * saturate(dot(n, toLight));
        }
        else if (l.type == 3 || l.type == 4)
        {
            const bool spot = l.type == 4;
            float d = length(toPoint);
            float attenuation = lightAttenuation(d, l.a, l.b, l.range);
            if (attenuation <= 0.0)
            {
                continue;
            }
            vec3 dir = d > kEpsilon ? toPoint / d : vec3(0.0, 1.0, 0.0);
            if (spot)
            {
                attenuation *= spotCone(l.direction, dir, l.outerCone, l.innerCone);
            }
            radiance = l.color * l.strength * saturate(dot(n, dir)) * attenuation;
        }
        else if (isAreaLight(l.type))
        {
            vec3 center = l.position - offset;
            float window = areaLightWindow(l, center, crntPos);
            if (window <= 0.0)
            {
                continue;
            }
            radiance = l.color * l.strength * window * areaLightFormFactor(l, center, crntPos, n);
        }
        else
        {
            continue;
        }
        sum += radiance * orosmoLightShadow(i, crntPos, n, toLight, eye);
    }
    return sum;
}

void main()
{
    vec3 toProbe = pc.probe.xyz - crntPos;
    float distance = length(toProbe);
    if (!gl_FrontFacing)
    {
        captured = vec4(0.0, 0.0, 0.0, -max(distance, 1e-4)); // face arrière : la sonde est peut-être dans un objet
        return;
    }
    vec3 n = normalize(normal);
    vec4 albedo = color;
#ifdef OROSMO_GI_CAPTURE_ALBEDO_MAP
    albedo *= texture(albedoMap, uv);
#endif
    vec3 emission = drawGlow.rgb;
    float diffuse = 1.0;
#ifdef OROSMO_GI_CAPTURE_PBR
    albedo *= material.baseColorFactor;
    diffuse = 1.0 - saturate(material.params.x); // un métal pur ne renvoie rien en diffus
    emission = drawGlow.a > 0.0 ? drawGlow.rgb : material.emissive.rgb;
#endif
    // Œil des ombres : la caméra de l'image (choix des cascades et fondu comme pour l'image elle-même).
    vec3 eye = frame.invView[3].xyz;
    vec3 toEye = distance > 1e-6 ? toProbe / distance : n;
    // Indirect : la grille de l'image précédente (rebonds multiples), repli sur l'ambiante (et l'IBL) hors de la grille.
    float giWeight;
    vec3 indirect = giIrradiance(crntPos, n, toEye, giWeight);
    vec3 fallback = lights.AmbientLightColor.rgb * lights.AmbientLightStrength;
#ifdef OROSMO_IBL
    fallback += iblIrradiance(crntPos, n) * ibl.params.x;
#endif
    indirect = mix(fallback, indirect, giWeight);
    vec3 radiance = albedo.rgb * diffuse * (directLight(n, eye) + indirect) + emission;
    captured = vec4(radiance, max(distance, 1e-4));
}
