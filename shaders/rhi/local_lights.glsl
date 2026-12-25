// G1470 : apport d'une ponctuelle ou d'un projecteur du tampon des lumières, sans son ombre, pour l'éclairage de Phong de mesh.frag ; même
// calcul dans la scène (mesh.frag) et dans la tuile à demi-résolution (area_half.comp). À inclure après lights.glsl et light_block.glsl.
#ifndef OROSMO_LOCAL_LIGHTS_GLSL
#define OROSMO_LOCAL_LIGHTS_GLSL
#extension GL_EXT_control_flow_attributes : enable

// Ce que la boucle des lumières lit du pixel, calculé une fois avant elle (G1421).
struct LitPixel
{
    vec3 position; // repère des shaders
    vec3 n;        // normale unitaire
    vec3 toEye;    // vers la caméra, unitaire
    float nDotEye;
    vec3 offset; // des coordonnées monde des lumières au repère des shaders (rendu relatif à la caméra, REN-02)
};

LitPixel litPixelAt(vec3 position, vec3 n, vec3 eye)
{
    const vec3 toEye = normalize(eye - position);
    return LitPixel(position, n, toEye, dot(n, toEye), (frame.cameraWorldHigh.xyz + frame.cameraWorldLow.xyz) - frame.cameraRelativeOrigin.xyz);
}

// G1470 : OROSMO_LOCAL_LIGHT_SHARPNESS (tuile à demi-résolution) : à quelle vitesse la somme change d'un point à l'autre, pour savoir ce qu'on
// perdrait en ligne droite entre deux points de la tuile, même si le sommet d'un reflet tombe entre les deux.
// x : apport de chaque lumière sur le carré de sa distance, quatre fois plus pour un projecteur, au reflet deux fois plus étroit ; à
//     multiplier par le carré d'un pas sur la surface.
// y : reflets seuls ; à multiplier par le carré de l'angle dont la normale tourne d'un point à l'autre (petit objet rond).
#ifdef OROSMO_LOCAL_LIGHT_SHARPNESS
vec2 localSharpness = vec2(0.0);
#endif

// `toLight` : du point à la lumière i, `distance2` son carré, sous le carré de sa portée (déjà vérifié : les 32 premiers octets suffisent).
vec3 localLightPhong(int i, vec3 toLight, float distance2, LitPixel pixel)
{
    vec3 radiance = lights.lights[i].color * lights.lights[i].strength;
    const bool spot = lights.lights[i].type == 4;
    const vec3 l = directionToLight(toLight, distance2);
    radiance *= lightFalloff(distance2, lights.lights[i].a, lights.lights[i].b, lights.lights[i].range);
    if (spot)
    {
        radiance *= spotCone(lights.lights[i].direction, l, lights.lights[i].outerCone, lights.lights[i].innerCone);
    }
    const float nDotL = dot(pixel.n, l);
    const float lobes = phongLobes(nDotL, dot(pixel.toEye, l), pixel.nDotEye, spot);
#ifdef OROSMO_LOCAL_LIGHT_SHARPNESS
    const float peak = max(radiance.r, max(radiance.g, radiance.b)) * (spot ? 4.0 : 1.0);
    localSharpness += peak * vec2(lobes / max(distance2, 1.0e-6), 8.0 * (lobes - saturate(nDotL)));
#endif
    return radiance * lobes;
}

// G1473 : lumières du groupe `g` (quatre lumières, light_block.glsl) dont la portée atteint le point, un bit chacune ; rang de la k-ième. La
// plupart des lumières n'atteignent pas le pixel : suivre la chaîne pour les écarter une à une coûtait autant que calculer les autres.
uint localGroupInReach(int g, vec3 position, vec3 offset)
{
    const vec3 d0 = lights.lights[g].position - offset - position;
    const vec3 d1 = lights.lights[g].direction - offset - position;
    const vec3 d2 = lights.lights[g].color - offset - position;
    const vec3 d3 = lights.lights[g].axis - offset - position;
    return (dot(d0, d0) < lights.lights[g].reach ? 1u : 0u) | (dot(d1, d1) < lights.lights[g].pad2 ? 2u : 0u) |
           (dot(d2, d2) < lights.lights[g].strength ? 4u : 0u) | (dot(d3, d3) < lights.lights[g].halfWidth ? 8u : 0u);
}
int localGroupRank(int g, int k)
{
    return int(k < 2 ? (k == 0 ? lights.lights[g].outerCone : lights.lights[g].innerCone) : (k == 2 ? lights.lights[g].a : lights.lights[g].b));
}

// Apport d'une lumière à portée.
vec3 localLightHere(int i, LitPixel pixel)
{
    const vec3 toLight = lights.lights[i].position - pixel.offset - pixel.position;
    return localLightPhong(i, toLight, dot(toLight, toLight), pixel);
}

// Somme des ponctuelles et projecteurs sans ombre : leurs groupes, ou en forward+ ceux de la liste du cluster.
#ifdef OROSMO_FORWARD_PLUS
vec3 unshadowedLocalLights(LitPixel pixel, LightCluster cluster)
{
    vec3 sum = vec3(0.0);
    for (uint k = 0u; k < cluster.count; ++k)
    {
        const uint entry = clusterEntry(cluster.index, k);
        if ((entry & kClusterLocalBit) == 0u)
        {
            if ((entry & kClusterAreaBit) != 0u)
            {
                break; // elles sont avant les lumières de surface
            }
            continue;
        }
        const int i = int(entry & kClusterRankMask);
        const vec3 toLight = lights.lights[i].position - pixel.offset - pixel.position;
        const float reach = lights.lights[i].reach;
        if (dot(toLight, toLight) < reach * reach) // G1421 : hors de portée, le reste de la lumière n'est pas lu
        {
            sum += localLightHere(i, pixel);
        }
    }
    return sum;
}
#else
vec3 unshadowedLocalLights(LitPixel pixel)
{
    vec3 sum = vec3(0.0);
    const int end = lights.size + lights.localGroups;
    for (int g = lights.size; g < end; ++g)
    {
        const uint near = localGroupInReach(g, pixel.position, pixel.offset);
        [[dont_unroll]] // une seule copie du calcul : quatre alourdissaient un programme déjà trop gros
        for (int k = 0; k < 4 && (near >> k) != 0u; ++k)
        {
            if ((near & (1u << k)) != 0u)
            {
                sum += localLightHere(localGroupRank(g, k), pixel);
            }
        }
    }
    return sum;
}
#endif

#endif
