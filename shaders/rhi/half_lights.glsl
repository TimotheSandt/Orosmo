// G1380, G1470 : somme des lumières locales sans ombre en un point, telle que mesh.frag la calcule : ponctuelles, projecteurs et lumières de
// surface (diffus exact + lobe de rugosité 0,58). Partagée par la tuile à demi-résolution (area_half.comp) et par ses bords
// (area_edges.comp). OROSMO_NO_AREA_LIGHTS : aucune lumière de surface, le programme n'a pas leur calcul (deux fois plus de pixels à la
// fois, G1420). Déclare la caméra (groupe 0, liaison 0).
#ifndef OROSMO_HALF_LIGHTS_GLSL
#define OROSMO_HALF_LIGHTS_GLSL

#include "../include/orosmo/lights.glsl"
#include "frame_data.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
#ifdef OROSMO_FORWARD_PLUS
#include "clusters.glsl" // G1423 : seulement les lumières du cluster du pixel
#endif
#include "local_lights.glsl"

layout(set = 0, binding = 0, std140) uniform CamBlock
{
    vec3 position;
    mat4 matrix;
} camera;

vec3 unshadowedLightsAt(vec3 position, vec3 normal)
{
    const LitPixel pixel = litPixelAt(position, normal, camera.position);
#ifdef OROSMO_FORWARD_PLUS
    const LightCluster cluster = clusterAt(position);
    vec3 sum = unshadowedLocalLights(pixel, cluster);
#else
    vec3 sum = unshadowedLocalLights(pixel);
#endif
#ifndef OROSMO_NO_AREA_LIGHTS
    const AreaView view = areaPhongView(normal, pixel.toEye);
#ifdef OROSMO_FORWARD_PLUS
    for (uint k = cluster.count; k > 0u; --k) // elles finissent sa liste
    {
        const uint entry = clusterEntry(cluster.index, k - 1u);
        if ((entry & kClusterUnshadowedBit) == 0u)
        {
            break;
        }
        const int i = int(entry & kClusterRankMask);
#else
    for (int next = lights.firstUnshadowedArea; next < lights.size;)
    {
        const int i = next;
        next = lights.lights[i].next;
#endif
        const vec3 toLight = lights.lights[i].position - pixel.offset - position;
        const float reach = lights.lights[i].reach;
        if (dot(toLight, toLight) < reach * reach) // G1421 : hors de portée, le reste de la lumière n'est pas lu
        {
            sum += areaPhongRadiance(lights.lights[i], pixel.offset, position, view);
        }
    }
#endif
    return sum;
}

#endif
