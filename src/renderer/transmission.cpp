#include "orosmo/renderer/transmission.hpp"

#include <algorithm>
#include <cmath>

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

} // namespace orosmo::renderer
