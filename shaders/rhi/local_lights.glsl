// G1470 : apport d'une ponctuelle ou d'un projecteur du tampon des lumières, sans son ombre, pour l'éclairage de Phong de mesh.frag ; même
// calcul dans la scène (mesh.frag) et dans la tuile à demi-résolution (area_half.comp). À inclure après lights.glsl et light_block.glsl.
#ifndef OROSMO_LOCAL_LIGHTS_GLSL
#define OROSMO_LOCAL_LIGHTS_GLSL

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
    return radiance * phongLobes(dot(pixel.n, l), dot(pixel.toEye, l), pixel.nDotEye, spot);
}

// G1470 : OROSMO_LOCAL_LIGHT_SHARPNESS (tuile à demi-résolution) : à quelle vitesse la somme change d'un point à l'autre : apport de chaque
// lumière sur le carré de sa distance, quatre fois plus pour un projecteur, au reflet deux fois plus étroit. Multipliée par le carré d'un pas,
// c'est l'erreur qu'on fait en ligne droite entre deux points de la tuile, même si le sommet d'un reflet tombe entre les deux.
#ifdef OROSMO_LOCAL_LIGHT_SHARPNESS
float localSharpness = 0.0;
#endif

// Somme des ponctuelles et projecteurs sans ombre : la suite `firstLocal`..`firstArea` de la chaîne, ou en forward+ celles du cluster.
#ifdef OROSMO_FORWARD_PLUS
vec3 unshadowedLocalLights(LitPixel pixel, LightCluster cluster)
#else
vec3 unshadowedLocalLights(LitPixel pixel)
#endif
{
    vec3 sum = vec3(0.0);
#ifdef OROSMO_FORWARD_PLUS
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
#else
    const int end = lights.firstArea;
    for (int next = lights.firstLocal; next != end;)
    {
        const int i = next;
        next = lights.lights[i].next;
#endif
        const vec3 toLight = lights.lights[i].position - pixel.offset - pixel.position;
        const float distance2 = dot(toLight, toLight);
        const float reach = lights.lights[i].reach;
        if (distance2 < reach * reach) // G1421 : hors de portée, le reste de la lumière n'est pas lu
        {
            const vec3 radiance = localLightPhong(i, toLight, distance2, pixel);
            sum += radiance;
#ifdef OROSMO_LOCAL_LIGHT_SHARPNESS
            const float peak = max(radiance.r, max(radiance.g, radiance.b));
            localSharpness += peak * (lights.lights[i].type == 4 ? 4.0 : 1.0) / max(distance2, 1.0e-6);
#endif
        }
    }
    return sum;
}

#endif
