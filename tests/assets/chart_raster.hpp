// M10 L7c-1 : vérification des charts d'UV2 par rastérisation CPU (tests des UV2 de xatlas et de MeshBuilder).
// Charts : triangles reliés par des sommets partagés (une couture dédouble les sommets, donc sépare les charts). Chaque triangle
// marque les texels qu'il touche vraiment (rastérisation conservatrice exacte : séparation des axes entre le triangle et le carré
// du texel, un contact de moins de 1/1000 de texel ne compte pas). Résultat : la plus petite distance (Chebyshev, en texels)
// entre deux texels touchés par deux charts différents ; 0 = un texel partagé (recouvrement).
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>
#include <vector>

namespace tests
{

struct ChartRaster
{
    bool inside = true;            // toutes les UV dans [0, 1]²
    std::size_t charts = 0;        // charts non dégénérés
    std::uint32_t minDistance = 0; // entre deux charts, plafonnée à `limit` + 1
};

inline ChartRaster rasterCharts(std::span<const glm::vec2> uv, std::span<const std::uint32_t> indices, std::uint32_t resolution,
                                std::uint32_t limit)
{
    ChartRaster out;
    out.inside =
        std::all_of(uv.begin(), uv.end(), [](const glm::vec2 &p) { return p.x >= 0.0f && p.x <= 1.0f && p.y >= 0.0f && p.y <= 1.0f; });
    std::vector<std::uint32_t> parent(uv.size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t i)
    {
        while (parent[i] != i)
            i = parent[i] = parent[parent[i]];
        return i;
    };
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
    {
        parent[root(indices[t + 1])] = root(indices[t]);
        parent[root(indices[t + 2])] = root(indices[t]);
    }
    const auto n = static_cast<std::int32_t>(resolution);
    std::vector<std::int64_t> grid(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), -1);
    std::vector<bool> seen(uv.size(), false);
    const double eps = 1e-3;
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
    {
        const glm::dvec2 p[3] = {glm::dvec2(uv[indices[t]]) * double(n), glm::dvec2(uv[indices[t + 1]]) * double(n),
                                 glm::dvec2(uv[indices[t + 2]]) * double(n)};
        const double area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
        if (std::abs(area) < 1e-12)
            continue; // triangle sans aire en UV : ne touche rien
        const std::uint32_t chart = root(indices[t]);
        if (!seen[chart])
        {
            seen[chart] = true;
            ++out.charts;
        }
        const glm::dvec2 lo = glm::min(p[0], glm::min(p[1], p[2]));
        const glm::dvec2 hi = glm::max(p[0], glm::max(p[1], p[2]));
        const int x0 = std::max(0, static_cast<int>(std::floor(lo.x)) - 1), x1 = std::min(n - 1, static_cast<int>(std::floor(hi.x)) + 1);
        const int y0 = std::max(0, static_cast<int>(std::floor(lo.y)) - 1), y1 = std::min(n - 1, static_cast<int>(std::floor(hi.y)) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
            {
                // Axes du carré (x, y), puis normales des trois arêtes : séparé si un axe sépare avec une marge > eps.
                const double fx = x, fy = y;
                const glm::dvec2 box[4] = {{fx, fy}, {fx + 1.0, fy}, {fx + 1.0, fy + 1.0}, {fx, fy + 1.0}};
                if (hi.x <= fx + eps || lo.x >= fx + 1.0 - eps || hi.y <= fy + eps || lo.y >= fy + 1.0 - eps)
                    continue;
                bool separated = false;
                for (int e = 0; e < 3 && !separated; ++e)
                {
                    const glm::dvec2 a = p[e], b = p[(e + 1) % 3], c = p[(e + 2) % 3];
                    const glm::dvec2 normal{b.y - a.y, a.x - b.x};
                    const double length = std::sqrt(normal.x * normal.x + normal.y * normal.y);
                    if (length == 0.0)
                        continue;
                    const double side = glm::dot(normal, c - a) > 0.0 ? 1.0 : -1.0; // côté intérieur
                    double best = -1e30;
                    for (const glm::dvec2 &q : box)
                        best = std::max(best, side * glm::dot(normal, q - a) / length);
                    separated = best <= eps;
                }
                if (separated)
                    continue;
                std::int64_t &cell = grid[static_cast<std::size_t>(y) * static_cast<std::size_t>(n) + static_cast<std::size_t>(x)];
                if (cell >= 0 && cell != static_cast<std::int64_t>(chart))
                    cell = -2; // deux charts sur un texel
                else if (cell != -2)
                    cell = static_cast<std::int64_t>(chart);
            }
    }
    out.minDistance = limit + 1;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            const std::int64_t a = grid[static_cast<std::size_t>(y) * static_cast<std::size_t>(n) + static_cast<std::size_t>(x)];
            if (a == -2)
            {
                out.minDistance = 0;
                return out;
            }
            if (a < 0)
                continue;
            const int r = static_cast<int>(limit);
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx)
                {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= n || yy >= n)
                        continue;
                    const std::int64_t b = grid[static_cast<std::size_t>(yy) * static_cast<std::size_t>(n) + static_cast<std::size_t>(xx)];
                    if (b >= 0 && b != a)
                        out.minDistance = std::min(out.minDistance, static_cast<std::uint32_t>(std::max(std::abs(dx), std::abs(dy))));
                }
        }
    return out;
}

} // namespace tests
