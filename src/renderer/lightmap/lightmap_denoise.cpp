// M10 L7c-5 : débruitage à-trous de la lumière indirecte des lightmaps et dilatation des texels invalides et des bords (voir
// lightmap_denoise.hpp). Règle 9 : + - × ÷ et sqrt seulement (exp écrite ici), sommes en double dans un ordre fixe, chaque texel
// calculé à partir de l'état de la passe précédente : mêmes octets avec 1 ou N threads et sur toutes les plateformes.
#include "orosmo/renderer/lightmap_denoise.hpp"

#include <orosmo/core/tasks.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

// Noyau B3-spline à 5 prises (Dammertz et al. 2010, SVGF).
constexpr double kB3[5] = {1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0};
// Noyau gaussien 3 × 3 de la variance (SVGF) : (1/4, 1/2, 1/4) en x et en y.
constexpr double kGauss3[3] = {0.25, 0.5, 0.25};
// Écart de luminance quand la variance est nulle (évite 0 / 0).
constexpr double kLuminanceEpsilon = 1e-6;
// Lignes par tâche de `TaskSystem::parallelFor`.
constexpr std::size_t kRowGrain = 4;

double luminance(const glm::vec3 &v) noexcept
{
    return 0.2126 * static_cast<double>(v.x) + 0.7152 * static_cast<double>(v.y) + 0.0722 * static_cast<double>(v.z);
}

// e^-x pour x ≥ 0, sans la libm (règle 9) : x divisé par 2 (exact) jusqu'à x ≤ 1/8, série de Taylor jusqu'à x⁶ (erreur relative
// sous 5e-11), puis k carrés successifs : e^-x = (e^(-x / 2^k))^(2^k). Erreur relative sous 1e-9 pour x < 64 ; 0 au-delà ; NaN : 0.
double expNegative(double x) noexcept
{
    if (x != x || x >= 64.0)
        return 0.0;
    if (!(x > 0.0))
        return 1.0;
    int halvings = 0;
    while (x > 0.125)
    {
        x *= 0.5;
        ++halvings;
    }
    double p = 1.0 + x * (-1.0 + x * (1.0 / 2.0 + x * (-1.0 / 6.0 + x * (1.0 / 24.0 + x * (-1.0 / 120.0 + x * (1.0 / 720.0))))));
    for (int k = 0; k < halvings; ++k)
        p *= p;
    return p;
}

// base^exponent, exponent ≥ 1, par carrés successifs (ordre fixe des produits).
double powInteger(double base, std::uint32_t exponent) noexcept
{
    double result = 1.0;
    while (exponent != 0)
    {
        if ((exponent & 1u) != 0)
            result *= base;
        base *= base;
        exponent >>= 1;
    }
    return result;
}

bool sameChart(const std::uint32_t *objects, const std::uint32_t *charts, std::size_t a, std::size_t b) noexcept
{
    return objects[a] == objects[b] && charts[a] == charts[b];
}

// Applique `row(r)` à chaque ligne de toutes les pages (page × pageSize + y), réparties sur `tasks` (nul : thread appelant).
template <class Row> void forEachRow(std::size_t rows, core::TaskSystem *tasks, const Row &row)
{
    if (tasks != nullptr)
        tasks->parallelFor(rows, kRowGrain, [&](std::size_t r) { row(r); });
    else
        for (std::size_t r = 0; r < rows; ++r)
            row(r);
}

core::Result<> checkGBuffer(const LightmapGBuffer &g, const char *who)
{
    const std::size_t count = static_cast<std::size_t>(g.pageCount) * g.pageSize * g.pageSize;
    if (g.positions.size() != count || g.normals.size() != count || g.objects.size() != count || g.charts.size() != count ||
        g.flags.size() != count || g.texels.size() != g.points.size())
        return makeError(ErrorCode::kInvalidArgument, std::string(who) + ": inconsistent G-buffer (array sizes)");
    for (const std::uint32_t texel : g.texels)
        if (texel >= count)
            return makeError(ErrorCode::kInvalidArgument, std::string(who) + ": G-buffer texel index out of the pages");
    return {};
}

core::Result<> checkTexels(const LightmapGBuffer &g, const LightmapTexels &t, const char *who)
{
    if (auto ok = checkGBuffer(g, who); !ok)
        return ok;
    const std::size_t count = g.flags.size();
    if (t.pageSize != g.pageSize || t.pageCount != g.pageCount || t.radiance.size() != count || t.valid.size() != count ||
        (!t.indirect.empty() && t.indirect.size() != count) || (!t.indirectVariance.empty() && t.indirectVariance.size() != count))
        return makeError(ErrorCode::kInvalidArgument, std::string(who) + ": texels and G-buffer differ in size");
    return {};
}

} // namespace

core::Result<LightmapTexels> lightmapTexels(const LightmapGBuffer &gbuffer, std::span<const glm::vec3> radiance,
                                            std::span<const std::uint8_t> validity, std::span<const glm::vec3> indirect,
                                            std::span<const float> indirectVariance)
{
    if (auto ok = checkGBuffer(gbuffer, "lightmapTexels"); !ok)
        return std::unexpected(ok.error());
    const std::size_t points = gbuffer.points.size();
    const auto sized = [&](std::size_t size) { return size == 0 || size == points; };
    if (radiance.size() != points || !sized(validity.size()) || !sized(indirect.size()) || !sized(indirectVariance.size()))
        return makeError(ErrorCode::kInvalidArgument, "lightmapTexels: an input and the G-buffer points differ in size");

    LightmapTexels out;
    out.pageSize = gbuffer.pageSize;
    out.pageCount = gbuffer.pageCount;
    const std::size_t count = gbuffer.flags.size();
    out.radiance.assign(count, glm::vec3(0.0f));
    out.valid.assign(count, 0);
    if (!indirect.empty())
        out.indirect.assign(count, glm::vec3(0.0f));
    if (!indirectVariance.empty())
        out.indirectVariance.assign(count, 0.0f);
    for (std::size_t i = 0; i < points; ++i)
    {
        const std::uint32_t texel = gbuffer.texels[i];
        out.radiance[texel] = radiance[i];
        out.valid[texel] = (gbuffer.flags[texel] & kLightmapTexelValid) != 0 && (validity.empty() || validity[i] != 0) ? 1 : 0;
        if (!indirect.empty())
            out.indirect[texel] = indirect[i];
        if (!indirectVariance.empty())
            out.indirectVariance[texel] = indirectVariance[i];
    }
    return out;
}

core::Result<> denoiseLightmap(const LightmapGBuffer &gbuffer, LightmapTexels &texels, const LightmapSettings &settings,
                               core::TaskSystem *tasks)
{
    if (auto valid = settings.validate(); !valid)
        return std::unexpected(valid.error());
    if (auto ok = checkTexels(gbuffer, texels, "denoiseLightmap"); !ok)
        return ok;
    if (!settings.denoise)
        return {};
    const std::size_t count = gbuffer.flags.size();
    if (texels.indirect.size() != count)
        return makeError(ErrorCode::kInvalidArgument, "denoiseLightmap: the indirect light is missing (LightmapBakeTargets::indirect)");

    const std::uint32_t size = gbuffer.pageSize;
    const std::size_t rows = static_cast<std::size_t>(gbuffer.pageCount) * size;
    const bool withVariance = texels.indirectVariance.size() == count;
    const std::uint32_t *objects = gbuffer.objects.data();
    const std::uint32_t *charts = gbuffer.charts.data();

    // Texel filtré (receveur) : sûr ; source : sûr et pas partagé entre deux charts.
    std::vector<std::uint8_t> receiver(count, 0), source(count, 0);
    for (std::size_t i = 0; i < count; ++i)
    {
        const bool inChart = (gbuffer.flags[i] & kLightmapTexelValid) != 0;
        receiver[i] = inChart && texels.valid[i] != 0 ? 1 : 0;
        source[i] = receiver[i] != 0 && (gbuffer.flags[i] & kLightmapTexelShared) == 0 ? 1 : 0;
    }

    std::vector<glm::vec3> current = texels.indirect, next(count);
    std::vector<float> variance = withVariance ? texels.indirectVariance : std::vector<float>(), nextVariance(withVariance ? count : 0);
    std::vector<float> blurred(withVariance ? count : 0); // variance filtrée 3 × 3, pour le poids de luminance
    std::vector<double> luminances(withVariance ? count : 0);
    const double positionSigma = static_cast<double>(settings.denoisePositionSigma);
    const double luminanceSigma = static_cast<double>(settings.denoiseLuminanceSigma);

    for (std::uint32_t iteration = 0; iteration < settings.denoiseIterations; ++iteration)
    {
        const auto step = static_cast<std::int64_t>(1u << iteration);
        if (withVariance)
            for (std::size_t i = 0; i < count; ++i)
                luminances[i] = receiver[i] != 0 ? luminance(current[i]) : 0.0;
        if (withVariance)
            forEachRow(rows, tasks,
                       [&](std::size_t r)
                       {
                           const std::size_t page = r / size;
                           const auto y = static_cast<std::int64_t>(r % size);
                           for (std::int64_t x = 0; x < size; ++x)
                           {
                               const std::size_t p = gbuffer.texelIndex(static_cast<std::uint32_t>(page), static_cast<std::uint32_t>(x),
                                                                        static_cast<std::uint32_t>(y));
                               if (receiver[p] == 0)
                                   continue;
                               double sum = 0.0, weights = 0.0;
                               for (int dy = -1; dy <= 1; ++dy)
                                   for (int dx = -1; dx <= 1; ++dx)
                                   {
                                       const std::int64_t qx = x + dx, qy = y + dy;
                                       if (qx < 0 || qy < 0 || qx >= size || qy >= size)
                                           continue;
                                       const std::size_t q =
                                           gbuffer.texelIndex(static_cast<std::uint32_t>(page), static_cast<std::uint32_t>(qx),
                                                              static_cast<std::uint32_t>(qy));
                                       if (q != p && (source[q] == 0 || !sameChart(objects, charts, p, q)))
                                           continue;
                                       const double w = kGauss3[dx + 1] * kGauss3[dy + 1];
                                       sum += w * static_cast<double>(variance[q]);
                                       weights += w;
                                   }
                               blurred[p] = static_cast<float>(sum / weights);
                           }
                       });

        forEachRow(rows, tasks,
                   [&](std::size_t r)
                   {
                       const std::size_t page = r / size;
                       const auto y = static_cast<std::int64_t>(r % size);
                       for (std::int64_t x = 0; x < size; ++x)
                       {
                           const std::size_t p = gbuffer.texelIndex(static_cast<std::uint32_t>(page), static_cast<std::uint32_t>(x),
                                                                    static_cast<std::uint32_t>(y));
                           if (receiver[p] == 0)
                           {
                               next[p] = current[p];
                               if (withVariance)
                                   nextVariance[p] = variance[p];
                               continue;
                           }
                           const glm::dvec3 np(gbuffer.normals[p]);
                           const glm::dvec3 xp(gbuffer.positions[p]);
                           const double lp = withVariance ? luminances[p] : 0.0;
                           const double luminanceScale =
                               withVariance ? luminanceSigma * std::sqrt(std::max(static_cast<double>(blurred[p]), 0.0)) + kLuminanceEpsilon
                                            : 0.0;
                           glm::dvec3 sum(0.0);
                           double weights = 0.0, varianceSum = 0.0;
                           for (int dy = -2; dy <= 2; ++dy)
                               for (int dx = -2; dx <= 2; ++dx)
                               {
                                   const std::int64_t qx = x + dx * step, qy = y + dy * step;
                                   if (qx < 0 || qy < 0 || qx >= size || qy >= size)
                                       continue;
                                   const std::size_t q = gbuffer.texelIndex(static_cast<std::uint32_t>(page),
                                                                            static_cast<std::uint32_t>(qx), static_cast<std::uint32_t>(qy));
                                   double w = kB3[dx + 2] * kB3[dy + 2];
                                   if (q != p)
                                   {
                                       if (source[q] == 0 || !sameChart(objects, charts, p, q))
                                           continue;
                                       const glm::dvec3 nq(gbuffer.normals[q]);
                                       const double facing = glm::dot(np, nq);
                                       if (!(facing > 0.0))
                                           continue;
                                       w *= powInteger(facing, settings.denoiseNormalPower);
                                       const glm::dvec3 d = glm::dvec3(gbuffer.positions[q]) - xp;
                                       const double length = std::sqrt(glm::dot(d, d));
                                       if (length > 0.0)
                                           w *= expNegative(std::abs(glm::dot(np, d)) / (positionSigma * length));
                                       if (withVariance)
                                           w *= expNegative(std::abs(lp - luminances[q]) / luminanceScale);
                                       if (!(w > 0.0))
                                           continue;
                                   }
                                   sum += w * glm::dvec3(current[q]);
                                   weights += w;
                                   if (withVariance)
                                       varianceSum += w * w * static_cast<double>(variance[q]);
                               }
                           next[p] = glm::vec3(sum / weights);
                           if (withVariance)
                               nextVariance[p] = static_cast<float>(varianceSum / (weights * weights));
                       }
                   });
        current.swap(next);
        if (withVariance)
            variance.swap(nextVariance);
    }

    // Valeur finale : direct (radiance - indirect) + indirect débruité, texels sûrs seulement.
    for (std::size_t i = 0; i < count; ++i)
    {
        if (receiver[i] == 0)
            continue;
        texels.radiance[i] = (texels.radiance[i] - texels.indirect[i]) + current[i];
        texels.indirect[i] = current[i];
        if (withVariance)
            texels.indirectVariance[i] = variance[i];
    }
    return {};
}

core::Result<LightmapDilation> dilateLightmap(const LightmapGBuffer &gbuffer, LightmapTexels &texels, std::uint32_t gutterPasses,
                                              core::TaskSystem *tasks)
{
    if (auto ok = checkTexels(gbuffer, texels, "dilateLightmap"); !ok)
        return std::unexpected(ok.error());
    const std::size_t count = gbuffer.flags.size();
    const std::uint32_t size = gbuffer.pageSize;
    const std::size_t rows = static_cast<std::size_t>(gbuffer.pageCount) * size;

    // État : rempli (valeur gardée), source (rempli et pas partagé), couple (objet, chart) ; un texel vide rempli prend celui de
    // la chart choisie.
    std::vector<std::uint8_t> inChart(count, 0), done(count, 0), source(count, 0);
    std::vector<std::uint32_t> objects = gbuffer.objects, charts = gbuffer.charts;
    for (std::size_t i = 0; i < count; ++i)
    {
        inChart[i] = (gbuffer.flags[i] & kLightmapTexelValid) != 0 ? 1 : 0;
        done[i] = inChart[i] != 0 && texels.valid[i] != 0 ? 1 : 0;
        source[i] = done[i] != 0 && (gbuffer.flags[i] & kLightmapTexelShared) == 0 ? 1 : 0;
    }

    LightmapDilation result;
    std::vector<std::uint32_t> invalidPerRow(rows), gutterPerRow(rows);
    for (std::uint32_t pass = 0;; ++pass)
    {
        const bool gutter = pass < gutterPasses;
        std::vector<glm::vec3> radiance = texels.radiance;
        std::vector<std::uint8_t> nextDone = done, nextSource = source;
        std::vector<std::uint32_t> nextObjects = objects, nextCharts = charts;
        forEachRow(rows, tasks,
                   [&](std::size_t r)
                   {
                       const std::size_t page = r / size;
                       const auto y = static_cast<std::int64_t>(r % size);
                       std::uint32_t invalid = 0, empty = 0;
                       for (std::int64_t x = 0; x < size; ++x)
                       {
                           const std::size_t p = gbuffer.texelIndex(static_cast<std::uint32_t>(page), static_cast<std::uint32_t>(x),
                                                                    static_cast<std::uint32_t>(y));
                           if (done[p] != 0 || (inChart[p] == 0 && !gutter))
                               continue;
                           // Voisins sources, ordre fixe ; poids 2 par une arête, 1 par un coin.
                           std::size_t neighbours[8];
                           double weightOf[8];
                           int found = 0;
                           for (int dy = -1; dy <= 1; ++dy)
                               for (int dx = -1; dx <= 1; ++dx)
                               {
                                   const std::int64_t qx = x + dx, qy = y + dy;
                                   if ((dx == 0 && dy == 0) || qx < 0 || qy < 0 || qx >= size || qy >= size)
                                       continue;
                                   const std::size_t q = gbuffer.texelIndex(static_cast<std::uint32_t>(page),
                                                                            static_cast<std::uint32_t>(qx), static_cast<std::uint32_t>(qy));
                                   if (source[q] == 0)
                                       continue;
                                   if (inChart[p] != 0 && (objects[q] != objects[p] || charts[q] != charts[p]))
                                       continue; // texel d'une chart : sa chart seulement
                                   neighbours[found] = q;
                                   weightOf[found] = dx == 0 || dy == 0 ? 2.0 : 1.0;
                                   ++found;
                               }
                           if (found == 0)
                               continue;
                           // Texel vide : la chart voisine de plus grand poids (égalité : le plus petit couple (objet, chart)).
                           std::uint32_t object = objects[p], chart = charts[p];
                           if (inChart[p] == 0)
                           {
                               double best = -1.0;
                               for (int k = 0; k < found; ++k)
                               {
                                   const std::uint32_t o = objects[neighbours[k]], c = charts[neighbours[k]];
                                   double total = 0.0;
                                   for (int m = 0; m < found; ++m)
                                       if (objects[neighbours[m]] == o && charts[neighbours[m]] == c)
                                           total += weightOf[m];
                                   if (total > best || (total == best && (o < object || (o == object && c < chart))))
                                   {
                                       best = total;
                                       object = o;
                                       chart = c;
                                   }
                               }
                           }
                           glm::dvec3 sum(0.0);
                           double weights = 0.0;
                           for (int k = 0; k < found; ++k)
                           {
                               const std::size_t q = neighbours[k];
                               if (objects[q] != object || charts[q] != chart)
                                   continue;
                               sum += weightOf[k] * glm::dvec3(texels.radiance[q]);
                               weights += weightOf[k];
                           }
                           radiance[p] = glm::vec3(sum / weights);
                           nextDone[p] = 1;
                           nextSource[p] = (gbuffer.flags[p] & kLightmapTexelShared) == 0 ? 1 : 0;
                           nextObjects[p] = object;
                           nextCharts[p] = chart;
                           ++(inChart[p] != 0 ? invalid : empty);
                       }
                       invalidPerRow[r] = invalid;
                       gutterPerRow[r] = empty;
                   });
        std::size_t invalid = 0, empty = 0;
        for (std::size_t r = 0; r < rows; ++r)
        {
            invalid += invalidPerRow[r];
            empty += gutterPerRow[r];
        }
        if (invalid == 0 && empty == 0)
            break;
        result.passes = pass + 1;
        result.invalidFilled += invalid;
        result.gutterFilled += empty;
        texels.radiance.swap(radiance);
        done.swap(nextDone);
        source.swap(nextSource);
        objects.swap(nextObjects);
        charts.swap(nextCharts);
    }
    for (std::size_t i = 0; i < count; ++i)
        if (inChart[i] != 0 && done[i] == 0)
            ++result.invalidLeft;
    return result;
}

core::Result<LightmapDilation> finishLightmap(const LightmapGBuffer &gbuffer, LightmapTexels &texels, const LightmapSettings &settings,
                                              core::TaskSystem *tasks)
{
    if (auto denoised = denoiseLightmap(gbuffer, texels, settings, tasks); !denoised)
        return std::unexpected(denoised.error());
    return dilateLightmap(gbuffer, texels, settings.padding, tasks);
}

} // namespace orosmo::renderer
