// M10 bis L12 (REN-15) : cascades de sondes qui suivent la caméra par défilement (voir gi_cascade.hpp).
#include "orosmo/renderer/gi_cascade.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace orosmo::renderer
{

namespace
{
int positiveMod(int value, int n) noexcept
{
    const int r = value % n;
    return r < 0 ? r + n : r;
}

glm::ivec3 positiveMod(const glm::ivec3 &value, int n) noexcept
{
    return {positiveMod(value.x, n), positiveMod(value.y, n), positiveMod(value.z, n)};
}
} // namespace

core::Result<> validateCascades(const GiCascadeSettings &settings)
{
    const auto bad = [](const char *what) { return core::makeError(core::ErrorCode::kInvalidArgument, std::string("GI cascades: ") + what); };
    if (settings.count > kMaxGiCascades)
    {
        return bad("at most kMaxGiCascades (4) cascades");
    }
    if (!std::isfinite(settings.spacing) || !(settings.spacing > 0.0f) || !std::isfinite(settings.scale) || !(settings.scale > 1.0f))
    {
        return bad("the spacing must be finite and > 0, the scale finite and > 1");
    }
    if (settings.probesPerAxis < kMinCascadeProbesPerAxis || settings.probesPerAxis > kMaxCascadeProbesPerAxis)
    {
        return bad("probesPerAxis must be in [kMinCascadeProbesPerAxis (4), kMaxCascadeProbesPerAxis (16)]");
    }
    // Espacement de chaque niveau (spacing × scale^k, calculé comme GiFeature) et taille de sa boîte : finis en simple précision.
    float spacing = settings.spacing;
    for (std::uint32_t k = 0; k < settings.count; ++k)
    {
        if (!std::isfinite(spacing) || !std::isfinite(spacing * static_cast<float>(settings.probesPerAxis)))
        {
            return bad("spacing × scale^(count − 1) × probesPerAxis must stay finite (lower the spacing, the scale or the count)");
        }
        spacing *= settings.scale;
    }
    return {};
}

// Grille vide (GiCascadeGrid{}) : aucun décalage (pas de modulo par zéro).
glm::ivec3 GiCascadeGrid::scroll() const noexcept
{
    return counts_ == 0 ? glm::ivec3(0) : positiveMod(origin_, static_cast<int>(counts_));
}

glm::ivec3 GiCascadeGrid::originFor(const glm::dvec3 &camera) const noexcept
{
    // Caméra dans la cellule [n/2 − 1, n/2) de la boîte : au milieu à une demi-cellule près (n pair). Bornée : au-delà de ±2^30
    // cellules (une cascade de 1 m à un million de km), la cascade ne suit plus.
    const glm::dvec3 cell = glm::floor(camera / static_cast<double>(spacing_));
    constexpr double kLimit = 1073741824.0;
    const glm::dvec3 clamped = glm::clamp(cell, glm::dvec3(-kLimit), glm::dvec3(kLimit));
    return glm::ivec3(clamped) - glm::ivec3(static_cast<int>(counts_ / 2) - 1);
}

bool GiCascadeGrid::recenter(const glm::dvec3 &camera, std::vector<std::uint32_t> &entered)
{
    entered.clear();
    if (counts_ == 0)
    {
        return false;
    }
    const glm::ivec3 target = originFor(camera);
    if (placed_ && target == origin_)
    {
        return false;
    }
    const auto n = static_cast<int>(counts_);
    // Écart en 64 bits : de −2^30 à +2^30 cellules, il atteint 2^31 et déborderait en int. Ramené en ivec3 seulement sans saut
    // (|écart| < n alors).
    const auto far = [&](int axis) { return std::abs(std::int64_t{target[axis]} - std::int64_t{origin_[axis]}) >= n; };
    const bool jump = !placed_ || far(0) || far(1) || far(2);
    const glm::ivec3 delta = jump ? glm::ivec3(0) : target - origin_;
    origin_ = target;
    placed_ = true;
    if (jump)
    {
        entered.resize(probeCount());
        for (std::uint32_t i = 0; i < entered.size(); ++i)
        {
            entered[i] = i;
        }
        return true;
    }
    // Une sonde logique c (nouveau placement) était déjà là si c + delta tombe dans l'ancienne boîte.
    for (int z = 0; z < n; ++z)
    {
        for (int y = 0; y < n; ++y)
        {
            for (int x = 0; x < n; ++x)
            {
                const glm::ivec3 before = glm::ivec3(x, y, z) + delta;
                const bool kept = before.x >= 0 && before.x < n && before.y >= 0 && before.y < n && before.z >= 0 && before.z < n;
                if (!kept)
                {
                    entered.push_back(storageIndex({x, y, z}));
                }
            }
        }
    }
    std::ranges::sort(entered);
    return true;
}

std::uint32_t GiCascadeGrid::storageIndex(const glm::ivec3 &logical) const noexcept
{
    const auto n = static_cast<int>(counts_);
    const glm::ivec3 s = positiveMod(origin_ + logical, n);
    return static_cast<std::uint32_t>(s.x + n * (s.y + n * s.z));
}

glm::ivec3 GiCascadeGrid::logicalCoords(std::uint32_t storage) const noexcept
{
    const auto n = static_cast<int>(counts_);
    const auto i = static_cast<int>(storage);
    const glm::ivec3 s(i % n, (i / n) % n, i / (n * n));
    return positiveMod(s - scroll(), n);
}

glm::dvec3 GiCascadeGrid::probePosition(std::uint32_t storage) const noexcept
{
    return glm::dvec3(origin_ + logicalCoords(storage)) * static_cast<double>(spacing_);
}

} // namespace orosmo::renderer
