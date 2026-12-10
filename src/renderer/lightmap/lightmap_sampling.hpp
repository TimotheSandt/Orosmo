// M10 L7c-3 (REN-16, lightmaps) : outils mathématiques déterministes du traceur de lightmaps, privés au renderer (L7c-4 les
// reprendra pour les rebonds). Règle 9 : mêmes octets sur toutes les plateformes. Aucune fonction transcendante de la libm (sin,
// cos, atan, pow, exp…), dont l'arrondi change entre glibc, macOS et MinGW : sinus, cosinus et arc tangente sont des polynômes
// écrits ici, évalués avec + - * / et sqrt seulement (exacts en IEEE 754 ; `-ffp-contract=off` interdit la fusion en FMA,
// mk/engine.mk). Contrôlé par tools/check_deterministic_math.py (dossier src/renderer/lightmap).
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

namespace orosmo::renderer::lightmap_detail
{

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kHalfPi = 1.57079632679489661923f;
inline constexpr float kQuarterPi = 0.78539816339744830962f;
inline constexpr float kInvPi = 0.31830988618379067154f;
inline constexpr float kDegreesToRadians = kPi / 180.0f;

// Sinus et cosinus sur [-π/4, π/4] : séries de Taylor (Horner) jusqu'à x⁹ et x¹⁰, erreur sous 2e-9, sous l'arrondi d'un float.
inline float sinSmall(float x) noexcept
{
    const float x2 = x * x;
    return x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f + x2 * (1.0f / 362880.0f)))));
}

inline float cosSmall(float x) noexcept
{
    const float x2 = x * x;
    return 1.0f + x2 * (-0.5f + x2 * (1.0f / 24.0f + x2 * (-1.0f / 720.0f + x2 * (1.0f / 40320.0f + x2 * (-1.0f / 3628800.0f)))));
}

// Arc tangente sur [-tan(π/8), tan(π/8)] : série jusqu'à x¹⁷ (erreur sous 3e-9).
inline float atanSmall(float x) noexcept
{
    const float x2 = x * x;
    float sum = 1.0f / 17.0f;
    sum = -1.0f / 15.0f + x2 * sum;
    sum = 1.0f / 13.0f + x2 * sum;
    sum = -1.0f / 11.0f + x2 * sum;
    sum = 1.0f / 9.0f + x2 * sum;
    sum = -1.0f / 7.0f + x2 * sum;
    sum = 1.0f / 5.0f + x2 * sum;
    sum = -1.0f / 3.0f + x2 * sum;
    sum = 1.0f + x2 * sum;
    return x * sum;
}

// Arc tangente d'un réel positif ou nul (+∞ : π/2) : réduction à [0, 1] (atan x = π/2 - atan 1/x), puis à [-tan(π/8), tan(π/8)]
// (atan x = π/4 + atan((x - 1) / (x + 1))).
inline float atanPositive(float x) noexcept
{
    if (!(x > 0.0f))
    {
        return 0.0f;
    }
    const bool inverted = x > 1.0f;
    const float y = inverted ? 1.0f / x : x;
    const float a = y > 0.41421356f ? kQuarterPi + atanSmall((y - 1.0f) / (y + 1.0f)) : atanSmall(y);
    return inverted ? kHalfPi - a : a;
}

// Angle entre deux vecteurs unitaires, stable partout (Kahan) : 2 atan(|a - b| / |a + b|) ; π pour deux vecteurs opposés.
inline float angleBetween(const glm::vec3 &a, const glm::vec3 &b) noexcept
{
    const float across = glm::length(a + b);
    const float along = glm::length(a - b);
    if (!(across > 0.0f))
    {
        return kPi;
    }
    return 2.0f * atanPositive(along / across);
}

// Opposé d'un vecteur, composante par composante. Ne pas écrire `-v` sur un vecteur glm : glm 0.9.9 (apt, Linux) calcule -v
// (-0 pour une composante nulle), glm 1.0 (vcpkg, Windows et macOS) 0 - v (+0) ; le signe du zéro changeait le repère ci-dessous et
// donc les octets de la cuisson (G1013). Contrôlé par tools/check_deterministic_math.py.
inline glm::vec3 negated(const glm::vec3 &v) noexcept { return {-v.x, -v.y, -v.z}; }

// Repère orthonormé autour d'une normale unitaire (Duff et al., « Building an Orthonormal Basis, Revisited », 2017) : sans
// branche sur un seuil arbitraire, seulement des opérations exactes. Le signe vient d'une comparaison, pas de copysign : -0 et +0
// donnent le même repère (G1013).
inline void orthonormalBasis(const glm::vec3 &n, glm::vec3 &t, glm::vec3 &b) noexcept
{
    const float sign = n.z < 0.0f ? -1.0f : 1.0f;
    const float a = -1.0f / (sign + n.z);
    const float c = n.x * n.y * a;
    t = glm::vec3(1.0f + sign * n.x * n.x * a, sign * c, -sign * n.x);
    b = glm::vec3(c, sign + n.y * n.y * a, -n.y);
}

// Carré [0, 1)² -> disque unité, à aire égale (Shirley et Chiu, « concentric mapping ») : l'angle reste dans [-π/4, π/4] avant une
// permutation des axes, donc sinSmall / cosSmall suffisent.
inline glm::vec2 concentricDisk(float u, float v) noexcept
{
    const float a = 2.0f * u - 1.0f;
    const float b = 2.0f * v - 1.0f;
    if (a == 0.0f && b == 0.0f)
    {
        return glm::vec2(0.0f);
    }
    if (std::abs(a) > std::abs(b))
    {
        const float phi = kQuarterPi * (b / a);
        return glm::vec2(a * cosSmall(phi), a * sinSmall(phi));
    }
    const float phi = kQuarterPi * (a / b);
    return glm::vec2(b * sinSmall(phi), b * cosSmall(phi));
}

// Direction de l'hémisphère de `n` (unitaire) tirée selon cos θ / π (Malley : disque concentrique relevé par sqrt).
inline glm::vec3 cosineHemisphere(const glm::vec3 &n, const glm::vec3 &t, const glm::vec3 &b, float u, float v) noexcept
{
    const glm::vec2 d = concentricDisk(u, v);
    const float z = std::sqrt(std::max(0.0f, 1.0f - d.x * d.x - d.y * d.y));
    return t * d.x + b * d.y + n * z;
}

// Échantillon `index` sur `count` de [0, 1)² : grille de m × m cases tirées une fois chacune (m = ⌊√count⌋, « jittered »), puis
// tirages libres pour le reste ; `jitter` : deux nombres de [0, 1) (lightmapRandom).
inline glm::vec2 stratifiedSample(std::uint32_t index, std::uint32_t count, const glm::vec2 &jitter) noexcept
{
    std::uint32_t m = 1;
    while ((m + 1u) * (m + 1u) <= count)
    {
        ++m;
    }
    if (index < m * m)
    {
        const float inv = 1.0f / static_cast<float>(m);
        const glm::vec2 cell(static_cast<float>(index % m), static_cast<float>(index / m));
        // Bornée sous 1 : (m - 1 + j) / m peut s'arrondir à 1.
        return glm::min((cell + jitter) * inv, glm::vec2(0x1.fffffep-1f));
    }
    return jitter;
}

// Décalage de l'origine d'un rayon contre l'acné (Wächter et Binder, « A Fast and Robust Method for Avoiding Self-Intersection »,
// Ray Tracing Gems, ch. 6) : quelques ulps le long de la normale (entiers sur la représentation du float), un pas fixe près de
// l'origine du monde. Indépendant de l'échelle de la scène, exact.
inline glm::vec3 offsetOrigin(const glm::vec3 &p, const glm::vec3 &n) noexcept
{
    constexpr float kOrigin = 1.0f / 32.0f;
    constexpr float kFloatScale = 1.0f / 65536.0f;
    constexpr float kIntScale = 256.0f;
    glm::vec3 out;
    for (int axis = 0; axis < 3; ++axis)
    {
        const auto ulps = static_cast<std::int32_t>(kIntScale * n[axis]);
        const auto bits = std::bit_cast<std::int32_t>(p[axis]);
        const float moved = std::bit_cast<float>(bits + (p[axis] < 0.0f ? -ulps : ulps));
        out[axis] = std::abs(p[axis]) < kOrigin ? p[axis] + kFloatScale * n[axis] : moved;
    }
    return out;
}

// PCG hash (Jarzynski et Olano, « Hash Functions for GPU Rendering », JCGT 2020) : entiers de 32 bits, même code en GLSL.
inline std::uint32_t pcgHash(std::uint32_t input) noexcept
{
    const std::uint32_t state = input * 747796405u + 2891336453u;
    const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// Nombre de [0, 1) haché sur (graine, point, rebond, échantillon, dimension) : voir `lightmapRandom` (lightmap_tracer.hpp).
inline float hashedRandom(std::uint64_t seed, std::uint32_t point, std::uint32_t bounce, std::uint32_t sample,
                          std::uint32_t dimension) noexcept
{
    std::uint32_t h = pcgHash(dimension);
    h = pcgHash(h ^ sample);
    h = pcgHash(h ^ bounce);
    h = pcgHash(h ^ point);
    h = pcgHash(h ^ static_cast<std::uint32_t>(seed));
    h = pcgHash(h ^ static_cast<std::uint32_t>(seed >> 32u));
    return static_cast<float>(h >> 8u) * 0x1.0p-24f;
}

} // namespace orosmo::renderer::lightmap_detail
