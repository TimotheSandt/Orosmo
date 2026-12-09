// M10 L6 (REN-15) : lecture de l'éclairage global par sondes (GiFeature, include/orosmo/renderer/gi_feature.hpp) par un matériau
// ou une capture. Groupe 0 de l'image, liaisons 8 à 10 ajoutées par le plugin ; programmes compilés avec OROSMO_GI
// (GiFeature::shaderDefines). Positions dans le repère des shaders (comme crntPos : la grille et les sondes sont envoyées
// relatives à l'origine des shaders, en double sur le CPU). Disposition std430 identique à GpuGiHeader (static_assert).
#ifndef OROSMO_GI_GLSL
#define OROSMO_GI_GLSL

#include "gi_common.glsl"

layout(set = 0, binding = 8, std430) readonly buffer GiData
{
    vec4 volumeOrigin; // xyz : sonde (0, 0, 0) ; w : intensité (0 : pas de grille)
    vec4 volumeCell;   // xyz : taille d'une cellule ; w : décalage le long de la normale (m)
    // x : décalage vers l'observateur (m) ; y : demi-cellule la plus petite (fondu hors de la boîte) ; zw : 1 / taille de l'atlas
    vec4 volumeBias;
    ivec4 volumeCounts; // xyz : sondes par axe ; w : nombre de sondes
    vec4 reflection;   // x : sondes de reflet ; y : dernier niveau (rugosité 1) ; z : intensité ; w : 0
    vec4 reflectionPosition[OROSMO_GI_MAX_REFLECTION_PROBES]; // xyz : point de capture ; w : couche
    vec4 reflectionBoxMin[OROSMO_GI_MAX_REFLECTION_PROBES];   // xyz ; w : fondu (m)
    vec4 reflectionBoxMax[OROSMO_GI_MAX_REFLECTION_PROBES];   // xyz ; w : 1 une fois capturée ou chargée
    vec4 sh[];         // 9 coefficients (rgb) par sonde ; sh[9 i].w : état (0 vide, 1 valide, -1 dans un objet)
} gi;

layout(set = 0, binding = 9) uniform sampler2D giVisibility;
layout(set = 0, binding = 10) uniform sampler2DArray giReflections;

vec2 giMoments(int index, vec3 direction)
{
    vec2 texel = vec2(giVisibilityTile(index)) + 1.0 + octEncode(direction) * float(OROSMO_GI_VISIBILITY_TEXELS);
    return textureLod(giVisibility, texel * gi.volumeBias.zw, 0.0).rg;
}

// Poids de la grille : 1 dans la boîte, 0 à une demi-cellule au-delà (IrradianceVolumeLayout::blendWeight).
float giVolumeWeight(vec3 pos)
{
    if (gi.volumeOrigin.w <= 0.0 || gi.volumeCounts.w <= 0)
    {
        return 0.0;
    }
    vec3 boxMax = gi.volumeOrigin.xyz + vec3(gi.volumeCounts.xyz - 1) * gi.volumeCell.xyz;
    vec3 outside = max(gi.volumeOrigin.xyz - pos, vec3(0.0)) + max(pos - boxMax, vec3(0.0));
    return saturate(1.0 - length(outside) / gi.volumeBias.y);
}

// Irradiance / π au point `pos` de normale `n` (unitaire), vu depuis `toEye` (unitaire) : huit sondes de la cellule, pondérées
// par la position, l'orientation et la visibilité (Chebyshev). `weight` : part de la grille (0 : repli sur l'ambiante ou l'IBL).
// Référence CPU : sampleIrradianceVolume (probe_volume.cpp).
vec3 giIrradiance(vec3 pos, vec3 n, vec3 toEye, out float weight)
{
    weight = giVolumeWeight(pos);
    if (weight <= 0.0)
    {
        return vec3(0.0);
    }
    vec3 biased = pos + n * gi.volumeCell.w + toEye * gi.volumeBias.x;
    vec3 local = (biased - gi.volumeOrigin.xyz) / gi.volumeCell.xyz;
    ivec3 base = clamp(ivec3(floor(local)), ivec3(0), gi.volumeCounts.xyz - 2);
    vec3 alpha = saturate(local - vec3(base));
    float y[9];
    iblShBasis(n, y);
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (int corner = 0; corner < 8; ++corner)
    {
        ivec3 offset = ivec3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1);
        ivec3 c = base + offset;
        int index = c.x + gi.volumeCounts.x * (c.y + gi.volumeCounts.y * c.z);
        if (gi.sh[index * 9].w != 1.0)
        {
            continue;
        }
        vec3 probePos = gi.volumeOrigin.xyz + vec3(c) * gi.volumeCell.xyz;
        vec3 trilinear = mix(vec3(1.0) - alpha, alpha, vec3(offset));
        // Point confondu avec la sonde : normalize(vec3(0)) est indéfini (NaN) ; repli sur la normale (sonde « devant »).
        vec3 toProbe = probePos - pos;
        toProbe = dot(toProbe, toProbe) > 1e-12 ? normalize(toProbe) : n;
        float wrap = (dot(toProbe, n) + 1.0) * 0.5;
        float w = wrap * wrap + 0.2;
        vec3 probeToPoint = biased - probePos;
        float distance = length(probeToPoint);
        vec3 dir = distance > 1e-6 ? probeToPoint / distance : vec3(0.0, 1.0, 0.0);
        w *= max(0.05, giChebyshev(giMoments(index, dir), distance));
        w = max(w, 1e-6);
        if (w < 0.2)
        {
            w *= w * w / 0.04;
        }
        w *= trilinear.x * trilinear.y * trilinear.z;
        vec3 e = vec3(0.0);
        for (int k = 0; k < 9; ++k)
        {
            e += gi.sh[index * 9 + k].rgb * y[k];
        }
        sum += w * max(e, vec3(0.0));
        total += w;
    }
    if (total <= 0.0)
    {
        weight = 0.0;
        return vec3(0.0);
    }
    return sum / total * gi.volumeOrigin.w;
}

// Poids d'une sonde de reflet au point (reflectionProbeWeight).
float giReflectionWeight(int i, vec3 pos)
{
    vec3 inside = min(pos - gi.reflectionBoxMin[i].xyz, gi.reflectionBoxMax[i].xyz - pos);
    float d = min(inside.x, min(inside.y, inside.z));
    if (d < 0.0)
    {
        return 0.0;
    }
    float blend = gi.reflectionBoxMin[i].w;
    return blend > 0.0 ? saturate(d / blend) : 1.0;
}

// Correction de parallaxe (boxProjectedDirection).
vec3 giBoxProject(int i, vec3 pos, vec3 r)
{
    vec3 safe = mix(r, vec3(1e-6), lessThan(abs(r), vec3(1e-6)));
    vec3 t1 = (gi.reflectionBoxMax[i].xyz - pos) / safe;
    vec3 t2 = (gi.reflectionBoxMin[i].xyz - pos) / safe;
    vec3 far = max(t1, t2);
    float t = max(min(far.x, min(far.y, far.z)), 0.0);
    vec3 hit = pos + r * t - gi.reflectionPosition[i].xyz;
    float len = length(hit);
    return len > 1e-6 ? hit / len : r;
}

// Reflet de la scène dans la direction `r` (monde, unitaire) pour la rugosité donnée : sondes de reflet mélangées comme les sondes
// de l'IBL (ProbeSet::sample) ; `weight` : part couverte (0 : repli sur l'IBL, 1 : sondes seules).
vec3 giReflection(vec3 pos, vec3 r, float roughness, out float weight)
{
    vec3 sum = vec3(0.0);
    float total = 0.0;
    int count = min(int(gi.reflection.x), OROSMO_GI_MAX_REFLECTION_PROBES);
    for (int i = 0; i < count; ++i)
    {
        if (gi.reflectionBoxMax[i].w <= 0.0)
        {
            continue;
        }
        float w = giReflectionWeight(i, pos);
        if (w <= 0.0)
        {
            continue;
        }
        vec3 dir = giBoxProject(i, pos, r);
        sum += w * textureLod(giReflections, vec3(octEncode(dir), gi.reflectionPosition[i].w), roughness * gi.reflection.y).rgb;
        total += w;
    }
    weight = min(total, 1.0);
    if (total <= 0.0)
    {
        return vec3(0.0);
    }
    return sum / total * gi.reflection.z; // couverture partielle : mix(repli, ceci, weight) = repli × (1 - total) + somme
}

// Part spéculaire de l'environnement, approximation analytique de Karis (même formule que ssrEnvBrdfApprox) : pour les maillages
// sans table BRDF (mesh.frag).
vec3 giEnvBrdfApprox(vec3 f0, float roughness, float nDotV)
{
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * nDotV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

#endif
