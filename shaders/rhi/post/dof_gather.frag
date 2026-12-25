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
// G1441 : dessinée sur les seuls carrés flous (dof_squares.vert ; ailleurs : champ proche nul, CoC du champ du pixel hors d'atteinte). Une
// tuile nette ou de couleur unie garde sa couleur sans lire le disque ; sans premier plan flou à portée, le champ proche est nul.
#include "dof_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D setup;       // rgb : couleur, a : CoC signé
layout(set = 1, binding = 4) uniform sampler2D tileClasses; // r : CoC proche maximal du voisinage, g : classe (dof_dilate.frag)

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outNear;
layout(location = 1) out vec4 outOwn;

const mat2 kGoldenTurn = mat2(-0.73736888, 0.67549029, -0.67549029, -0.73736888); // rotation de l'angle d'or (2,39996323 rad)

void main()
{
    const ivec2 halfSize = textureSize(setup, 0);
    const ivec2 p = clamp(ivec2(uv * vec2(halfSize)), ivec2(0), halfSize - 1);
    const vec4 center = texelFetch(setup, p, 0);
    const float c = center.a;
    const vec2 tile = texelFetch(tileClasses, min(p / int(pc.params.y), textureSize(tileClasses, 0) - 1), 0).rg;
    const float nearMax = tile.r;
    const float radius = max(nearMax, abs(c));
    if (tile.g < kDofBlurred || radius < 0.5)
    {
        outNear = vec4(0.0);
        outOwn = center;
        return;
    }
    const int n = int(pc.params.x);
    const float rotation = interleavedGradientNoise(vec2(p)) * 6.28318531;
    vec2 direction = vec2(cos(rotation), sin(rotation)); // tourne de l'angle d'or à chaque échantillon
    const float farLimit = 2.0 * max(c, 0.0);            // taille maximale d'un échantillon plus loin que le pixel
    vec3 ownSum = vec3(0.0);
    float ownWeight = 0.0;
    if (nearMax <= 1.0)
    {
        for (int i = 0; i < n; ++i)
        {
            const vec2 offset = radius * sqrt((float(i) + 0.5) / float(n)) * direction; // pixels de rendu
            direction = kGoldenTurn * direction;
            const ivec2 q = clamp(p + ivec2(round(offset * 0.5)), ivec2(0), halfSize - 1);
            const vec4 s = texelFetch(setup, q, 0);
            const float size = s.a > c + 1.0 ? min(abs(s.a), farLimit) : abs(s.a);
            const float w = saturate(size - 2.0 * length(vec2(q - p)) + 1.0);
            ownSum += s.rgb * w;
            ownWeight += w;
        }
        outNear = vec4(0.0);
        outOwn = vec4(ownWeight > 0.0 ? ownSum / ownWeight : center.rgb, c);
        return;
    }
    const float occluder = min(c, 0.0) - 1.0; // un échantillon de CoC plus petit est devant le pixel et devant la mise au point
    vec3 nearSum = vec3(0.0);
    float nearWeight = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const vec2 offset = radius * sqrt((float(i) + 0.5) / float(n)) * direction; // pixels de rendu
        direction = kGoldenTurn * direction;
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
