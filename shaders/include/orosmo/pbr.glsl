// Boîte à outils de shaders (REN-22) : BRDF physique (GGX / Smith / Schlick), flux de travail métallique-rugosité.
// Toutes les directions sont unitaires, dans le même espace ; l est vers la lumière, v vers l'œil.
#ifndef OROSMO_PBR_GLSL
#define OROSMO_PBR_GLSL

#include "math.glsl"

// Distribution normale GGX (Trowbridge-Reitz), alpha = rugosité^2.
float distributionGGX(float nDotH, float alpha)
{
    float a2 = alpha * alpha;
    float d = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / (kPi * d * d);
}

// Visibilité de Smith-GGX corrélée à la hauteur : V = G / (4 nDotL nDotV).
float visibilitySmithGGXCorrelated(float nDotV, float nDotL, float alpha)
{
    float a2 = alpha * alpha;
    float gv = nDotL * sqrt(nDotV * nDotV * (1.0 - a2) + a2);
    float gl = nDotV * sqrt(nDotL * nDotL * (1.0 - a2) + a2);
    float sum = gv + gl;
    return sum > 0.0 ? 0.5 / sum : 0.0;
}

// Fresnel de Schlick.
vec3 fresnelSchlick(float vDotH, vec3 f0) { return f0 + (1.0 - f0) * pow5(1.0 - vDotH); }
vec3 fresnelSchlick(float vDotH, vec3 f0, float f90) { return f0 + (vec3(f90) - f0) * pow5(1.0 - vDotH); }

// Réflectance à incidence normale : 0.04 pour un diélectrique, albedo pour un métal.
vec3 baseReflectance(vec3 albedo, float metallic) { return mix(vec3(0.04), albedo, metallic); }

// Diffus de Lambert, albedo atténué par le métal.
vec3 diffuseLambert(vec3 albedo, float metallic) { return albedo * (1.0 - metallic) * kInvPi; }

// BRDF complète (diffus Lambert + spéculaire Cook-Torrance GGX) multipliée par nDotL : à multiplier par la radiance incidente.
// roughness est la rugosité perceptuelle (alpha = roughness^2, bornée pour éviter les pics dégénérés).
vec3 brdfGGX(vec3 n, vec3 v, vec3 l, vec3 albedo, float metallic, float roughness)
{
    float nDotL = dot(n, l);
    if (nDotL <= 0.0)
    {
        return vec3(0.0);
    }
    vec3 h = normalize(v + l);
    float nDotV = max(dot(n, v), 1e-4);
    float nDotH = saturate(dot(n, h));
    float vDotH = saturate(dot(v, h));
    float alpha = max(roughness * roughness, 0.002);
    vec3 f = fresnelSchlick(vDotH, baseReflectance(albedo, metallic));
    float d = distributionGGX(nDotH, alpha);
    float vis = visibilitySmithGGXCorrelated(nDotV, nDotL, alpha);
    vec3 specular = f * (d * vis);
    vec3 diffuse = (vec3(1.0) - f) * diffuseLambert(albedo, metallic);
    return (diffuse + specular) * nDotL;
}

// ── M10 bis L8 (REN-12b) : vernis (KHR_materials_clearcoat) et tissu (KHR_materials_sheen) ──────────────────────────────────

// Fresnel du vernis (clearcoat) : diélectrique d'indice 1,5, F0 = 0,04 (Schlick), à évaluer avec n_vernis · v (spec glTF).
float clearcoatFresnel(float nDotV) { return 0.04 + 0.96 * pow5(1.0 - saturate(nDotV)); }

// Lobe du vernis × nDotL, sans Fresnel ni facteur (glTF : specular_brdf = D × V) : GGX, Smith corrélé. La spec glTF mélange la
// couche de base et ce lobe par `facteur × clearcoatFresnel(n · v)` : la somme reste ≤ 1 si la base l'est.
float brdfClearcoat(vec3 n, vec3 v, vec3 l, float roughness)
{
    float nDotL = dot(n, l);
    if (nDotL <= 0.0)
    {
        return 0.0;
    }
    vec3 h = normalize(v + l);
    float nDotV = max(dot(n, v), 1e-4);
    float alpha = max(roughness * roughness, 0.002);
    return distributionGGX(saturate(dot(n, h)), alpha) * visibilitySmithGGXCorrelated(nDotV, nDotL, alpha) * nDotL;
}

// Tissu (sheen) : rugosité perceptuelle bornée en bas (alpha = r², glTF) ; domaine de l'albédo analytique `sheenAlbedo`.
const float kSheenMinRoughness = 0.05;

// Distribution « Charlie » d'Estevez et Kulla (2017) : (2 + 1/α) sin(θh)^(1/α) / 2π, α = r².
float distributionCharlie(float nDotH, float roughness)
{
    float alpha = roughness * roughness;
    float inv = 1.0 / alpha;
    float sin2 = max(1.0 - nDotH * nDotH, 0.0);
    return (2.0 + inv) * pow(sin2, 0.5 * inv) / kTwoPi;
}

// Masquage de Charlie : ajustement L(x) = a / (1 + b x^c) + d x + e d'Estevez et Kulla, interpolé par (1 - α)² entre α = 1 et α = 0
// (coefficients de l'article, comme le Sample Viewer de Khronos).
float sheenLambdaFit(float x, float alpha)
{
    float t = (1.0 - alpha) * (1.0 - alpha);
    float a = mix(21.5473, 25.3245, t);
    float b = mix(3.82987, 3.32435, t);
    float c = mix(0.19823, 0.16801, t);
    float d = mix(-1.97760, -1.27393, t);
    float e = mix(-4.32054, -4.85967, t);
    return a / (1.0 + b * pow(x, c)) + d * x + e;
}
float sheenLambda(float cosTheta, float alpha)
{
    float c = abs(cosTheta);
    return c < 0.5 ? exp(sheenLambdaFit(c, alpha)) : exp(2.0 * sheenLambdaFit(0.5, alpha) - sheenLambdaFit(1.0 - c, alpha));
}
// Visibilité V = G / (4 nDotL nDotV), bornée à [0, 1] comme le Sample Viewer.
float visibilityCharlie(float nDotV, float nDotL, float roughness)
{
    float alpha = roughness * roughness;
    return saturate(1.0 / ((1.0 + sheenLambda(nDotV, alpha) + sheenLambda(nDotL, alpha)) * (4.0 * nDotV * nDotL)));
}

// Lobe du tissu × nDotL : couleur × D × V × nDotL (rugosité bornée à kSheenMinRoughness).
vec3 brdfSheen(vec3 n, vec3 v, vec3 l, vec3 sheenColor, float roughness)
{
    float nDotL = dot(n, l);
    if (nDotL <= 0.0)
    {
        return vec3(0.0);
    }
    float r = clamp(roughness, kSheenMinRoughness, 1.0);
    vec3 h = normalize(v + l);
    float nDotV = max(dot(n, v), 1e-4);
    return sheenColor * (distributionCharlie(saturate(dot(n, h)), r) * visibilityCharlie(nDotV, nDotL, r) * nDotL);
}

// Albédo directionnel du lobe de tissu (couleur 1) : E(μ, r) = ∫ D V (n · l) dω. Ajustement ANALYTIQUE (A139 : pas de table,
// ibl.cpp inchangé) exp(c0 + c1 μ + c2 μ²), chaque ci en (1, r, r², 1/r, 1/r²), ajusté (moindres carrés) sur l'intégrale
// numérique de brdfSheen pour r dans [0,05 ; 1] et μ dans [0,02 ; 1] : écart absolu ≤ 0,04 vérifié pour r de 0,1 à 1 (0,032
// mesuré), ≤ 0,03 pour μ ≥ 0,1 (0,026 mesuré) (tests/renderer/materials_advanced_tests.cpp, G1135).
float sheenAlbedo(float nDotV, float roughness)
{
    float r = clamp(roughness, kSheenMinRoughness, 1.0);
    float r2 = r * r;
    float ir = 1.0 / r;
    float ir2 = ir * ir;
    float c0 = -0.58438 - 0.2016 * r + 0.45972 * r2 + 0.14194 * ir - 0.0041406 * ir2;
    float c1 = -5.3069 + 10.807 * r - 6.7402 * r2 - 0.53891 * ir + 0.0043467 * ir2;
    float c2 = -1.1367 - 2.2408 * r + 2.6776 * r2 + 1.1036 * ir - 0.22366 * ir2;
    float mu = saturate(nDotV);
    return exp(c0 + mu * (c1 + mu * c2));
}

// Part de la couche de base qui reste sous le tissu (glTF : 1 - max(couleur) × E(n · v)), bornée à [0, 1].
float sheenAlbedoScaling(vec3 sheenColor, float nDotV, float roughness)
{
    return saturate(1.0 - max(sheenColor.r, max(sheenColor.g, sheenColor.b)) * sheenAlbedo(nDotV, roughness));
}

#endif
