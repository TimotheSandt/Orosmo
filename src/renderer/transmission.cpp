#include "orosmo/renderer/transmission.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace orosmo::renderer
{

float transmissionRoughness(float roughness, float ior) noexcept { return roughness * std::clamp(ior * 2.0f - 2.0f, 0.0f, 1.0f); }

float transmissionLod(float roughness, float ior, float width) noexcept
{
    return std::log2(std::max(width, 1.0f)) * transmissionRoughness(roughness, ior);
}

glm::vec3 transmissionRay(const glm::vec3 &n, const glm::vec3 &v, float thickness, float ior, const glm::vec3 &modelScale) noexcept
{
    glm::vec3 refracted = glm::refract(-v, glm::normalize(n), 1.0f / std::max(ior, 1.0f));
    if (!(glm::dot(refracted, refracted) > 0.0f)) // aussi NaN (normale nulle après interpolation)
    {
        refracted = -v;
    }
    return glm::normalize(refracted) * thickness * modelScale;
}

glm::vec2 transmissionUv(const glm::vec4 &clip) noexcept
{
    const glm::vec2 ndc = glm::vec2(clip) / std::max(clip.w, 1e-6f);
    return {0.5f + 0.5f * ndc.x, 0.5f - 0.5f * ndc.y};
}

glm::vec3 volumeAttenuation(const glm::vec3 &radiance, float distance, const glm::vec3 &attenuationColor,
                            float attenuationDistance) noexcept
{
    if (attenuationDistance <= 0.0f)
    {
        return radiance;
    }
    const float e = distance / attenuationDistance;
    const glm::vec3 c = glm::max(attenuationColor, glm::vec3(0.0f));
    return glm::vec3(std::pow(c.x, e), std::pow(c.y, e), std::pow(c.z, e)) * radiance;
}

glm::vec3 transmissionEnvBrdf(const glm::vec3 &f0, float roughness, float nDotV) noexcept
{
    const glm::vec4 c0(-1.0f, -0.0275f, -0.572f, 0.022f);
    const glm::vec4 c1(1.0f, 0.0425f, 1.04f, -0.04f);
    const glm::vec4 r = roughness * c0 + c1;
    const float a004 = std::min(r.x * r.x, std::exp2(-9.28f * nDotV)) * r.x + r.y;
    const glm::vec2 ab = glm::vec2(-1.04f, 1.04f) * a004 + glm::vec2(r.z, r.w);
    return f0 * ab.x + ab.y;
}

rhi::Rect transmissionReadRect(const Aabb &box, float reach, const glm::mat4 &viewProjection, rhi::Extent2D size,
                               std::int32_t margin) noexcept
{
    const rhi::Rect whole{0, 0, size.width, size.height};
    if (!box.valid() || size.width == 0 || size.height == 0)
    {
        return whole;
    }
    const glm::vec3 low = box.min - glm::vec3(std::max(reach, 0.0f));
    const glm::vec3 high = box.max + glm::vec3(std::max(reach, 0.0f));
    glm::vec2 first(std::numeric_limits<float>::max());
    glm::vec2 last(std::numeric_limits<float>::lowest());
    for (int corner = 0; corner < 8; ++corner)
    {
        const glm::vec3 p((corner & 1) != 0 ? high.x : low.x, (corner & 2) != 0 ? high.y : low.y, (corner & 4) != 0 ? high.z : low.z);
        const glm::vec4 clip = viewProjection * glm::vec4(p, 1.0f);
        if (!(clip.w > 1e-3f)) // derrière l'œil ou dessus ; NaN compris
        {
            return whole;
        }
        const glm::vec2 texel = transmissionUv(clip) * glm::vec2(static_cast<float>(size.width), static_cast<float>(size.height));
        first = glm::min(first, texel);
        last = glm::max(last, texel);
    }
    // Bornes ramenées dans l'image AVANT la conversion en entier (une projection peut dépasser les entiers).
    const auto interval = [margin](float from, float to, std::uint32_t extent) -> std::pair<std::int32_t, std::uint32_t>
    {
        const float end = static_cast<float>(extent);
        const auto a = static_cast<std::int32_t>(std::floor(std::clamp(from - static_cast<float>(margin), 0.0f, end - 1.0f)));
        const auto b = static_cast<std::int32_t>(std::ceil(std::clamp(to + static_cast<float>(margin), static_cast<float>(a) + 1.0f, end)));
        return {a, static_cast<std::uint32_t>(b - a)};
    };
    const auto [x, width] = interval(first.x, last.x, size.width);
    const auto [y, height] = interval(first.y, last.y, size.height);
    return {x, y, width, height};
}

rhi::Rect rectUnion(const rhi::Rect &a, const rhi::Rect &b) noexcept
{
    if (a.width == 0 || a.height == 0)
    {
        return b;
    }
    if (b.width == 0 || b.height == 0)
    {
        return a;
    }
    const std::int32_t x = std::min(a.x, b.x);
    const std::int32_t y = std::min(a.y, b.y);
    const std::int32_t right = std::max(a.x + static_cast<std::int32_t>(a.width), b.x + static_cast<std::int32_t>(b.width));
    const std::int32_t bottom = std::max(a.y + static_cast<std::int32_t>(a.height), b.y + static_cast<std::int32_t>(b.height));
    return {x, y, static_cast<std::uint32_t>(right - x), static_cast<std::uint32_t>(bottom - y)};
}

} // namespace orosmo::renderer
