// M10 L7c-5 (REN-16, A138) : dilatation et débruitage à-trous des lightmaps (suite « lightmap/denoise », sans GPU : hors de
// `renderer/*`, elle tourne aussi dans `make demo-test-unit`). Charts du texel G-buffer ; dilatation qui remplit les texels
// invalides et les bords sans fuite d'une chart à l'autre, bornée par `padding` ; filtre qui réduit le bruit d'un sol uniforme
// (écart type mesuré), garde l'énergie (moyenne à 1 %) et ne traverse jamais une couture entre objets ou entre charts ; mêmes
// octets avec 1 ou N threads et somme de contrôle figée (vérifiée par la CI sur toutes les plateformes) ; coût par texel et par
// passe ; boîte de Cornell de bout en bout (atlas → G-buffer → traceur → débruitage → dilatation), images avec OROSMO_TEST_DUMP.
#include <doctest/doctest.h>

#include <orosmo/core/hash.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/lightmap_atlas.hpp>
#include <orosmo/renderer/lightmap_denoise.hpp>
#include <orosmo/renderer/lightmap_tracer.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include "support/result_support.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace rd = orosmo::renderer;
namespace core = orosmo::core;
using core::ErrorCode;
using tests::errorOf;
using tests::valueOf;

namespace
{

// Géométrie d'une forme de MeshBuilder avec ses UV2 analytiques (L7c-1), gardée vivante pour les spans de l'instance.
struct Shape
{
    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    std::vector<glm::vec2> uv2;
    std::vector<std::uint32_t> indices;

    rd::LightmapAtlasInstance instance(const glm::mat4 &transform = glm::mat4(1.0f)) const
    {
        rd::LightmapAtlasInstance out;
        out.positions = positions;
        out.normals = normals;
        out.lightmapUvs = uv2;
        out.indices = indices;
        out.transform = transform;
        return out;
    }
};

Shape fromBuilder(const rd::MeshBuilder &builder)
{
    Shape shape;
    for (const rd::MeshVertex &v : builder.vertices())
    {
        shape.positions.push_back(v.position);
        shape.normals.push_back(v.normal);
    }
    shape.uv2 = valueOf(builder.lightmapUvs());
    shape.indices = builder.indices();
    return shape;
}

Shape plane(const glm::vec2 &size)
{
    rd::MeshBuilder builder;
    builder.enableLightmapUvs().addPlane(size);
    return fromBuilder(builder);
}

Shape box(const glm::vec3 &halfExtents)
{
    rd::MeshBuilder builder;
    builder.enableLightmapUvs().addBox(halfExtents);
    return fromBuilder(builder);
}

// Transformation exacte (colonnes : images des axes, puis translation) : pas de sinus, mêmes octets partout.
glm::mat4 frame(const glm::vec3 &xAxis, const glm::vec3 &yAxis, const glm::vec3 &zAxis, const glm::vec3 &origin)
{
    return glm::mat4(glm::vec4(xAxis, 0.0f), glm::vec4(yAxis, 0.0f), glm::vec4(zAxis, 0.0f), glm::vec4(origin, 1.0f));
}

glm::mat4 translation(const glm::vec3 &origin) { return frame({1, 0, 0}, {0, 1, 0}, {0, 0, 1}, origin); }

rd::LightmapSettings atlasSettings(float texelsPerUnit, std::uint32_t padding)
{
    rd::LightmapSettings settings;
    settings.texelsPerUnit = texelsPerUnit;
    settings.padding = padding;
    return settings;
}

// Générateur congruentiel du test (aucune dépendance à <random>).
struct Lcg
{
    std::uint64_t state = 0x9E3779B97F4A7C15u;
    float uniform() // [0, 1)
    {
        state = state * 6364136223846793005u + 1442695040888963407u;
        return static_cast<float>(state >> 40) * (1.0f / 16777216.0f);
    }
    // Bruit centré d'écart type `sigma` (somme de 4 uniformes : presque gaussien).
    float noise(float sigma)
    {
        const float sum = uniform() + uniform() + uniform() + uniform() - 2.0f;
        return sum * sigma * 1.7320508f; // variance d'une somme de 4 uniformes : 1/3
    }
};

struct Stats
{
    double mean = 0.0;
    double deviation = 0.0;
    std::size_t count = 0;
};

// Moyenne et écart type d'une composante sur les texels choisis.
template <class Pick> Stats statsOf(const std::vector<glm::vec3> &values, const Pick &pick, int component = 0)
{
    Stats s;
    double sum = 0.0, squares = 0.0;
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (!pick(i))
            continue;
        const double v = values[i][component];
        sum += v;
        squares += v * v;
        ++s.count;
    }
    if (s.count == 0)
        return s;
    s.mean = sum / static_cast<double>(s.count);
    s.deviation = std::sqrt(std::max(squares / static_cast<double>(s.count) - s.mean * s.mean, 0.0));
    return s;
}

// Texels sûrs d'une valeur indirecte donnée par `value(texel)`, variance `variance` (négative : pas de variance), direct 0,3.
template <class Value>
rd::LightmapTexels syntheticTexels(const rd::LightmapGBuffer &g, const Value &value, float variance, float direct = 0.3f)
{
    std::vector<glm::vec3> radiance(g.points.size()), indirect(g.points.size());
    std::vector<float> variances(g.points.size(), variance);
    for (std::size_t i = 0; i < g.points.size(); ++i)
    {
        indirect[i] = value(g.texels[i]);
        radiance[i] = glm::vec3(direct) + indirect[i];
    }
    return valueOf(
        rd::lightmapTexels(g, radiance, {}, indirect, variance >= 0.0f ? std::span<const float>(variances) : std::span<const float>()));
}

bool inChart(const rd::LightmapGBuffer &g, std::size_t i) { return (g.flags[i] & rd::kLightmapTexelValid) != 0; }

// Triangles monde des instances pour le traceur ; matériau = `materials[instance]` (vide : 0).
rd::LightmapScene sceneOf(const std::vector<rd::LightmapAtlasInstance> &instances, const std::vector<std::uint32_t> &materials = {})
{
    rd::LightmapScene scene;
    for (std::uint32_t i = 0; i < instances.size(); ++i)
    {
        const rd::LightmapAtlasInstance &instance = instances[i];
        for (std::size_t t = 0; t < instance.indices.size(); t += 3)
        {
            rd::LightmapTriangle triangle;
            for (std::size_t k = 0; k < 3; ++k)
                triangle.positions[k] = glm::vec3(instance.transform * glm::vec4(instance.positions[instance.indices[t + k]], 1.0f));
            triangle.object = i;
            triangle.material = materials.empty() ? 0u : materials[i];
            scene.triangles.push_back(triangle);
        }
    }
    return scene;
}

// Cuisson d'un G-buffer : sorties du traceur rangées dans les pages.
rd::LightmapTexels bakeTexels(const rd::LightmapScene &scene, const rd::LightmapGBuffer &g, const rd::LightmapSettings &settings,
                              core::TaskSystem *tasks)
{
    const std::size_t n = g.points.size();
    std::vector<glm::vec3> radiance(n), indirect(n);
    std::vector<std::uint8_t> validity(n);
    std::vector<float> variance(n);
    rd::CpuLightmapTracer tracer(tasks);
    const auto baked = tracer.bake(
        scene, g.points, settings,
        rd::LightmapBakeTargets{.radiance = radiance, .validity = validity, .indirect = indirect, .indirectVariance = variance});
    INFO((baked ? std::string() : baked.error().message));
    REQUIRE(baked.has_value());
    return valueOf(rd::lightmapTexels(g, radiance, validity, indirect, variance));
}

std::uint64_t checksum(const rd::LightmapTexels &t)
{
    core::Fnv1a h;
    h.u64(t.pageSize);
    h.u64(t.pageCount);
    for (std::size_t i = 0; i < t.radiance.size(); ++i)
    {
        for (int c = 0; c < 3; ++c)
        {
            h.f32(t.radiance[i][c]);
            h.f32(t.indirect.empty() ? 0.0f : t.indirect[i][c]);
        }
        h.f32(t.indirectVariance.empty() ? 0.0f : t.indirectVariance[i]);
        h.byte(t.valid[i]);
    }
    return h.value();
}

// Zone [x0, x1) × [y0, y1) de la page 0 (texels) : celle des texels marqués, plus une marge.
struct Crop
{
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

Crop cropOf(const rd::LightmapGBuffer &g, const std::vector<std::uint8_t> &marked, std::uint32_t margin)
{
    Crop c{g.pageSize, g.pageSize, 0, 0};
    for (std::uint32_t y = 0; y < g.pageSize; ++y)
        for (std::uint32_t x = 0; x < g.pageSize; ++x)
            if (marked[g.texelIndex(0, x, y)] != 0)
            {
                c.x0 = std::min(c.x0, x);
                c.y0 = std::min(c.y0, y);
                c.x1 = std::max(c.x1, x + 1);
                c.y1 = std::max(c.y1, y + 1);
            }
    c.x0 = c.x0 > margin ? c.x0 - margin : 0;
    c.y0 = c.y0 > margin ? c.y0 - margin : 0;
    c.x1 = std::min(c.x1 + margin, g.pageSize);
    c.y1 = std::min(c.y1 + margin, g.pageSize);
    return c;
}

// Zone `crop` de la page 0 en image RGBA8 agrandie `zoom` fois (plus proche voisin), radiance × `exposure`, Reinhard puis gamma
// 2,2, ligne v = 0 en bas ; texel non rempli : gris violet foncé, pour voir les bords.
rd::Image pageImage(const rd::LightmapGBuffer &g, const std::vector<glm::vec3> &radiance, const std::vector<std::uint8_t> &filled,
                    float exposure, std::uint32_t zoom, const Crop &crop)
{
    rd::Image image;
    image.width = (crop.x1 - crop.x0) * zoom;
    image.height = (crop.y1 - crop.y0) * zoom;
    image.rgba.assign(static_cast<std::size_t>(image.width) * image.height * 4, 255);
    for (std::uint32_t y = 0; y < image.height; ++y)
        for (std::uint32_t x = 0; x < image.width; ++x)
        {
            const std::size_t i = g.texelIndex(0, crop.x0 + x / zoom, crop.y0 + y / zoom);
            glm::vec3 c(0.12f, 0.1f, 0.14f);
            if (filled[i] != 0)
                for (int k = 0; k < 3; ++k)
                {
                    const float v = std::max(radiance[i][k] * exposure, 0.0f);
                    c[k] = std::pow(v / (1.0f + v), 1.0f / 2.2f);
                }
            std::uint8_t *p = &image.rgba[(static_cast<std::size_t>(image.height - 1 - y) * image.width + x) * 4];
            for (int k = 0; k < 3; ++k)
                p[k] = static_cast<std::uint8_t>(std::clamp(c[k], 0.0f, 1.0f) * 255.0f + 0.5f);
        }
    return image;
}

} // namespace

TEST_SUITE("lightmap/denoise")
{
    TEST_CASE("M10-L7c5 settings: denoise iterations and sigmas, presets 3 / 2 / 1, Medium by default, bounds checked")
    {
        const rd::LightmapSettings byDefault;
        CHECK(byDefault.denoise);
        CHECK(byDefault.denoiseIterations == 2);
        CHECK(byDefault.denoiseNormalPower == 128);
        CHECK(byDefault.denoisePositionSigma == 0.2f);
        CHECK(byDefault.denoiseLuminanceSigma == 2.0f);
        CHECK(rd::LightmapSettings::fromQuality(rd::LightmapQuality::kMedium).denoiseIterations == byDefault.denoiseIterations);
        CHECK(rd::LightmapSettings::fromQuality(rd::LightmapQuality::kPreview).denoiseIterations == 3);
        CHECK(rd::LightmapSettings::fromQuality(rd::LightmapQuality::kHigh).denoiseIterations == 1);
        CHECK(byDefault.validate().has_value());
        const auto refused = [](auto change)
        {
            rd::LightmapSettings s;
            change(s);
            return errorOf(s.validate()) == ErrorCode::kInvalidArgument;
        };
        CHECK(refused([](rd::LightmapSettings &s) { s.denoiseIterations = 0; }));
        CHECK(refused([](rd::LightmapSettings &s) { s.denoiseIterations = 11; }));
        CHECK(refused([](rd::LightmapSettings &s) { s.denoiseNormalPower = 0; }));
        CHECK(refused([](rd::LightmapSettings &s) { s.denoiseNormalPower = 1025; }));
        CHECK(refused([](rd::LightmapSettings &s) { s.denoisePositionSigma = 0.0f; }));
        CHECK(refused([](rd::LightmapSettings &s) { s.denoiseLuminanceSigma = std::numeric_limits<float>::infinity(); }));
        CHECK(refused([](rd::LightmapSettings &s) { s.denoiseLuminanceSigma = std::numeric_limits<float>::quiet_NaN(); }));
    }

    TEST_CASE("M10-L7c5 texel G-buffer charts: one chart per box face, numbered by first triangle; empty texels have none")
    {
        const Shape cube = box(glm::vec3(0.5f));
        const Shape quad = plane({2.0f, 2.0f});
        const std::vector<rd::LightmapAtlasInstance> instances{quad.instance(), cube.instance()};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, atlasSettings(16.0f, 2)));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        REQUIRE(g.charts.size() == g.objects.size());
        std::set<std::uint32_t> charts[2];
        for (std::size_t i = 0; i < g.charts.size(); ++i)
        {
            if (!inChart(g, i))
            {
                CHECK(g.charts[i] == rd::kLightmapNoChart);
                continue;
            }
            charts[g.objects[i]].insert(g.charts[i]);
        }
        CHECK(charts[0] == std::set<std::uint32_t>{0});
        CHECK(charts[1] == std::set<std::uint32_t>{0, 1, 2, 3, 4, 5});
        // Chart d'un texel = celle du triangle qui le couvre : deux texels d'une même face de la boîte ont la même normale.
        std::map<std::uint32_t, glm::vec3> normalOfChart;
        for (std::size_t i = 0; i < g.charts.size(); ++i)
            if (inChart(g, i) && g.objects[i] == 1 && (g.flags[i] & rd::kLightmapTexelShared) == 0)
            {
                const auto [it, inserted] = normalOfChart.emplace(g.charts[i], g.normals[i]);
                if (!inserted)
                    REQUIRE(glm::dot(it->second, g.normals[i]) > 0.999f);
            }
        CHECK(normalOfChart.size() == 6u);
    }

    TEST_CASE("M10-L7c5 dilation: invalid texels and borders filled from their own chart only, bounded by padding")
    {
        const Shape cube = box(glm::vec3(0.5f));
        const Shape quad = plane({2.0f, 2.0f});
        const std::vector<rd::LightmapAtlasInstance> instances{quad.instance(), cube.instance(), quad.instance()};
        constexpr std::uint32_t kPadding = 3;
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, atlasSettings(16.0f, kPadding)));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        // Valeur constante par chart (entiers : moyenne exacte) ; 30 % de texels invalides à 1000 ; une chart entièrement invalide
        // (face 5 de la boîte) ; le second plan tout valide.
        const auto chartValue = [](std::uint32_t object, std::uint32_t chart) { return glm::vec3(1.0f + 10.0f * object + chart); };
        Lcg random;
        std::vector<glm::vec3> radiance(g.points.size());
        std::vector<std::uint8_t> validity(g.points.size(), 1);
        std::size_t invalidCount = 0, deadChart = 0;
        for (std::size_t k = 0; k < g.points.size(); ++k)
        {
            const std::uint32_t texel = g.texels[k];
            radiance[k] = chartValue(g.objects[texel], g.charts[texel]);
            const bool dead = g.objects[texel] == 1 && g.charts[texel] == 5;
            if (dead || (g.objects[texel] != 2 && random.uniform() < 0.3f))
            {
                validity[k] = 0;
                radiance[k] = glm::vec3(1000.0f);
                ++(dead ? deadChart : invalidCount);
            }
        }
        const rd::LightmapTexels before = valueOf(rd::lightmapTexels(g, radiance, validity));
        rd::LightmapTexels texels = before;
        core::TaskSystem tasks(8);
        const rd::LightmapDilation result = valueOf(rd::dilateLightmap(g, texels, kPadding, &tasks));
        MESSAGE("dilation: " << result.passes << " passes, " << result.invalidFilled << " invalid texels filled, " << result.invalidLeft
                             << " left (dead chart: " << deadChart << "), " << result.gutterFilled << " border texels filled");
        CHECK(result.invalidFilled == invalidCount);
        CHECK(result.invalidLeft == deadChart);
        CHECK(result.gutterFilled > 0u);
        CHECK(texels.valid == before.valid); // le masque ne change pas

        const auto chebyshev = [&](std::size_t a, std::size_t b)
        {
            const auto ax = static_cast<int>(a % g.pageSize), ay = static_cast<int>(a / g.pageSize);
            const auto bx = static_cast<int>(b % g.pageSize), by = static_cast<int>(b / g.pageSize);
            return std::max(std::abs(ax - bx), std::abs(ay - by));
        };
        std::size_t far = 0, nearestChecked = 0, filledNear = 0;
        for (std::size_t i = 0; i < texels.radiance.size(); ++i)
        {
            const glm::vec3 v = texels.radiance[i];
            if (inChart(g, i))
            {
                const bool dead = g.objects[i] == 1 && g.charts[i] == 5;
                // Toute chart (sauf la morte) a sa valeur exacte, invalides compris : rien d'une autre chart.
                REQUIRE(v == (dead ? glm::vec3(1000.0f) : chartValue(g.objects[i], g.charts[i])));
                continue;
            }
            // Texel vide : valeur d'une chart vivante à au plus `padding` texels, ou 0 s'il n'y en a pas.
            std::set<std::pair<std::uint32_t, std::uint32_t>> within, adjacent;
            const int x = static_cast<int>(i % g.pageSize), y = static_cast<int>(i / g.pageSize);
            for (int dy = -static_cast<int>(kPadding); dy <= static_cast<int>(kPadding); ++dy)
                for (int dx = -static_cast<int>(kPadding); dx <= static_cast<int>(kPadding); ++dx)
                {
                    const int qx = x + dx, qy = y + dy;
                    if (qx < 0 || qy < 0 || qx >= static_cast<int>(g.pageSize) || qy >= static_cast<int>(g.pageSize))
                        continue;
                    const std::size_t q = g.texelIndex(0, static_cast<std::uint32_t>(qx), static_cast<std::uint32_t>(qy));
                    if (!inChart(g, q) || (g.objects[q] == 1 && g.charts[q] == 5))
                        continue;
                    within.insert({g.objects[q], g.charts[q]});
                    if (chebyshev(i, q) == 1)
                        adjacent.insert({g.objects[q], g.charts[q]});
                }
            if (within.empty())
            {
                ++far;
                REQUIRE(v == glm::vec3(0.0f));
                continue;
            }
            if (v == glm::vec3(0.0f))
                continue; // chemin barré (chart morte, bord invalide rempli plus tard) : pas atteint en `padding` passes
            ++filledNear;
            bool fromOne = false;
            for (const auto &[o, c] : within)
                fromOne = fromOne || v == chartValue(o, c);
            REQUIRE(fromOne); // une seule chart, jamais un mélange
            if (adjacent.size() == 1 && v != glm::vec3(0.0f))
            {
                // Une seule chart touche ce texel : c'est elle (sauf si ses voisins de bord étaient tous invalides au départ).
                const auto [o, c] = *adjacent.begin();
                if (v != chartValue(o, c))
                    MESSAGE("border texel " << i << " took a farther chart");
                ++nearestChecked;
            }
        }
        CHECK(filledNear == result.gutterFilled);
        CHECK(far > 0u); // les texels à plus de `padding` d'une chart ne sont pas touchés
        CHECK(nearestChecked > 0u);

        // Sans passe de bord : les invalides seulement ; mêmes octets avec 1 ou N threads.
        rd::LightmapTexels noBorder = before;
        const rd::LightmapDilation inner = valueOf(rd::dilateLightmap(g, noBorder, 0));
        CHECK(inner.gutterFilled == 0u);
        CHECK(inner.invalidFilled == invalidCount);
        for (std::size_t i = 0; i < noBorder.radiance.size(); ++i)
            if (!inChart(g, i))
                REQUIRE(noBorder.radiance[i] == glm::vec3(0.0f));
        rd::LightmapTexels serial = before;
        (void)valueOf(rd::dilateLightmap(g, serial, kPadding, nullptr));
        CHECK(std::memcmp(serial.radiance.data(), texels.radiance.data(), serial.radiance.size() * sizeof(glm::vec3)) == 0);

        // Mauvais arguments.
        rd::LightmapTexels wrong = before;
        wrong.radiance.pop_back();
        CHECK((errorOf(rd::dilateLightmap(g, wrong, 1)) == ErrorCode::kInvalidArgument));
        CHECK((errorOf(rd::lightmapTexels(g, std::span<const glm::vec3>(radiance).first(radiance.size() - 1))) ==
               ErrorCode::kInvalidArgument));
        CHECK((errorOf(rd::lightmapTexels(g, radiance, std::span<const std::uint8_t>(validity).first(1))) == ErrorCode::kInvalidArgument));
    }

    TEST_CASE(
        "M10-L7c5 denoiser: noise of a uniformly lit floor divided by more than 3 in Medium, more with more passes, mean kept within 1 %")
    {
        // Sol de 8 m × 8 m à 16 texels/m ; indirect 0,5 + bruit d'écart type 0,1 (même bruit sur R, G, B), variance connue ;
        // direct 0,3 (gardé tel quel).
        const Shape floor = plane({8.0f, 8.0f});
        const std::vector<rd::LightmapAtlasInstance> instances{floor.instance()};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, atlasSettings(16.0f, 2)));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        constexpr float kSigma = 0.1f;
        Lcg random;
        std::vector<float> noise(g.flags.size());
        for (float &n : noise)
            n = random.noise(kSigma);
        const auto value = [&](std::uint32_t texel) { return glm::vec3(0.5f + noise[texel]); };
        const rd::LightmapTexels before = syntheticTexels(g, value, kSigma * kSigma);
        const auto safe = [&](std::size_t i) { return before.valid[i] != 0; };
        const Stats noisy = statsOf(before.indirect, safe);

        rd::LightmapSettings settings; // Medium : 2 passes
        core::TaskSystem tasks(8);
        rd::LightmapTexels texels = before;
        REQUIRE(rd::denoiseLightmap(g, texels, settings, &tasks).has_value());
        const Stats clean = statsOf(texels.indirect, safe);
        const double ratio = noisy.deviation / clean.deviation;

        // Sans variance (pas de poids de luminance) : seulement normale, plan, chart.
        rd::LightmapTexels plain = syntheticTexels(g, value, -1.0f);
        REQUIRE(rd::denoiseLightmap(g, plain, settings, &tasks).has_value());
        const double plainRatio = noisy.deviation / statsOf(plain.indirect, safe).deviation;
        MESSAGE("uniform floor, " << noisy.count << " texels, Medium (" << settings.denoiseIterations << " passes): standard deviation "
                                  << noisy.deviation << " -> " << clean.deviation << " (divided by " << ratio
                                  << "), without variance divided by " << plainRatio << "; mean " << noisy.mean << " -> " << clean.mean);
        CHECK(ratio > 3.0); // mesuré : 3,42 en 2 passes (7,55 sans variance)
        CHECK(plainRatio > ratio);
        CHECK(std::abs(clean.mean - noisy.mean) < 0.01 * noisy.mean);
        CHECK(std::abs(statsOf(plain.indirect, safe).mean - noisy.mean) < 0.01 * noisy.mean);
        // Total = direct gardé + indirect débruité ; texels vides inchangés ; variance filtrée plus petite.
        for (std::size_t i = 0; i < texels.radiance.size(); ++i)
        {
            if (!safe(i))
            {
                REQUIRE(texels.radiance[i] == before.radiance[i]);
                continue;
            }
            REQUIRE(texels.radiance[i].x == doctest::Approx(0.3f + texels.indirect[i].x).epsilon(1e-5));
            REQUIRE(texels.indirectVariance[i] < before.indirectVariance[i]);
        }
        // Plus de passes, moins de bruit ; `denoise` faux : rien ne change.
        rd::LightmapTexels more = before;
        double previous = clean.deviation;
        for (std::uint32_t passes = 3; passes <= 5; ++passes)
        {
            more = before;
            settings.denoiseIterations = passes;
            REQUIRE(rd::denoiseLightmap(g, more, settings, &tasks).has_value());
            const Stats s = statsOf(more.indirect, safe);
            MESSAGE(passes << " passes: standard deviation divided by " << noisy.deviation / s.deviation << ", mean " << s.mean);
            CHECK(s.deviation < previous);
            CHECK(std::abs(s.mean - noisy.mean) < 0.01 * noisy.mean);
            previous = s.deviation;
        }
        rd::LightmapTexels off = before;
        settings.denoise = false;
        REQUIRE(rd::denoiseLightmap(g, off, settings).has_value());
        CHECK(off.radiance == before.radiance);
        // Indirect absent alors que `denoise` est vrai : refusé.
        settings.denoise = true;
        rd::LightmapTexels missing = before;
        missing.indirect.clear();
        CHECK((errorOf(rd::denoiseLightmap(g, missing, settings)) == ErrorCode::kInvalidArgument));
        settings.denoiseIterations = 0;
        CHECK((errorOf(rd::denoiseLightmap(g, more, settings)) == ErrorCode::kInvalidArgument));
    }

    TEST_CASE("M10-L7c5 denoiser: sharp edge between two objects, never crosses a seam between objects or charts")
    {
        // Deux sols coplanaires côte à côte (objets 0 et 1, même plan, mêmes normales : seule la couture les sépare), padding 0
        // (rectangles collés dans la page) ; indirect 0,2 et 0,8 avec bruit.
        const Shape floor = plane({4.0f, 4.0f});
        const std::vector<rd::LightmapAtlasInstance> instances{floor.instance(), floor.instance(translation({4.0f, 0.0f, 0.0f}))};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, atlasSettings(16.0f, 0)));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        Lcg random;
        std::vector<float> noise(g.flags.size());
        for (float &n : noise)
            n = random.noise(0.05f);
        const auto twoLevels = [&](std::uint32_t texel) { return glm::vec3((g.objects[texel] == 0 ? 0.2f : 0.8f) + noise[texel]); };
        const auto otherRight = [&](std::uint32_t texel) { return g.objects[texel] == 0 ? twoLevels(texel) : glm::vec3(50.0f); };
        rd::LightmapSettings settings;
        settings.denoiseIterations = 5; // pas jusqu'à 16 texels : bien plus que l'écart entre les deux rectangles
        rd::LightmapTexels a = syntheticTexels(g, twoLevels, 0.0025f);
        rd::LightmapTexels b = syntheticTexels(g, otherRight, 0.0025f);
        REQUIRE(rd::denoiseLightmap(g, a, settings).has_value());
        REQUIRE(rd::denoiseLightmap(g, b, settings).has_value());
        // L'objet 0 donne les mêmes octets quel que soit l'objet 1 : aucun poids ne traverse la couture.
        bool same = true;
        std::size_t border = 0;
        double borderSum = 0.0;
        for (std::size_t i = 0; i < g.flags.size(); ++i)
        {
            if (!inChart(g, i) || g.objects[i] != 0)
                continue;
            same = same && std::memcmp(&a.indirect[i], &b.indirect[i], sizeof(glm::vec3)) == 0;
            // Texels de l'objet 0 à moins de 3 texels d'un texel de l'objet 1 dans la page.
            const int x = static_cast<int>(i % g.pageSize), y = static_cast<int>(i / g.pageSize);
            bool nearOther = false;
            for (int dy = -3; dy <= 3 && !nearOther; ++dy)
                for (int dx = -3; dx <= 3 && !nearOther; ++dx)
                {
                    const int qx = x + dx, qy = y + dy;
                    if (qx < 0 || qy < 0 || qx >= static_cast<int>(g.pageSize) || qy >= static_cast<int>(g.pageSize))
                        continue;
                    const std::size_t q = g.texelIndex(0, static_cast<std::uint32_t>(qx), static_cast<std::uint32_t>(qy));
                    nearOther = inChart(g, q) && g.objects[q] == 1;
                }
            if (nearOther)
            {
                ++border;
                borderSum += a.indirect[i].x;
            }
        }
        CHECK(same);
        REQUIRE(border > 0u);
        MESSAGE(border << " texels of object 0 next to object 1: mean " << borderSum / static_cast<double>(border) << " (0.2 expected)");
        CHECK(std::abs(borderSum / static_cast<double>(border) - 0.2) < 0.01);

        // Charts d'une même boîte : changer la face 3 ne change aucun octet des autres faces.
        const Shape cube = box(glm::vec3(1.0f));
        const std::vector<rd::LightmapAtlasInstance> one{cube.instance()};
        const rd::LightmapAtlas cubeAtlas = valueOf(rd::buildLightmapAtlas(one, atlasSettings(16.0f, 2)));
        const rd::LightmapGBuffer cg = valueOf(rd::rasterizeLightmapGBuffer(one, cubeAtlas));
        std::vector<float> cubeNoise(cg.flags.size());
        for (float &n : cubeNoise)
            n = random.noise(0.05f);
        const auto faces = [&](std::uint32_t texel)
        { return glm::vec3(0.1f * static_cast<float>(cg.charts[texel] + 1) + cubeNoise[texel]); };
        const auto faces3 = [&](std::uint32_t texel) { return cg.charts[texel] == 3 ? glm::vec3(9.0f) : faces(texel); };
        rd::LightmapTexels c = syntheticTexels(cg, faces, 0.0025f);
        rd::LightmapTexels d = syntheticTexels(cg, faces3, 0.0025f);
        REQUIRE(rd::denoiseLightmap(cg, c, settings).has_value());
        REQUIRE(rd::denoiseLightmap(cg, d, settings).has_value());
        bool otherFacesSame = true;
        for (std::size_t i = 0; i < cg.flags.size(); ++i)
            if (inChart(cg, i) && cg.charts[i] != 3)
                otherFacesSame = otherFacesSame && std::memcmp(&c.indirect[i], &d.indirect[i], sizeof(glm::vec3)) == 0;
        CHECK(otherFacesSame);
    }

    TEST_CASE("M10-L7c5 determinism: atlas, tracer, denoiser and dilation give the same bytes with 1 or N threads, frozen checksum")
    {
        // Sol de 4 m, boîte de 1 m enfoncée de 10 cm (texels du sol dans la boîte : invalides), soleil net et ciel, 2 rebonds.
        const Shape floor = plane({4.0f, 4.0f});
        const Shape cube = box(glm::vec3(0.5f));
        const std::vector<rd::LightmapAtlasInstance> instances{floor.instance(), cube.instance(translation({0.25f, 0.4f, -0.5f}))};
        rd::LightmapSettings settings = atlasSettings(6.0f, 2);
        settings.directSamples = settings.environmentSamples = 8;
        settings.indirectSamples = 16;
        settings.bounces = 2;
        settings.seed = 0x15c5;
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
        rd::LightmapScene scene = sceneOf(instances, {0, 1});
        scene.materials = {{.baseColor = glm::vec3(0.8f)}, {.baseColor = glm::vec3(0.7f, 0.3f, 0.2f)}};
        scene.lights.push_back(
            {.light = rd::directionalLight({.direction = {0.6f, -0.8f, 0.0f}, .color = {1, 1, 1}, .intensity = 3}), .sourceAngle = 0.0f});
        scene.sky.ambient = glm::vec3(0.2f, 0.25f, 0.3f);

        const auto run = [&](core::TaskSystem *tasks)
        {
            const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas, {}, tasks));
            rd::LightmapTexels texels = bakeTexels(scene, g, settings, tasks);
            const std::uint64_t input = checksum(texels);
            const rd::LightmapDilation dilation = valueOf(rd::finishLightmap(g, texels, settings, tasks));
            return std::tuple{input, checksum(texels), dilation, texels};
        };
        const auto [input, serial, dilation, texels] = run(nullptr);
        core::TaskSystem one(1);
        core::TaskSystem many(8);
        const auto [inputOne, withOne, dilationOne, texelsOne] = run(&one);
        const auto [inputMany, withMany, dilationMany, texelsMany] = run(&many);
        CHECK(inputOne == input);
        CHECK(inputMany == input);
        CHECK(withOne == serial);
        CHECK(withMany == serial);
        CHECK(std::memcmp(texels.radiance.data(), texelsMany.radiance.data(), texels.radiance.size() * sizeof(glm::vec3)) == 0);
        CHECK(dilationMany.invalidFilled == dilation.invalidFilled);
        CHECK(dilationMany.gutterFilled == dilation.gutterFilled);
        MESSAGE("lightmap finish: input checksum " << input << ", output checksum " << serial << "; " << dilation.invalidFilled
                                                   << " invalid texels filled, " << dilation.invalidLeft << " left, "
                                                   << dilation.gutterFilled << " border texels in " << dilation.passes << " passes");
        CHECK(dilation.invalidFilled > 0u);
        CHECK(dilation.gutterFilled > 0u);
        for (const glm::vec3 &v : texels.radiance)
            REQUIRE((std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)));
        // Sommes figées, les mêmes sur toutes les plateformes (règle 9) : un écart est un bug de déterminisme, pas une tolérance à
        // ajouter. L'entrée (atlas, G-buffer, traceur) distingue une scène différente d'un filtre différent.
        CHECK(input == 0x4838d337b822f3c4ull);
        CHECK(serial == 0x3be2424203fee4e7ull);
    }

    TEST_CASE("M10-L7c5 indicative cost: time per texel and per pass, one thread and N threads (loaded machine, informative only)")
    {
        const Shape floor = plane({32.0f, 32.0f});
        const std::vector<rd::LightmapAtlasInstance> instances{floor.instance()};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, atlasSettings(16.0f, 2)));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        Lcg random;
        std::vector<float> noise(g.flags.size());
        for (float &n : noise)
            n = random.noise(0.1f);
        const rd::LightmapTexels before = syntheticTexels(g, [&](std::uint32_t texel) { return glm::vec3(0.5f + noise[texel]); }, 0.01f);
        const rd::LightmapSettings settings;
        const double texelCount = static_cast<double>(g.points.size());
        const auto timed = [&](core::TaskSystem *tasks, bool dilate)
        {
            rd::LightmapTexels texels = before;
            const auto start = std::chrono::steady_clock::now();
            if (dilate)
                REQUIRE(rd::dilateLightmap(g, texels, settings.padding, tasks).has_value());
            else
                REQUIRE(rd::denoiseLightmap(g, texels, settings, tasks).has_value());
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        };
        core::TaskSystem tasks;
        const double denoiseOne = timed(nullptr, false), denoiseMany = timed(&tasks, false);
        const double dilateOne = timed(nullptr, true), dilateMany = timed(&tasks, true);
        const double passes = static_cast<double>(settings.denoiseIterations);
        MESSAGE("denoiser, " << g.points.size() << " texels (page " << g.pageSize << "), " << settings.denoiseIterations
                             << " passes: one thread " << denoiseOne * 1e9 / texelCount / passes << " ns/texel/pass; "
                             << tasks.threadCount() << " workers " << denoiseMany * 1e9 / texelCount / passes
                             << " ns/texel/pass. Dilation (" << settings.padding << " border passes): one thread "
                             << dilateOne * 1e9 / texelCount << " ns/texel; " << tasks.threadCount() << " workers "
                             << dilateMany * 1e9 / texelCount << " ns/texel");
        CHECK(denoiseOne > 0.0);
    }

    TEST_CASE("M10-L7c5 Cornell box end to end: noise and error against a reference drop, energy kept; images with OROSMO_TEST_DUMP")
    {
        // Boîte de Cornell [0, 1]³ ouverte devant (z = 1) faite de cinq plans (une instance chacun, transformations exactes), mur
        // gauche rouge, droit vert ; rectangle de 0,3 m sous le plafond. Medium (64 chemins, 2 rebonds), référence à 1024 chemins.
        const Shape wall = plane({1.0f, 1.0f});
        const std::vector<rd::LightmapAtlasInstance> instances{
            wall.instance(translation({0.5f, 0.0f, 0.5f})),                              // sol, normale +y
            wall.instance(frame({1, 0, 0}, {0, -1, 0}, {0, 0, -1}, {0.5f, 1.0f, 0.5f})), // plafond, -y
            wall.instance(frame({1, 0, 0}, {0, 0, 1}, {0, -1, 0}, {0.5f, 0.5f, 0.0f})),  // fond, +z
            wall.instance(frame({0, -1, 0}, {1, 0, 0}, {0, 0, 1}, {0.0f, 0.5f, 0.5f})),  // gauche, +x
            wall.instance(frame({0, 1, 0}, {-1, 0, 0}, {0, 0, 1}, {1.0f, 0.5f, 0.5f}))}; // droite, -x
        rd::LightmapSettings settings = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kMedium);
        settings.texelsPerUnit = 32.0f;
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
        REQUIRE(atlas.pageCount == 1u);
        core::TaskSystem tasks;
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas, {}, &tasks));
        rd::LightmapScene scene = sceneOf(instances, {0, 0, 0, 1, 2});
        scene.materials = {{.baseColor = glm::vec3(0.73f)}, {.baseColor = {0.63f, 0.065f, 0.05f}}, {.baseColor = {0.14f, 0.45f, 0.091f}}};
        scene.lights.push_back({.light = rd::rectLight({.position = {0.5f, 0.99f, 0.5f},
                                                        .direction = {0, -1, 0},
                                                        .width = 0.3f,
                                                        .height = 0.3f,
                                                        .intensity = 10.0f,
                                                        .range = std::numeric_limits<float>::infinity()})});

        const auto start = std::chrono::steady_clock::now();
        const rd::LightmapTexels raw = bakeTexels(scene, g, settings, &tasks);
        const double bakeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        rd::LightmapSettings referenceSettings = settings;
        referenceSettings.indirectSamples = 1024;
        referenceSettings.seed = 77;
        const rd::LightmapTexels reference = bakeTexels(scene, g, referenceSettings, &tasks);

        rd::LightmapTexels dilated = raw;
        const rd::LightmapDilation dilation = valueOf(rd::dilateLightmap(g, dilated, settings.padding, &tasks));
        rd::LightmapTexels finished = raw;
        const auto filterStart = std::chrono::steady_clock::now();
        const rd::LightmapDilation finishedDilation = valueOf(rd::finishLightmap(g, finished, settings, &tasks));
        const double filterSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - filterStart).count();

        // Erreur quadratique moyenne contre la référence, et énergie (moyenne), sur les texels sûrs ; bruit du sol : écart moyen
        // entre deux texels voisins du sol (haute fréquence).
        const auto safe = [&](std::size_t i) { return raw.valid[i] != 0; };
        const auto rmse = [&](const std::vector<glm::vec3> &values, bool total = false)
        {
            const std::vector<glm::vec3> &expected = total ? reference.radiance : reference.indirect;
            double sum = 0.0;
            std::size_t n = 0;
            for (std::size_t i = 0; i < values.size(); ++i)
                if (safe(i))
                {
                    const glm::dvec3 d = glm::dvec3(values[i]) - glm::dvec3(expected[i]);
                    sum += glm::dot(d, d) / 3.0;
                    ++n;
                }
            return std::sqrt(sum / static_cast<double>(n));
        };
        const auto floorNoise = [&](const std::vector<glm::vec3> &values)
        {
            double sum = 0.0;
            std::size_t n = 0;
            for (std::size_t i = 0; i + 1 < values.size(); ++i)
                if (safe(i) && safe(i + 1) && g.objects[i] == 0 && g.objects[i + 1] == 0)
                {
                    sum += std::abs(static_cast<double>(values[i].x) - static_cast<double>(values[i + 1].x));
                    ++n;
                }
            return sum / static_cast<double>(n);
        };
        const double errorBefore = rmse(raw.indirect), errorAfter = rmse(finished.indirect);
        const double noiseBefore = floorNoise(raw.indirect), noiseAfter = floorNoise(finished.indirect);
        const double noiseReference = floorNoise(reference.indirect);
        const double totalBefore = rmse(raw.radiance, true), totalAfter = rmse(finished.radiance, true);
        double meanBefore = 0.0, meanAfter = 0.0;
        for (int c = 0; c < 3; ++c)
        {
            meanBefore += statsOf(raw.radiance, safe, c).mean;
            meanAfter += statsOf(finished.radiance, safe, c).mean;
        }
        MESSAGE("Cornell box, " << g.points.size() << " texels (page " << g.pageSize << "), Medium: bake " << bakeSeconds << " s, finish "
                                << filterSeconds << " s on " << tasks.threadCount() << " workers; indirect RMSE vs 1024 paths "
                                << errorBefore << " -> " << errorAfter << " (total " << totalBefore << " -> " << totalAfter
                                << "); floor indirect neighbour difference " << noiseBefore << " -> " << noiseAfter << " (reference "
                                << noiseReference << "); mean " << meanBefore / 3.0 << " -> " << meanAfter / 3.0 << "; dilation "
                                << finishedDilation.invalidFilled << " invalid, " << finishedDilation.gutterFilled << " border texels");
        CHECK(errorAfter < 0.6 * errorBefore);
        CHECK(noiseAfter < 0.5 * noiseBefore);
        CHECK(std::abs(meanAfter - meanBefore) < 0.01 * meanBefore);
        CHECK(dilation.gutterFilled == finishedDilation.gutterFilled);

        if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        {
            // Même page, même cadrage : seule la passe change.
            std::vector<std::uint8_t> charts(g.flags.size()), any(g.flags.size());
            for (std::size_t i = 0; i < g.flags.size(); ++i)
            {
                charts[i] = inChart(g, i) ? 1 : 0;
                any[i] = charts[i] != 0 || dilated.radiance[i] != glm::vec3(0.0f) ? 1 : 0;
            }
            const std::filesystem::path dir(folder);
            constexpr float kExposure = 1.5f;
            constexpr std::uint32_t kZoom = 6;
            const Crop crop = cropOf(g, any, 2);
            (void)rd::savePng(pageImage(g, raw.radiance, charts, kExposure, kZoom, crop), dir / "m10-l7c5-1-raw.png");
            (void)rd::savePng(pageImage(g, dilated.radiance, any, kExposure, kZoom, crop), dir / "m10-l7c5-2-dilated.png");
            (void)rd::savePng(pageImage(g, finished.radiance, any, kExposure, kZoom, crop), dir / "m10-l7c5-3-denoised-dilated.png");
            (void)rd::savePng(pageImage(g, reference.radiance, charts, kExposure, kZoom, crop), dir / "m10-l7c5-4-reference-1024.png");
            // Indirect seul, plus exposé (×8) : c'est lui que le filtre touche.
            (void)rd::savePng(pageImage(g, raw.indirect, charts, 8.0f * kExposure, kZoom, crop), dir / "m10-l7c5-5-indirect-raw.png");
            (void)rd::savePng(pageImage(g, finished.indirect, charts, 8.0f * kExposure, kZoom, crop),
                              dir / "m10-l7c5-6-indirect-denoised.png");
            (void)rd::savePng(pageImage(g, reference.indirect, charts, 8.0f * kExposure, kZoom, crop),
                              dir / "m10-l7c5-7-indirect-reference.png");
        }
    }
}
