// REN-43 (M10 L5) : lumières des objets lumineux. Voir include/orosmo/renderer/glow_light.hpp.
#include "orosmo/renderer/glow_light.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/forward_plus.hpp"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace orosmo::renderer
{

namespace
{

glm::vec3 cleanEmission(const glm::vec3 &emission) noexcept
{
    glm::vec3 out(0.0f);
    for (int i = 0; i < 3; ++i)
    {
        out[i] = std::isfinite(emission[i]) && emission[i] > 0.0f ? emission[i] : 0.0f;
    }
    return out;
}

float peakOf(const glm::vec3 &emission) noexcept { return std::max({emission.x, emission.y, emission.z}); }

float finiteOrZero(float value) noexcept { return std::isfinite(value) && value > 0.0f ? value : 0.0f; }

// Repère monde de la boîte : centre, demi-axes (images des demi-tailles locales) et normales unitaires des plans perpendiculaires
// à chaque axe local (inverse transposée : justes sous une échelle non uniforme).
struct Frame
{
    glm::vec3 center{0.0f};
    std::array<glm::vec3, 3> axis{};
    std::array<glm::vec3, 3> normal{};
    std::array<float, 3> length{}; // |axis[i]|
    std::array<float, 3> local{};  // demi-tailles locales
    float offset = 0.0f;           // distance de la lumière à la surface (kGlowLightOffset × (1 + plus grande demi-longueur))
    bool valid = false;
};

Frame frameOf(const GlowSource &source) noexcept
{
    Frame f;
    if (!source.bounds.valid())
    {
        return f;
    }
    const glm::mat3 linear(source.transform);
    const glm::vec3 half = source.bounds.extents();
    f.center = glm::vec3(source.transform * glm::vec4(source.bounds.center(), 1.0f));
    const float det = glm::determinant(linear);
    const bool invertible = std::isfinite(det) && std::abs(det) > 1e-20f;
    const glm::mat3 normals = invertible ? glm::inverse(glm::transpose(linear)) : linear;
    float longest = 0.0f;
    for (int i = 0; i < 3; ++i)
    {
        const auto k = static_cast<std::size_t>(i);
        f.local[k] = finiteOrZero(half[i]);
        f.axis[k] = linear[i] * f.local[k];
        f.length[k] = finiteOrZero(glm::length(f.axis[k]));
        const float n = glm::length(normals[i]);
        glm::vec3 unit(0.0f);
        unit[i] = 1.0f;
        f.normal[k] = n > 1e-20f && std::isfinite(n) ? normals[i] / n : unit;
        longest = std::max(longest, f.length[k]);
    }
    f.offset = kGlowLightOffset * (1.0f + longest);
    f.valid = std::isfinite(f.center.x) && std::isfinite(f.center.y) && std::isfinite(f.center.z);
    return f;
}

// Aire d'un ellipsoïde de demi-axes a, b, c (formule de Knud Thomsen, à 1,1 % près ; exacte pour une sphère).
float ellipsoidArea(float a, float b, float c) noexcept
{
    constexpr double p = 1.6075;
    const double ap = std::pow(static_cast<double>(a), p);
    const double bp = std::pow(static_cast<double>(b), p);
    const double cp = std::pow(static_cast<double>(c), p);
    return static_cast<float>(4.0 * glm::pi<double>() * std::pow((ap * bp + ap * cp + bp * cp) / 3.0, 1.0 / p));
}

// Rapport d'aire d'une transformation linéaire, pour une forme quelconque : |det|^(2/3) (exact sous une échelle uniforme).
float areaScale(const glm::mat4 &transform) noexcept
{
    const float det = std::abs(glm::determinant(glm::mat3(transform)));
    return std::isfinite(det) ? std::cbrt(det * det) : 0.0f;
}

// Axe local le plus mince d'une boîte plate (kAuto), ou -1 si elle ne l'est pas.
int flatAxis(const Frame &f) noexcept
{
    const float largest = std::max({f.local[0], f.local[1], f.local[2]});
    if (!(largest > 0.0f))
    {
        return -1;
    }
    const auto thinnest = static_cast<int>(std::min_element(f.local.begin(), f.local.end()) - f.local.begin());
    return f.local[static_cast<std::size_t>(thinnest)] <= 1e-3f * largest ? thinnest : -1;
}

// Aire d'une face perpendiculaire à l'axe `k` (rectangle de demi-axes u, v).
float faceArea(const Frame &f, int k) noexcept
{
    const auto u = static_cast<std::size_t>((k + 1) % 3);
    const auto v = static_cast<std::size_t>((k + 2) % 3);
    return 4.0f * f.length[u] * f.length[v];
}

float diskRadius(const Frame &f) noexcept { return std::sqrt(f.length[0] * f.length[2]); } // ellipse : même aire

// Portée d'une surface lumineuse (depuis la surface) : là où son apport lointain, peak × aire / (π d²) au plus (× 1,5 comme
// `lightRange`), tombe à kLightCutoff.
float surfaceRange(float peak, float area) noexcept
{
    const float range = std::sqrt(1.5f * peak * area / (glm::pi<float>() * kLightCutoff));
    return std::isfinite(range) ? std::clamp(range, 1e-3f, kLightMaxRange) : kLightMaxRange;
}

// Rectangle à une face, centré sur la face perpendiculaire à l'axe `k` du côté `side` (±1), posé à `offset` devant elle.
Light faceLight(const Frame &f, int k, float side, const glm::vec3 &emission)
{
    const auto kk = static_cast<std::size_t>(k);
    const auto u = static_cast<std::size_t>((k + 1) % 3);
    const auto v = static_cast<std::size_t>((k + 2) % 3);
    const float peak = peakOf(emission);
    const glm::vec3 normal = f.normal[kk] * side;
    const glm::vec3 width = f.length[u] > 0.0f ? f.axis[u] / f.length[u] : glm::vec3(1.0f, 0.0f, 0.0f);
    return rectLight({.position = f.center + f.axis[kk] * side + normal * f.offset,
                      .direction = normal,
                      .widthAxis = width,
                      .width = 2.0f * f.length[u],
                      .height = 2.0f * f.length[v],
                      .color = emission / peak,
                      .intensity = peak,
                      .range = surfaceRange(peak, faceArea(f, k)),
                      .twoSided = false});
}

Light diskFace(const Frame &f, float side, const glm::vec3 &emission)
{
    const float peak = peakOf(emission);
    const float radius = diskRadius(f);
    const glm::vec3 normal = f.normal[1] * side;
    return diskLight({.position = f.center + f.axis[1] * side + normal * f.offset,
                      .direction = normal,
                      .radius = radius,
                      .color = emission / peak,
                      .intensity = peak,
                      .range = surfaceRange(peak, glm::pi<float>() * radius * radius),
                      .twoSided = false});
}

glm::vec3 centerOf(const GlowSource &source, const Frame &f) noexcept
{
    return source.shape == GlowShape::kPoint ? glm::vec3(source.transform[3]) : f.center;
}

} // namespace

Light glowPointLight(const glm::vec3 &center, float area, const glm::vec3 &emission)
{
    const glm::vec3 e = cleanEmission(emission);
    const float peak = peakOf(e);
    const float radius = std::sqrt(finiteOrZero(area) / (4.0f * glm::pi<float>()));
    if (!(peak > 0.0f) || !(radius > 0.0f))
    {
        return pointLight(center, glm::vec3(0.0f), 0.0f, 0.0f, 0.0f);
    }
    // peak / ε² / (1 + d² / (ε r)²) -> peak r² / d² loin de la sphère ; peak / (1 + ε²) à sa surface.
    const float soft = kGlowPointSoftening * radius;
    return pointLight(center, e / peak, peak / (kGlowPointSoftening * kGlowPointSoftening), 1.0f / (soft * soft), 0.0f);
}

float glowArea(const GlowSource &source) noexcept
{
    if (source.shape == GlowShape::kPoint)
    {
        return finiteOrZero(source.area);
    }
    const Frame f = frameOf(source);
    if (!f.valid)
    {
        return 0.0f;
    }
    const float sides = source.twoSided ? 2.0f : 1.0f;
    float area = 0.0f;
    switch (source.shape)
    {
        case GlowShape::kPlane:
            area = faceArea(f, 1) * sides;
            break;
        case GlowShape::kDisk:
            area = glm::pi<float>() * diskRadius(f) * diskRadius(f) * sides;
            break;
        case GlowShape::kBox:
            area = 2.0f * (faceArea(f, 0) + faceArea(f, 1) + faceArea(f, 2));
            break;
        case GlowShape::kSphere:
            area = ellipsoidArea(f.length[0], f.length[1], f.length[2]);
            break;
        case GlowShape::kAuto:
            if (const int flat = flatAxis(f); flat >= 0)
            {
                area = 2.0f * faceArea(f, flat); // deux faces : on ne sait pas laquelle est devant
            }
            else
            {
                area = source.area > 0.0f ? finiteOrZero(source.area) * areaScale(source.transform)
                                          : 2.0f * (faceArea(f, 0) + faceArea(f, 1) + faceArea(f, 2));
            }
            break;
        case GlowShape::kPoint:
            break;
    }
    return finiteOrZero(area);
}

float glowPower(const GlowSource &source) noexcept { return finiteOrZero(peakOf(cleanEmission(source.emission)) * glowArea(source)); }

std::uint32_t glowLightCount(const GlowSource &source) noexcept
{
    if (!(peakOf(cleanEmission(source.emission)) > 0.0f) || !(glowArea(source) > 0.0f))
    {
        return 0;
    }
    const std::uint32_t sides = source.twoSided ? 2u : 1u;
    switch (source.shape)
    {
        case GlowShape::kPlane:
        case GlowShape::kDisk:
            return sides;
        case GlowShape::kBox:
        {
            const Frame f = frameOf(source);
            std::uint32_t faces = 0;
            for (int k = 0; k < 3; ++k)
            {
                faces += faceArea(f, k) > 0.0f ? 2u : 0u;
            }
            return faces;
        }
        case GlowShape::kAuto:
            return flatAxis(frameOf(source)) >= 0 ? 2u : 1u;
        case GlowShape::kSphere:
        case GlowShape::kPoint:
            return 1;
    }
    return 0;
}

std::uint32_t appendGlowLights(const GlowSource &source, bool full, std::vector<Light> &out)
{
    const std::uint32_t count = glowLightCount(source);
    if (count == 0)
    {
        return 0;
    }
    const glm::vec3 emission = cleanEmission(source.emission);
    const Frame f = source.shape == GlowShape::kPoint ? Frame{} : frameOf(source);
    if (!full || count == 1)
    {
        if (source.shape == GlowShape::kPlane && !source.twoSided && full)
        {
            out.push_back(faceLight(f, 1, 1.0f, emission));
            return 1;
        }
        if (source.shape == GlowShape::kDisk && !source.twoSided && full)
        {
            out.push_back(diskFace(f, 1.0f, emission));
            return 1;
        }
        out.push_back(glowPointLight(centerOf(source, f), glowArea(source), emission));
        return 1;
    }
    const std::size_t before = out.size();
    switch (source.shape)
    {
        case GlowShape::kPlane:
            out.push_back(faceLight(f, 1, 1.0f, emission));
            out.push_back(faceLight(f, 1, -1.0f, emission));
            break;
        case GlowShape::kDisk:
            out.push_back(diskFace(f, 1.0f, emission));
            out.push_back(diskFace(f, -1.0f, emission));
            break;
        case GlowShape::kBox:
            for (int k = 0; k < 3; ++k)
            {
                if (faceArea(f, k) > 0.0f)
                {
                    out.push_back(faceLight(f, k, 1.0f, emission));
                    out.push_back(faceLight(f, k, -1.0f, emission));
                }
            }
            break;
        case GlowShape::kAuto:
        {
            const int flat = flatAxis(f);
            out.push_back(faceLight(f, flat, 1.0f, emission));
            out.push_back(faceLight(f, flat, -1.0f, emission));
            break;
        }
        case GlowShape::kSphere:
        case GlowShape::kPoint:
            break; // une lumière : traité plus haut
    }
    return static_cast<std::uint32_t>(out.size() - before);
}

GlowLightStats glowLights(std::span<const GlowSource> sources, std::uint32_t budget, std::vector<Light> &out)
{
    GlowLightStats stats;
    std::vector<std::uint32_t> order;
    std::vector<float> power(sources.size(), 0.0f);
    std::vector<std::uint32_t> counts(sources.size(), 0);
    for (std::size_t i = 0; i < sources.size(); ++i)
    {
        counts[i] = glowLightCount(sources[i]);
        if (counts[i] > 0)
        {
            power[i] = glowPower(sources[i]);
            order.push_back(static_cast<std::uint32_t>(i));
        }
    }
    stats.sources = static_cast<std::uint32_t>(order.size());
    std::stable_sort(order.begin(), order.end(), [&power](std::uint32_t a, std::uint32_t b) { return power[a] > power[b]; });
    // Une lumière par source d'abord (dans le budget) ; ce qui reste donne la forme complète, aux plus puissantes d'abord.
    const std::uint32_t slots = std::min(stats.sources, budget);
    std::uint32_t extra = budget - slots;
    for (std::size_t rank = 0; rank < order.size(); ++rank)
    {
        const std::uint32_t i = order[rank];
        if (rank >= slots)
        {
            ++stats.dropped;
            continue;
        }
        const std::uint32_t more = counts[i] - 1;
        const bool full = more <= extra;
        if (full)
        {
            extra -= more;
        }
        else
        {
            ++stats.reduced;
        }
        stats.lights += appendGlowLights(sources[i], full, out);
    }
    return stats;
}

} // namespace orosmo::renderer
