// M10 L7c-2 : texel G-buffer des lightmaps (rastérisation conservative et sur-échantillonnée en espace UV2) et vue de debug
// « texel density » (voir lightmap_atlas.hpp).
#include "orosmo/renderer/lightmap_atlas.hpp"

#include <orosmo/core/tasks.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

// Contact minimal entre un triangle et un texel pour qu'il compte, en texels (comme tests/assets/chart_raster.hpp).
constexpr double kTouchTolerance = 1e-3;
// Triangle sans aire en UV2 (double de l'aire, en texels²) : il ne couvre rien.
constexpr double kDegenerateArea = 1e-18;
constexpr std::uint32_t kNoTriangle = 0xFFFFFFFFu;

double cross2(const glm::dvec2 &a, const glm::dvec2 &b) noexcept
{
    return a.x * b.y - a.y * b.x;
}

// Point du triangle (a, b, c), sens anti-horaire, le plus proche de p : coordonnées barycentriques (Ericson, « Real-Time Collision
// Detection », 5.1.5).
glm::dvec3 closestBarycentric(const glm::dvec2 &p, const glm::dvec2 &a, const glm::dvec2 &b, const glm::dvec2 &c) noexcept
{
    const glm::dvec2 ab = b - a, ac = c - a, ap = p - a;
    const double d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0)
        return {1.0, 0.0, 0.0};
    const glm::dvec2 bp = p - b;
    const double d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3)
        return {0.0, 1.0, 0.0};
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0)
    {
        const double v = d1 / (d1 - d3);
        return {1.0 - v, v, 0.0};
    }
    const glm::dvec2 cp = p - c;
    const double d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6)
        return {0.0, 0.0, 1.0};
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0)
    {
        const double w = d2 / (d2 - d6);
        return {1.0 - w, 0.0, w};
    }
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
    {
        const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return {0.0, 1.0 - w, w};
    }
    const double denominator = 1.0 / (va + vb + vc);
    const double v = vb * denominator, w = vc * denominator;
    return {1.0 - v - w, v, w};
}

// Le triangle (sens anti-horaire) touche-t-il le texel [x, x + 1] × [y, y + 1] de plus de kTouchTolerance ? Séparation des axes :
// axes du carré (boîte englobante), puis normales des trois arêtes.
bool touches(const glm::dvec2 (&p)[3], const glm::dvec2 &lo, const glm::dvec2 &hi, double x, double y) noexcept
{
    const double eps = kTouchTolerance;
    if (hi.x <= x + eps || lo.x >= x + 1.0 - eps || hi.y <= y + eps || lo.y >= y + 1.0 - eps)
        return false;
    const glm::dvec2 box[4] = {{x, y}, {x + 1.0, y}, {x + 1.0, y + 1.0}, {x, y + 1.0}};
    for (int e = 0; e < 3; ++e)
    {
        const glm::dvec2 a = p[e], b = p[(e + 1) % 3];
        const glm::dvec2 inward{a.y - b.y, b.x - a.x}; // gauche de l'arête : intérieur d'un triangle anti-horaire
        const double length = std::sqrt(glm::dot(inward, inward));
        double best = -std::numeric_limits<double>::infinity();
        for (const glm::dvec2 &q : box)
            best = std::max(best, glm::dot(inward, q - a) / length);
        if (best <= eps)
            return false;
    }
    return true;
}

// État d'un texel du rectangle pendant la rastérisation d'une instance.
struct Candidate
{
    double distance = std::numeric_limits<double>::infinity(); // carré de la distance du point au centre du texel
    std::uint32_t triangle = kNoTriangle;
    glm::dvec3 barycentric{0.0};
    std::uint64_t mask = 0;          // sous-échantillons couverts
    std::uint32_t chart = kNoTriangle; // première chart qui touche le texel
    bool shared = false;
};

std::uint32_t root(std::vector<std::uint32_t> &parent, std::uint32_t i) noexcept
{
    while (parent[i] != i)
        i = parent[i] = parent[parent[i]];
    return i;
}

glm::vec3 unit(const glm::dvec3 &v) noexcept
{
    const double length = std::sqrt(glm::dot(v, v));
    return length > 0.0 ? glm::vec3(v / length) : glm::vec3(0.0f);
}

void rasterizeInstance(const LightmapAtlasInstance &instance, std::uint32_t object, const LightmapAtlasRect &rect,
                       std::uint32_t subsamples, LightmapGBuffer &out, std::uint32_t &shared)
{
    const std::uint32_t size = rect.size;
    std::vector<Candidate> texels(static_cast<std::size_t>(size) * size);

    // Charts : triangles reliés par des sommets partagés (une couture dédouble les sommets), numérotées dans l'ordre de leur premier
    // triangle (L7c-5 : `LightmapGBuffer::charts`).
    std::vector<std::uint32_t> parent(instance.positions.size());
    for (std::uint32_t i = 0; i < parent.size(); ++i)
        parent[i] = i;
    for (std::size_t t = 0; t < instance.indices.size(); t += 3)
    {
        const std::uint32_t a = root(parent, instance.indices[t]);
        parent[root(parent, instance.indices[t + 1])] = a;
        parent[root(parent, instance.indices[t + 2])] = a;
    }
    std::vector<std::uint32_t> chartOfRoot(parent.size(), kNoTriangle);
    std::uint32_t charts = 0;
    for (std::size_t t = 0; t < instance.indices.size(); t += 3)
    {
        std::uint32_t &chart = chartOfRoot[root(parent, instance.indices[t])];
        if (chart == kNoTriangle)
            chart = charts++;
    }

    const double scale = static_cast<double>(size);
    const double step = 1.0 / static_cast<double>(subsamples);
    const auto toTexel = [&](std::uint32_t v) { return glm::dvec2(instance.lightmapUvs[v]) * scale; };
    // `swapped` : sommets 1 et 2 échangés pour le sens anti-horaire ; les barycentriques gardées suivent l'ordre des indices.
    const auto consider = [](Candidate &texel, std::uint32_t triangle, const glm::dvec2 (&p)[3], bool swapped, double x, double y,
                             std::uint32_t chart)
    {
        const glm::dvec2 center{x + 0.5, y + 0.5};
        const glm::dvec3 bary = closestBarycentric(center, p[0], p[1], p[2]);
        const glm::dvec2 point = bary.x * p[0] + bary.y * p[1] + bary.z * p[2];
        const double distance = glm::dot(point - center, point - center);
        if (distance < texel.distance)
        {
            texel.distance = distance;
            texel.triangle = triangle;
            texel.barycentric = swapped ? glm::dvec3(bary.x, bary.z, bary.y) : bary;
        }
        if (texel.chart == kNoTriangle)
            texel.chart = chart;
        else if (texel.chart != chart)
            texel.shared = true;
    };

    for (std::size_t t = 0; t < instance.indices.size(); t += 3)
    {
        const auto triangle = static_cast<std::uint32_t>(t / 3);
        glm::dvec2 p[3] = {toTexel(instance.indices[t]), toTexel(instance.indices[t + 1]), toTexel(instance.indices[t + 2])};
        const double area = cross2(p[1] - p[0], p[2] - p[0]);
        if (std::abs(area) <= kDegenerateArea)
            continue;
        bool swapped = false;
        if (area < 0.0)
        {
            std::swap(p[1], p[2]); // sens anti-horaire pour les tests
            swapped = true;
        }
        const std::uint32_t chart = chartOfRoot[root(parent, instance.indices[t])];
        const glm::dvec2 lo = glm::min(p[0], glm::min(p[1], p[2]));
        const glm::dvec2 hi = glm::max(p[0], glm::max(p[1], p[2]));
        const auto first = [&](double v) { return static_cast<std::uint32_t>(std::max(0.0, std::floor(v))); };
        const std::uint32_t x0 = std::min(first(lo.x), size - 1), x1 = std::min(first(hi.x), size - 1);
        const std::uint32_t y0 = std::min(first(lo.y), size - 1), y1 = std::min(first(hi.y), size - 1);
        bool marked = false;
        for (std::uint32_t y = y0; y <= y1; ++y)
            for (std::uint32_t x = x0; x <= x1; ++x)
            {
                const double fx = static_cast<double>(x), fy = static_cast<double>(y);
                if (!touches(p, lo, hi, fx, fy))
                    continue;
                marked = true;
                Candidate &texel = texels[static_cast<std::size_t>(y) * size + x];
                consider(texel, triangle, p, swapped, fx, fy, chart);
                // Sous-échantillons dans le triangle (arêtes comprises : un masque, pas de double compte entre deux triangles).
                for (std::uint32_t sy = 0; sy < subsamples; ++sy)
                    for (std::uint32_t sx = 0; sx < subsamples; ++sx)
                    {
                        const glm::dvec2 s{fx + (static_cast<double>(sx) + 0.5) * step, fy + (static_cast<double>(sy) + 0.5) * step};
                        if (cross2(p[1] - p[0], s - p[0]) >= 0.0 && cross2(p[2] - p[1], s - p[1]) >= 0.0 &&
                            cross2(p[0] - p[2], s - p[2]) >= 0.0)
                            texel.mask |= std::uint64_t{1} << (sy * subsamples + sx);
                    }
            }
        if (!marked)
        {
            // Plus petit que la tolérance et sur une arête de texel : le texel de son centre de gravité.
            const glm::dvec2 centroid = (p[0] + p[1] + p[2]) / 3.0;
            const std::uint32_t x = std::min(first(centroid.x), size - 1), y = std::min(first(centroid.y), size - 1);
            Candidate &texel = texels[static_cast<std::size_t>(y) * size + x];
            consider(texel, triangle, p, swapped, static_cast<double>(x), static_cast<double>(y), chart);
        }
    }

    // Écriture du rectangle : position et normale au point retenu, en double, rendues en float.
    const glm::dmat4 transform(instance.transform);
    const glm::dmat3 normalMatrix = glm::transpose(glm::inverse(glm::dmat3(transform)));
    const double total = static_cast<double>(subsamples) * static_cast<double>(subsamples);
    for (std::uint32_t y = 0; y < size; ++y)
        for (std::uint32_t x = 0; x < size; ++x)
        {
            const Candidate &texel = texels[static_cast<std::size_t>(y) * size + x];
            if (texel.triangle == kNoTriangle)
                continue;
            const std::size_t index = out.texelIndex(rect.page, rect.x + x, rect.y + y);
            const std::size_t t = static_cast<std::size_t>(texel.triangle) * 3;
            const std::uint32_t v[3] = {instance.indices[t], instance.indices[t + 1], instance.indices[t + 2]};
            glm::dvec3 world[3];
            for (int k = 0; k < 3; ++k)
                world[k] = glm::dvec3(transform * glm::dvec4(glm::dvec3(instance.positions[v[k]]), 1.0));
            const glm::dvec3 &b = texel.barycentric;
            out.positions[index] = glm::vec3(b.x * world[0] + b.y * world[1] + b.z * world[2]);
            glm::vec3 normal(0.0f);
            if (!instance.normals.empty())
                normal = unit(normalMatrix * (b.x * glm::dvec3(instance.normals[v[0]]) + b.y * glm::dvec3(instance.normals[v[1]]) +
                                              b.z * glm::dvec3(instance.normals[v[2]])));
            if (normal == glm::vec3(0.0f))
                normal = unit(glm::cross(world[1] - world[0], world[2] - world[0]));
            out.normals[index] = normal;
            out.objects[index] = object;
            out.charts[index] = texel.chart;
            int covered = 0;
            for (std::uint64_t m = texel.mask; m != 0; m &= m - 1)
                ++covered;
            out.coverage[index] = static_cast<float>(static_cast<double>(covered) / total);
            out.flags[index] = static_cast<std::uint8_t>(kLightmapTexelValid | (texel.shared ? kLightmapTexelShared : 0));
            if (texel.shared)
                ++shared;
        }
}

glm::vec3 densityColor(float ratio) noexcept
{
    const glm::vec3 blue{0.15f, 0.35f, 1.0f}, green{0.2f, 0.85f, 0.25f}, red{1.0f, 0.2f, 0.15f};
    if (!(ratio > 0.5f))
        return blue;
    if (ratio < 1.0f)
        return blue + (green - blue) * ((ratio - 0.5f) * 2.0f);
    if (ratio < 2.0f)
        return green + (red - green) * (ratio - 1.0f);
    return red;
}

} // namespace

core::Result<LightmapGBuffer> rasterizeLightmapGBuffer(std::span<const LightmapAtlasInstance> instances, const LightmapAtlas &atlas,
                                                       const LightmapGBufferOptions &options, core::TaskSystem *tasks)
{
    const auto fail = [](const std::string &why) { return makeError(ErrorCode::kInvalidArgument, "rasterizeLightmapGBuffer: " + why); };
    if (options.subsamples < 1 || options.subsamples > kLightmapMaxSubsamples)
        return fail("subsamples must be in [1, 8]");
    if (atlas.rects.size() != instances.size())
        return fail("the atlas has " + std::to_string(atlas.rects.size()) + " rectangles for " + std::to_string(instances.size()) +
                    " instances");
    for (std::size_t i = 0; i < instances.size(); ++i)
    {
        const LightmapAtlasRect &rect = atlas.rects[i];
        if (rect.size == 0 || rect.page >= atlas.pageCount || rect.x + rect.size > atlas.pageSize || rect.y + rect.size > atlas.pageSize)
            return fail("rectangle " + std::to_string(i) + " is not inside its page");
        if (auto measured = measureLightmapInstance(instances[i]); !measured)
            return fail("instance " + std::to_string(i) + ": " + measured.error().message);
    }

    LightmapGBuffer out;
    out.pageSize = atlas.pageSize;
    out.pageCount = atlas.pageCount;
    out.subsamples = options.subsamples;
    const std::size_t count = static_cast<std::size_t>(atlas.pageCount) * atlas.pageSize * atlas.pageSize;
    out.positions.assign(count, glm::vec3(0.0f));
    out.normals.assign(count, glm::vec3(0.0f));
    out.objects.assign(count, kLightmapNoObject);
    out.charts.assign(count, kLightmapNoChart);
    out.coverage.assign(count, 0.0f);
    out.flags.assign(count, 0);
    out.sharedTexels.assign(instances.size(), 0);

    // Chaque instance n'écrit que son rectangle (les rectangles ne se recouvrent pas) : aucun partage entre threads.
    const auto one = [&](std::size_t i)
    {
        rasterizeInstance(instances[i], static_cast<std::uint32_t>(i), atlas.rects[i], options.subsamples, out, out.sharedTexels[i]);
    };
    if (tasks != nullptr)
        tasks->parallelFor(instances.size(), 1, one);
    else
        for (std::size_t i = 0; i < instances.size(); ++i)
            one(i);

    for (std::size_t index = 0; index < count; ++index)
        if ((out.flags[index] & kLightmapTexelValid) != 0)
        {
            out.texels.push_back(static_cast<std::uint32_t>(index));
            out.points.push_back(LightmapSurfacePoint{out.positions[index], out.normals[index]});
        }
    return out;
}

Image lightmapTexelDensityImage(const LightmapAtlas &atlas, const LightmapGBuffer &gbuffer, float texelsPerUnit, std::uint32_t page)
{
    Image image;
    if (page >= gbuffer.pageCount || gbuffer.pageSize == 0 || !(texelsPerUnit > 0.0f))
        return image;
    image.width = image.height = gbuffer.pageSize;
    image.rgba.assign(static_cast<std::size_t>(image.width) * image.height * 4, 255);
    for (std::uint32_t y = 0; y < gbuffer.pageSize; ++y)
        for (std::uint32_t x = 0; x < gbuffer.pageSize; ++x)
        {
            const std::size_t index = gbuffer.texelIndex(page, x, y);
            glm::vec3 color(0.1f);
            if ((gbuffer.flags[index] & kLightmapTexelShared) != 0)
                color = glm::vec3(1.0f, 0.0f, 1.0f);
            else if ((gbuffer.flags[index] & kLightmapTexelValid) != 0)
            {
                const std::uint32_t object = gbuffer.objects[index];
                const float density = object < atlas.rects.size() ? atlas.rects[object].texelDensity : 0.0f;
                color = densityColor(density / texelsPerUnit) * (((x + y) & 1u) == 0 ? 1.0f : 0.7f);
            }
            std::uint8_t *pixel = &image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4];
            for (int c = 0; c < 3; ++c)
                pixel[c] = static_cast<std::uint8_t>(std::clamp(color[c], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    return image;
}

} // namespace orosmo::renderer
