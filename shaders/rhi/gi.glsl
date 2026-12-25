// M10 L6 (REN-15) : lecture de l'éclairage global par sondes (GiFeature, include/orosmo/renderer/gi_feature.hpp) par un matériau
// ou une capture. Groupe 0 de l'image, liaisons 8 à 10 ajoutées par le plugin ; programmes compilés avec OROSMO_GI
// (GiFeature::shaderDefines). Positions dans le repère des shaders (comme crntPos : la grille et les sondes sont envoyées
// relatives à l'origine des shaders, en double sur le CPU). Disposition std430 identique à GpuGiHeader (static_assert).
#ifndef OROSMO_GI_GLSL
#define OROSMO_GI_GLSL

#extension GL_EXT_control_flow_attributes : enable
#include "gi_common.glsl"

// Attribut de la boucle sur les huit sondes d'une cellule : gi_half.comp la déroule ; les matériaux gardent un programme court.
#ifndef OROSMO_GI_CORNER_LOOP
#define OROSMO_GI_CORNER_LOOP
#endif

layout(set = 0, binding = 8, std430) readonly buffer GiData
{
    OROSMO_GI_DATA_HEADER
    vec4 sh[]; // 9 coefficients (rgb) par sonde, grilles bout à bout ; sh[9 i].w : état (0 vide, 1 valide, -1 dans un objet)
} gi;

layout(set = 0, binding = 9) uniform sampler2D giVisibility;
layout(set = 0, binding = 10) uniform sampler2DArray giReflections;

// Moments vus par la sonde `index` dans la direction donnée (non nulle ; octEncode la divise par sa norme 1 : unitaire ou non).
vec2 giMoments(int index, vec3 direction)
{
    vec2 texel = vec2(giVisibilityTile(index)) + 1.0 + octEncode(direction) * float(OROSMO_GI_VISIBILITY_TEXELS);
    return textureLod(giVisibility, texel * gi.volumeInfo.zw, 0.0).rg;
}

// Poids de la grille v : 1 dans la boîte, 0 à une demi-cellule au-delà (IrradianceVolumeLayout::blendWeight).
float giVolumeWeight(int v, vec3 pos)
{
    if (gi.volumes[v].origin.w <= 0.0)
    {
        return 0.0;
    }
    vec3 boxMax = gi.volumes[v].origin.xyz + vec3(gi.volumes[v].counts.xyz - 1) * gi.volumes[v].cell.xyz;
    vec3 outside = max(gi.volumes[v].origin.xyz - pos, vec3(0.0)) + max(pos - boxMax, vec3(0.0));
    return saturate(1.0 - length(outside) / gi.volumes[v].bias.y);
}

// Irradiance / π de la grille v au point `pos` de normale `n` (unitaire), vu depuis `toEye` (unitaire) : huit sondes de la
// cellule, pondérées par la position, l'orientation et la visibilité (Chebyshev). `weight` : en entrée le poids de la grille au
// point (giVolumeWeight, > 0) ; en sortie 0 si aucune sonde n'est utilisable. Référence CPU : sampleIrradianceVolume
// (probe_volume.cpp). M10 bis L12 : sondes rangées à partir de counts.w, cascades en rangement torique (scroll).
vec3 giVolumeIrradiance(int v, vec3 pos, vec3 n, vec3 toEye, inout float weight)
{
    const GiVolume grid = gi.volumes[v]; // lue une fois : le compilateur ne sort pas ces lectures de la boucle (G1309)
    const vec3 lift = n * grid.cell.w + toEye * grid.bias.x; // le point lu est décalé : pos + lift
    const vec3 local = (pos + lift - grid.origin.xyz) / grid.cell.xyz;
    const ivec3 counts = grid.counts.xyz;
    const ivec3 base = clamp(ivec3(floor(local)), ivec3(0), counts - 2);
    const vec3 inCell = local - vec3(base);
    const vec3 alpha = saturate(inCell);
    // Rangement torique, (base + scroll) % counts par axe : les deux termes sont dans [0, counts - 1], une soustraction au plus suffit.
    // Un reste de division entière par sonde coûtait un tiers de la passe « gi.half » (G1331). `next` : pas vers la sonde suivante de
    // l'axe, qui revient au début après la dernière.
    ivec3 low = base + grid.scroll.xyz;
    low -= mix(ivec3(0), counts, greaterThanEqual(low, counts));
    const ivec3 stride = ivec3(1, counts.x, counts.x * counts.y);
    const ivec3 next = mix(stride, stride - stride * counts, equal(low, counts - 1));
    const int lowIndex = grid.counts.w + low.x + low.y * stride.y + low.z * stride.z;
    float y[9];
    iblShBasis(n, y);
    vec3 sum = vec3(0.0);
    float total = 0.0;
    OROSMO_GI_CORNER_LOOP
    for (int corner = 0; corner < 8; ++corner)
    {
        const bvec3 upper = notEqual(ivec3(corner) & ivec3(1, 2, 4), ivec3(0));
        const ivec3 toCorner = mix(ivec3(0), next, upper);
        const int index = lowIndex + toCorner.x + toCorner.y + toCorner.z;
        const vec4 first = gi.sh[index * 9]; // w : état de la sonde
        if (first.w != 1.0)
        {
            continue;
        }
        const vec3 offset = vec3(upper);
        const vec3 trilinear = 1.0 - abs(alpha - offset);
        const vec3 probeToPoint = (inCell - offset) * grid.cell.xyz; // du point décalé
        const vec3 toProbe = lift - probeToPoint;                    // du point lui-même
        // Point confondu avec la sonde : direction indéfinie ; comptée comme la normale (sonde « devant »).
        const float toProbe2 = dot(toProbe, toProbe);
        const float wrap = (toProbe2 > 1e-12 ? dot(toProbe, n) * inversesqrt(toProbe2) : 1.0) * 0.5 + 0.5;
        float w = wrap * wrap + 0.2;
        const float distance = length(probeToPoint);
        w *= max(0.05, giChebyshev(giMoments(index, distance > 1e-6 ? probeToPoint : vec3(0.0, 1.0, 0.0)), distance));
        w = max(w, 1e-6);
        if (w < 0.2)
        {
            w *= w * w / 0.04;
        }
        w *= trilinear.x * trilinear.y * trilinear.z;
        vec3 e = first.rgb * y[0];
        for (int k = 1; k < 9; ++k)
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
    return sum / total * grid.origin.w;
}

// Irradiance / π au point, lue dans toutes les grilles (M10 bis L12, A139 Q15) : la plus fine d'abord (ordre de l'en-tête), à
// égalité l'ordre d'ajout ; chaque grille suivante ne prend que la part laissée par les précédentes (fondu d'une demi-cellule au
// bord de la grille prioritaire). Une seule grille : exactement le résultat de L6. `weight` : part des grilles (0 : repli sur
// l'ambiante ou l'IBL). Une boucle autour d'un seul appel de giVolumeIrradiance (G1155 : une grande fonction appelée à un seul
// endroit). Référence CPU : sampleIrradianceVolumes / accumulateGridSample (probe_volume.cpp).
vec3 giIrradiance(vec3 pos, vec3 n, vec3 toEye, out float weight)
{
    weight = 0.0;
    vec3 result = vec3(0.0);
    int count = min(int(gi.volumeInfo.x), OROSMO_GI_MAX_GRIDS);
    // Borne constante, sortie par break, sans continue : la forme « v < count && weight < 1.0 » avec des continue ne se
    // terminait pas sous lavapipe de Mesa 25.2 (CI, PR #148). Même calcul, dans le même ordre.
    for (int v = 0; v < OROSMO_GI_MAX_GRIDS; ++v)
    {
        if (v >= count || weight >= 1.0)
        {
            break;
        }
        float w = giVolumeWeight(v, pos);
        if (w > 0.0)
        {
            vec3 e = giVolumeIrradiance(v, pos, n, toEye, w);
            if (w > 0.0)
            {
                if (weight <= 0.0)
                {
                    result = e; // première grille : telle quelle
                    weight = w;
                }
                else
                {
                    float add = w * (1.0 - weight);
                    result = mix(result, e, add / (weight + add));
                    weight += add;
                }
            }
        }
    }
    return result;
}

// Reflet de la scène dans la direction `r` (monde, unitaire) pour la rugosité donnée : sondes de reflet mélangées comme les sondes
// de l'IBL (ProbeSet::sample) ; `weight` : part couverte (0 : repli sur l'IBL, 1 : sondes seules). Références CPU : poids
// reflectionProbeWeight, direction boxProjectedDirection. Court exprès (G1331) : ce calcul est dans tous les matériaux.
vec3 giReflection(vec3 pos, vec3 r, float roughness, out float weight)
{
    const vec3 safe = mix(r, vec3(1e-6), lessThan(abs(r), vec3(1e-6)));
    const vec3 inverse = 1.0 / safe;
    const bvec3 positive = greaterThan(safe, vec3(0.0));
    vec3 sum = vec3(0.0);
    float total = 0.0;
    const int count = min(int(gi.reflection.x), OROSMO_GI_MAX_REFLECTION_PROBES);
    [[dont_unroll]] // sinon le compilateur d'Intel recopie le corps huit fois dans chaque matériau
    for (int i = 0; i < count; ++i)
    {
        const vec4 probe = gi.reflectionPosition[i];
        const vec4 boxMin = gi.reflectionBoxMin[i]; // w : fondu
        const vec4 boxMax = gi.reflectionBoxMax[i]; // w : 0 tant que la sonde n'a pas été capturée
        const vec3 toMin = boxMin.xyz - pos;
        const vec3 toMax = boxMax.xyz - pos;
        const vec3 inside = min(-toMin, toMax);
        const float d = min(inside.x, min(inside.y, inside.z));
        if (d < 0.0 || boxMax.w <= 0.0)
        {
            continue;
        }
        const float w = boxMin.w > 0.0 ? saturate(d / boxMin.w) : 1.0;
        // Parallaxe : le point est dans la boîte, le rayon en sort par la première des trois faces qu'il regarde.
        const vec3 leave = mix(toMin, toMax, positive) * inverse;
        const vec3 hit = pos + r * min(leave.x, min(leave.y, leave.z)) - probe.xyz;
        // octEncode divise par la norme 1 : direction unitaire ou non ; point de sortie confondu avec la sonde : le rayon lui-même.
        const vec2 uv = octEncode(dot(hit, hit) > 1e-12 ? hit : r);
        sum += w * textureLod(giReflections, vec3(uv, probe.w), roughness * gi.reflection.y).rgb;
        total += w;
    }
    weight = min(total, 1.0);
    // Moyenne pondérée des sondes ; l'appelant fait mix(repli, ceci, weight).
    return total > 0.0 ? sum * (gi.reflection.z / total) : vec3(0.0);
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
