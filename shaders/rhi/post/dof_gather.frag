#version 450
// REN-20a : profondeur de champ, gather à demi-résolution. Disque d'échantillons (spirale de l'angle d'or, tournée par un bruit
// déterministe) de rayon R = max(CoC proche des tuiles voisines, |CoC du pixel|). Deux sorties :
//   0. champ proche (near field), PRÉMULTIPLIÉ : les échantillons nettement devant le pixel et devant la mise au point
//      (CoC < min(c, 0) − 1) le recouvrent. Chacun répartit sa couleur sur son disque de rayon |CoC| : il représente l'aire π R² / n,
//      sa densité au pixel vaut donc R² / (n CoC²) s'il le couvre. Couverture (alpha) = somme des densités, bornée à 1 ;
//   1. champ du pixel lui-même (proche ou lointain), alpha = CoC du pixel (pour l'agrandissement bilatéral) : moyenne des autres
//      échantillons dont le CoC couvre la distance ; un échantillon plus loin que le pixel ne s'étend pas au-delà de deux fois le
//      CoC lointain du pixel (le fond ne bave pas sur un objet plus net, Gustafsson 2018).
// Distances et CoC en pixels de rendu (deux fois les pixels de demi-résolution).
#include "camera_effects_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D setup; // rgb : couleur, a : CoC signé
layout(set = 1, binding = 1) uniform sampler2D tiles; // r : CoC proche maximal du voisinage

layout(push_constant) uniform Push
{
    vec4 params; // x : échantillons, y : côté d'une tuile (pixels de demi-résolution)
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outNear;
layout(location = 1) out vec4 outOwn;

const float kGoldenAngle = 2.39996323;

void main()
{
    const ivec2 halfSize = textureSize(setup, 0);
    const ivec2 p = clamp(ivec2(uv * vec2(halfSize)), ivec2(0), halfSize - 1);
    const vec4 center = texelFetch(setup, p, 0);
    const float c = center.a;
    const int tile = int(pc.params.y);
    const float nearMax = texelFetch(tiles, min(p / tile, textureSize(tiles, 0) - 1), 0).r;
    const float radius = max(nearMax, abs(c));
    if (radius < 0.5)
    {
        outNear = vec4(0.0);
        outOwn = center;
        return;
    }
    const int n = int(pc.params.x);
    const float rotation = interleavedGradientNoise(vec2(p)) * 6.28318531;
    const float occluder = min(c, 0.0) - 1.0; // un échantillon de CoC plus petit est devant le pixel et devant la mise au point
    const float farLimit = 2.0 * max(c, 0.0);  // taille maximale d'un échantillon plus loin que le pixel
    vec3 nearSum = vec3(0.0);
    float nearWeight = 0.0;
    vec3 ownSum = vec3(0.0);
    float ownWeight = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const float r = radius * sqrt((float(i) + 0.5) / float(n)); // pixels de rendu
        const float a = float(i) * kGoldenAngle + rotation;
        const vec2 offset = r * vec2(cos(a), sin(a));
        const ivec2 q = clamp(p + ivec2(round(offset * 0.5)), ivec2(0), halfSize - 1);
        const vec4 s = texelFetch(setup, q, 0);
        const float dist = 2.0 * length(vec2(q - p));
        if (s.a < occluder)
        {
            const float size = max(-s.a, max(dist, 1.0));
            const float density = saturate(-s.a - dist + 1.0) * (radius * radius) / (float(n) * size * size);
            nearSum += s.rgb * density;
            nearWeight += density;
        }
        else
        {
            const float size = s.a > c + 1.0 ? min(abs(s.a), farLimit) : abs(s.a);
            const float w = saturate(size - dist + 1.0);
            ownSum += s.rgb * w;
            ownWeight += w;
        }
    }
    const float alpha = saturate(nearWeight);
    outNear = nearWeight > 0.0 ? vec4(nearSum / nearWeight * alpha, alpha) : vec4(0.0);
    outOwn = vec4(ownWeight > 0.0 ? ownSum / ownWeight : center.rgb, c);
}
