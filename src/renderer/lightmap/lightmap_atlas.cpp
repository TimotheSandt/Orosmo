// M10 L7c-2 : atlas des lightmaps, taille des rectangles et packing skyline (voir lightmap_atlas.hpp).
#include "orosmo/renderer/lightmap_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

bool finite(const glm::vec3 &v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Ligne d'horizon (skyline) d'une page : segments [x, x + width) dont le haut est à `y`, triés par x, contigus de 0 à `extent`.
struct Segment
{
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
};

class Skyline
{
  public:
    explicit Skyline(std::uint32_t extent) : extent_(extent), segments_{{0, 0, extent}} {}

    // Place un carré de côté `side` en bas à gauche (sommet le plus bas, puis x le plus petit) ; faux s'il ne tient pas.
    bool place(std::uint32_t side, std::uint32_t &outX, std::uint32_t &outY)
    {
        std::size_t best = segments_.size();
        std::uint32_t bestY = 0;
        for (std::size_t i = 0; i < segments_.size(); ++i)
        {
            const std::uint32_t x = segments_[i].x;
            if (x + side > extent_)
                break; // segments triés par x : les suivants ne tiennent pas non plus
            std::uint32_t y = 0;
            std::uint32_t remaining = side;
            for (std::size_t j = i; remaining > 0; ++j)
            {
                y = std::max(y, segments_[j].y);
                remaining -= std::min(remaining, segments_[j].width);
            }
            if (y + side > extent_)
                continue;
            if (best == segments_.size() || y < bestY)
            {
                best = i;
                bestY = y;
            }
        }
        if (best == segments_.size())
            return false;
        outX = segments_[best].x;
        outY = bestY;
        insert(best, outX, bestY + side, side);
        return true;
    }

  private:
    void insert(std::size_t index, std::uint32_t x, std::uint32_t top, std::uint32_t width)
    {
        segments_.insert(segments_.begin() + static_cast<std::ptrdiff_t>(index), Segment{x, top, width});
        const std::uint32_t end = x + width;
        std::size_t next = index + 1;
        while (next < segments_.size() && segments_[next].x < end)
        {
            Segment &s = segments_[next];
            const std::uint32_t covered = end - s.x;
            if (covered >= s.width)
            {
                segments_.erase(segments_.begin() + static_cast<std::ptrdiff_t>(next));
                continue;
            }
            s.x += covered;
            s.width -= covered;
            break;
        }
        // Fusion des voisins de même hauteur.
        for (std::size_t i = 0; i + 1 < segments_.size();)
        {
            if (segments_[i].y == segments_[i + 1].y)
            {
                segments_[i].width += segments_[i + 1].width;
                segments_.erase(segments_.begin() + static_cast<std::ptrdiff_t>(i + 1));
            }
            else
                ++i;
        }
    }

    std::uint32_t extent_;
    std::vector<Segment> segments_;
};

std::uint32_t nextPowerOfTwo(std::uint32_t value) noexcept
{
    std::uint32_t p = 1;
    while (p < value && p < 0x80000000u)
        p <<= 1;
    return p;
}

} // namespace

core::Result<> LightmapAtlasSettings::validate() const
{
    if (!std::isfinite(texelsPerUnit) || texelsPerUnit <= 0.0f || texelsPerUnit > 1000.0f)
        return makeError(ErrorCode::kInvalidArgument, "LightmapAtlasSettings: texelsPerUnit must be finite, in (0, 1000]");
    if (maxAtlasSize < 16 || maxAtlasSize > 16384)
        return makeError(ErrorCode::kInvalidArgument, "LightmapAtlasSettings: maxAtlasSize must be in [16, 16384]");
    if (padding > 64)
        return makeError(ErrorCode::kInvalidArgument, "LightmapAtlasSettings: padding must be at most 64");
    return {};
}

core::Result<LightmapInstanceArea> measureLightmapInstance(const LightmapAtlasInstance &instance)
{
    const auto fail = [](const std::string &why) { return makeError(ErrorCode::kInvalidArgument, "lightmap instance: " + why); };
    if (instance.indices.empty() || instance.indices.size() % 3 != 0)
        return fail("needs whole triangles (" + std::to_string(instance.indices.size()) + " indices)");
    if (instance.lightmapUvs.size() != instance.positions.size())
        return fail("needs one UV2 per vertex (" + std::to_string(instance.lightmapUvs.size()) + " for " +
                    std::to_string(instance.positions.size()) + " vertices)");
    if (!instance.normals.empty() && instance.normals.size() != instance.positions.size())
        return fail("needs one normal per vertex, or none");
    if (!std::isfinite(instance.lightmapScale) || instance.lightmapScale <= 0.0f)
        return fail("lightmapScale must be finite and > 0");
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(instance.transform[c][r]))
                return fail("transform is not finite");
    for (std::size_t i = 0; i < instance.positions.size(); ++i)
    {
        const glm::vec2 &uv = instance.lightmapUvs[i];
        if (!finite(instance.positions[i]) || (!instance.normals.empty() && !finite(instance.normals[i])))
            return fail("vertex " + std::to_string(i) + " is not finite");
        if (!(uv.x >= 0.0f && uv.x <= 1.0f && uv.y >= 0.0f && uv.y <= 1.0f))
            return fail("UV2 of vertex " + std::to_string(i) + " is outside [0, 1]²");
    }
    for (const std::uint32_t index : instance.indices)
        if (index >= instance.positions.size())
            return fail("index " + std::to_string(index) + " is out of range");

    const glm::dmat4 transform(instance.transform);
    LightmapInstanceArea area;
    for (std::size_t t = 0; t < instance.indices.size(); t += 3)
    {
        glm::dvec3 p[3];
        glm::dvec2 q[3];
        for (int k = 0; k < 3; ++k)
        {
            const std::uint32_t v = instance.indices[t + static_cast<std::size_t>(k)];
            p[k] = glm::dvec3(transform * glm::dvec4(glm::dvec3(instance.positions[v]), 1.0));
            q[k] = glm::dvec2(instance.lightmapUvs[v]);
        }
        const glm::dvec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
        area.worldArea += 0.5 * std::sqrt(glm::dot(n, n));
        area.uvArea += 0.5 * std::abs((q[1].x - q[0].x) * (q[2].y - q[0].y) - (q[2].x - q[0].x) * (q[1].y - q[0].y));
    }
    return area;
}

std::uint32_t lightmapRectSize(const LightmapInstanceArea &area, float lightmapScale, std::uint32_t resolution,
                               const LightmapAtlasSettings &settings) noexcept
{
    if (resolution > 0)
        return std::min(resolution, settings.maxAtlasSize);
    const double uvArea = area.uvArea > 0.0 ? area.uvArea : 1.0;
    const double side = static_cast<double>(settings.texelsPerUnit) * static_cast<double>(lightmapScale) *
                        std::sqrt(std::max(area.worldArea, 0.0) / uvArea);
    if (!(side < static_cast<double>(settings.maxAtlasSize)))
        return settings.maxAtlasSize;
    return std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::ceil(side)));
}

core::Result<LightmapAtlas> packLightmapAtlas(std::span<const std::uint32_t> sizes, const LightmapAtlasSettings &settings)
{
    if (auto valid = settings.validate(); !valid)
        return std::unexpected(valid.error());
    for (std::size_t i = 0; i < sizes.size(); ++i)
        if (sizes[i] == 0 || sizes[i] > settings.maxAtlasSize)
            return makeError(ErrorCode::kInvalidArgument, "packLightmapAtlas: size " + std::to_string(sizes[i]) + " of rectangle " +
                                                              std::to_string(i) + " is not in [1, maxAtlasSize]");
    LightmapAtlas atlas;
    atlas.rects.resize(sizes.size());
    if (sizes.empty())
        return atlas;

    // Plus grands d'abord ; à taille égale, l'ordre des indices (tri stable).
    std::vector<std::uint32_t> order(sizes.size());
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return sizes[a] > sizes[b]; });

    // Chaque carré réserve `padding` texels à sa droite et au-dessus ; la page en compte autant de plus (au-delà du bord : rien n'y
    // tombe), si bien que deux carrés sont toujours à `padding` texels l'un de l'autre et tous restent dans la page.
    const std::uint32_t extent = settings.maxAtlasSize + settings.padding;
    std::vector<Skyline> pages;
    for (const std::uint32_t index : order)
    {
        const std::uint32_t side = sizes[index] + settings.padding;
        LightmapAtlasRect &rect = atlas.rects[index];
        rect.size = sizes[index];
        bool placed = false;
        for (std::size_t p = 0; p < pages.size() && !placed; ++p)
        {
            placed = pages[p].place(side, rect.x, rect.y);
            rect.page = static_cast<std::uint32_t>(p);
        }
        if (!placed)
        {
            pages.emplace_back(extent);
            rect.page = static_cast<std::uint32_t>(pages.size() - 1);
            (void)pages.back().place(side, rect.x, rect.y); // une page vide reçoit tout carré <= maxAtlasSize
        }
    }

    std::uint32_t used = 0;
    for (const LightmapAtlasRect &rect : atlas.rects)
        used = std::max({used, rect.x + rect.size, rect.y + rect.size});
    atlas.pageCount = static_cast<std::uint32_t>(pages.size());
    atlas.pageSize = std::min(nextPowerOfTwo(used), settings.maxAtlasSize);
    const float inverse = 1.0f / static_cast<float>(atlas.pageSize);
    for (LightmapAtlasRect &rect : atlas.rects)
    {
        const float scale = static_cast<float>(rect.size) * inverse;
        rect.scaleOffset = glm::vec4(scale, scale, static_cast<float>(rect.x) * inverse, static_cast<float>(rect.y) * inverse);
    }
    return atlas;
}

core::Result<LightmapAtlas> buildLightmapAtlas(std::span<const LightmapAtlasInstance> instances, const LightmapAtlasSettings &settings)
{
    if (auto valid = settings.validate(); !valid)
        return std::unexpected(valid.error());
    std::vector<std::uint32_t> sizes(instances.size());
    std::vector<LightmapInstanceArea> areas(instances.size());
    for (std::size_t i = 0; i < instances.size(); ++i)
    {
        auto area = measureLightmapInstance(instances[i]);
        if (!area)
            return makeError(ErrorCode::kInvalidArgument, "buildLightmapAtlas: instance " + std::to_string(i) + ": " + area.error().message);
        areas[i] = *area;
        sizes[i] = lightmapRectSize(*area, instances[i].lightmapScale, instances[i].resolution, settings);
    }
    auto atlas = packLightmapAtlas(sizes, settings);
    if (!atlas)
        return atlas;
    for (std::size_t i = 0; i < instances.size(); ++i)
    {
        // Densité obtenue : côté × √(aire UV2 / aire monde) texels par mètre.
        if (areas[i].worldArea > 0.0 && areas[i].uvArea > 0.0)
            atlas->rects[i].texelDensity =
                static_cast<float>(static_cast<double>(sizes[i]) * std::sqrt(areas[i].uvArea / areas[i].worldArea));
    }
    return atlas;
}

} // namespace orosmo::renderer
