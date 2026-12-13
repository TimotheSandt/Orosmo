#include "orosmo/renderer/oit.hpp"

#include <algorithm>
#include <cmath>

namespace orosmo::renderer
{

OitPasses oitPassesFor(const rhi::Capabilities &capabilities, OitPasses requested) noexcept
{
    if (requested == OitPasses::kTwoPasses || !capabilities.independentBlend)
    {
        return OitPasses::kTwoPasses;
    }
    return OitPasses::kSinglePass;
}

float oitWeight(float viewDepth, float alpha) noexcept
{
    const float z = std::abs(viewDepth);
    const float a = z / 5.0f;
    const float b = z / 200.0f;
    const float b3 = b * b * b;
    return alpha * std::clamp(10.0f / (1e-5f + a * a + b3 * b3), 1e-2f, 3e3f);
}

glm::vec3 oitComposite(std::span<const OitLayer> layers, const glm::vec3 &background) noexcept
{
    glm::vec4 accumulation(0.0f);
    float revealage = 1.0f;
    for (const OitLayer &layer : layers)
    {
        const float w = oitWeight(layer.viewDepth, layer.alpha);
        accumulation += glm::vec4(layer.color * layer.alpha, layer.alpha) * w;
        revealage *= 1.0f - layer.alpha;
    }
    if (revealage >= 1.0f)
    {
        return background;
    }
    const glm::vec3 average = glm::vec3(accumulation) / std::max(accumulation.a, 1e-5f);
    const float coverage = 1.0f - revealage;
    return average * coverage + background * (1.0f - coverage);
}

std::string_view transparencyModeName(TransparencyMode mode) noexcept
{
    return mode == TransparencyMode::kWeightedBlended ? "weighted_blended" : "sorted";
}

core::Result<TransparencyMode> transparencyModeFromName(std::string_view name)
{
    for (const TransparencyMode mode : {TransparencyMode::kSorted, TransparencyMode::kWeightedBlended})
    {
        if (transparencyModeName(mode) == name)
        {
            return mode;
        }
    }
    return core::makeError(core::ErrorCode::kInvalidArgument, "unknown transparency mode (expected sorted or weighted_blended)");
}

} // namespace orosmo::renderer
