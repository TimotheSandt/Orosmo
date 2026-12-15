// M10 L7c-2 (REN-16, A138) : atlas des lightmaps (taille des rectangles, packing skyline) et texel G-buffer CPU (suite
// « lightmap/atlas », sans GPU : hors de `renderer/*`, elle tourne aussi dans `make demo-test-unit`). Pages au plus maxAtlasSize,
// aucun recouvrement et padding respecté ; aire couverte = aire attendue ; triangles et charts plus petits qu'un texel marqués ;
// positions et normales exactes sur un plan et sur un cube transformé ; mêmes octets avec 1 ou N threads, somme de contrôle figée.
// OROSMO_TEST_DUMP=<dossier> écrit l'image de la vue « texel density ».
#include <doctest/doctest.h>

#include <orosmo/core/hash.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/lightmap_atlas.hpp>
#include <orosmo/renderer/lightmap_tracer.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include "support/result_support.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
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

Shape sphere(float radius)
{
    rd::MeshBuilder builder;
    builder.enableLightmapUvs().addSphere(glm::vec3(radius), glm::vec4(1.0f), glm::vec3(0.0f), 12, 16);
    return fromBuilder(builder);
}

// Position monde attendue au point `uv` d'une UV2 (calcul du test, en double : triangle qui contient le point, barycentriques).
bool expectedPosition(const Shape &shape, const glm::dmat4 &transform, const glm::dvec2 &uv, glm::dvec3 &out)
{
    for (std::size_t t = 0; t < shape.indices.size(); t += 3)
    {
        const glm::dvec2 a(shape.uv2[shape.indices[t]]), b(shape.uv2[shape.indices[t + 1]]), c(shape.uv2[shape.indices[t + 2]]);
        const double area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (std::abs(area) < 1e-14)
            continue;
        const double wb = ((uv.x - a.x) * (c.y - a.y) - (c.x - a.x) * (uv.y - a.y)) / area;
        const double wc = ((b.x - a.x) * (uv.y - a.y) - (uv.x - a.x) * (b.y - a.y)) / area;
        const double wa = 1.0 - wb - wc;
        if (wa < -1e-9 || wb < -1e-9 || wc < -1e-9)
            continue;
        const glm::dvec3 local = wa * glm::dvec3(shape.positions[shape.indices[t]]) +
                                 wb * glm::dvec3(shape.positions[shape.indices[t + 1]]) +
                                 wc * glm::dvec3(shape.positions[shape.indices[t + 2]]);
        out = glm::dvec3(transform * glm::dvec4(local, 1.0));
        return true;
    }
    return false;
}

// Réglages de l'atlas seuls (les autres champs gardent leur défaut).
rd::LightmapSettings atlasSettings(float texelsPerUnit, std::uint32_t maxAtlasSize, std::uint32_t padding)
{
    rd::LightmapSettings settings;
    settings.texelsPerUnit = texelsPerUnit;
    settings.maxAtlasSize = maxAtlasSize;
    settings.padding = padding;
    return settings;
}

// Générateur congruentiel du test (aucune dépendance à <random>).
struct Lcg
{
    std::uint64_t state = 0x9E3779B97F4A7C15u;
    std::uint32_t next(std::uint32_t bound)
    {
        state = state * 6364136223846793005u + 1442695040888963407u;
        return static_cast<std::uint32_t>(state >> 33) % bound;
    }
};

double coveredTexels(const rd::LightmapGBuffer &g, std::uint32_t object)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < g.objects.size(); ++i)
        if (g.objects[i] == object)
            sum += g.coverage[i];
    return sum;
}

std::uint64_t checksum(const rd::LightmapGBuffer &g)
{
    core::Fnv1a h;
    h.u64(g.pageSize);
    h.u64(g.pageCount);
    for (std::size_t i = 0; i < g.positions.size(); ++i)
    {
        for (int c = 0; c < 3; ++c)
        {
            h.f32(g.positions[i][c]);
            h.f32(g.normals[i][c]);
        }
        h.u64(g.objects[i]);
        h.f32(g.coverage[i]);
        h.byte(g.flags[i]);
    }
    for (const std::uint32_t s : g.sharedTexels)
        h.u64(s);
    return h.value();
}

} // namespace

TEST_SUITE("lightmap/atlas")
{
    TEST_CASE("M10-L7c2 settings and instances: LightmapSettings bounds, bad instances refused")
    {
        // Réglages de l'atlas : ceux de LightmapSettings (Medium par défaut), refusés hors de leurs bornes par l'atlas aussi.
        const rd::LightmapSettings settings;
        CHECK(settings.texelsPerUnit == 10.0f);
        CHECK(settings.maxAtlasSize == 1024u);
        CHECK(settings.padding == 2u);
        const std::uint32_t one[] = {8};
        CHECK(valueOf(rd::packLightmapAtlas(one, settings)).pageCount == 1u);
        for (const rd::LightmapSettings &bad :
             {atlasSettings(0.0f, 1024, 2), atlasSettings(1001.0f, 1024, 2), atlasSettings(NAN, 1024, 2), atlasSettings(10.0f, 15, 2),
              atlasSettings(10.0f, 16385, 2), atlasSettings(10.0f, 1024, 65)})
            CHECK((errorOf(rd::packLightmapAtlas(one, bad)) == ErrorCode::kInvalidArgument));

        const Shape quad = plane({2.0f, 2.0f});
        CHECK(valueOf(rd::measureLightmapInstance(quad.instance())).worldArea == doctest::Approx(4.0));
        Shape outside = quad;
        outside.uv2[0].x = 1.01f;
        CHECK((errorOf(rd::measureLightmapInstance(outside.instance())) == ErrorCode::kInvalidArgument));
        Shape shortUv = quad;
        shortUv.uv2.pop_back();
        CHECK((errorOf(rd::measureLightmapInstance(shortUv.instance())) == ErrorCode::kInvalidArgument));
        Shape badIndex = quad;
        badIndex.indices[2] = 99;
        CHECK((errorOf(rd::measureLightmapInstance(badIndex.instance())) == ErrorCode::kInvalidArgument));
        Shape partial = quad;
        partial.indices.pop_back();
        CHECK((errorOf(rd::measureLightmapInstance(partial.instance())) == ErrorCode::kInvalidArgument));
        rd::LightmapAtlasInstance zeroScale = quad.instance();
        zeroScale.lightmapScale = 0.0f;
        CHECK((errorOf(rd::measureLightmapInstance(zeroScale)) == ErrorCode::kInvalidArgument));
        const std::vector<rd::LightmapAtlasInstance> bad{quad.instance(), zeroScale};
        CHECK((errorOf(rd::buildLightmapAtlas(bad, settings)) == ErrorCode::kInvalidArgument));
        const std::uint32_t tooBig[] = {1025};
        CHECK((errorOf(rd::packLightmapAtlas(tooBig, settings)) == ErrorCode::kInvalidArgument));
        const std::uint32_t zero[] = {0};
        CHECK((errorOf(rd::packLightmapAtlas(zero, settings)) == ErrorCode::kInvalidArgument));
        CHECK(valueOf(rd::packLightmapAtlas({}, settings)).pageCount == 0u);
    }

    TEST_CASE("M10-L7c2 rectangle size: texelsPerUnit × lightmapScale × √(world area / UV2 area), fixed resolution, bounds")
    {
        const rd::LightmapSettings settings;
        const rd::LightmapInstanceArea area{4.0, 0.81};
        // 10 × √(4 / 0,81) = 22,2… → 23 ; densité obtenue : 23 × √(0,81 / 4) = 10,35 texels par mètre.
        CHECK(rd::lightmapRectSize(area, 1.0f, 0, settings) == 23u);
        CHECK(rd::lightmapRectSize(area, 2.0f, 0, settings) == 45u);
        CHECK(rd::lightmapRectSize(area, 1.0f, 64, settings) == 64u);
        CHECK(rd::lightmapRectSize(area, 1.0f, 5000, settings) == 1024u);
        CHECK(rd::lightmapRectSize({1e6, 1.0}, 1.0f, 0, settings) == 1024u);
        CHECK(rd::lightmapRectSize({1e-8, 1.0}, 1.0f, 0, settings) == 1u);
        CHECK(rd::lightmapRectSize({0.0, 0.0}, 1.0f, 0, settings) == 1u);

        const Shape quad = plane({2.0f, 2.0f});
        const Shape cube = box(glm::vec3(0.5f));
        const std::vector<rd::LightmapAtlasInstance> instances{quad.instance(),
                                                               cube.instance(glm::scale(glm::mat4(1.0f), glm::vec3(3.0f)))};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
        for (std::size_t i = 0; i < instances.size(); ++i)
        {
            const rd::LightmapInstanceArea a = valueOf(rd::measureLightmapInstance(instances[i]));
            CHECK(atlas.rects[i].size == rd::lightmapRectSize(a, 1.0f, 0, settings));
            // Densité au moins la demande, de moins d'un texel au-dessus.
            CHECK(atlas.rects[i].texelDensity >= settings.texelsPerUnit);
            CHECK(atlas.rects[i].texelDensity < settings.texelsPerUnit * (1.0f + 1.0f / static_cast<float>(atlas.rects[i].size - 1)));
        }
        CHECK(valueOf(rd::measureLightmapInstance(instances[1])).worldArea == doctest::Approx(54.0));
    }

    TEST_CASE(
        "M10-L7c2 skyline packing: pages within maxAtlasSize, no overlap, padding kept, several pages, ties by index, same result twice")
    {
        SUBCASE("small set: bottom-left, padding between rectangles, page shrunk to a power of two")
        {
            const rd::LightmapSettings settings = atlasSettings(10.0f, 1024, 2);
            const std::uint32_t sizes[] = {10, 10, 20};
            const rd::LightmapAtlas atlas = valueOf(rd::packLightmapAtlas(sizes, settings));
            CHECK(atlas.pageCount == 1u);
            CHECK(atlas.pageSize == 64u);                               // 20 + 2 + 10 + 2 + 10 = 44
            CHECK((atlas.rects[2].x == 0u && atlas.rects[2].y == 0u));  // plus grand d'abord
            CHECK((atlas.rects[0].x == 22u && atlas.rects[0].y == 0u)); // à taille égale, l'indice le plus petit d'abord
            CHECK((atlas.rects[1].x == 34u && atlas.rects[1].y == 0u));
            CHECK(atlas.rects[0].scaleOffset == glm::vec4(10.0f / 64.0f, 10.0f / 64.0f, 22.0f / 64.0f, 0.0f));
        }
        SUBCASE("random sizes")
        {
            for (const std::uint32_t padding : {0u, 2u, 5u})
                for (const std::uint32_t maxSize : {256u, 1024u, 1000u})
                {
                    CAPTURE(padding);
                    CAPTURE(maxSize);
                    const rd::LightmapSettings settings = atlasSettings(10.0f, maxSize, padding);
                    Lcg random;
                    std::vector<std::uint32_t> sizes(400);
                    for (std::uint32_t &s : sizes)
                        s = 1 + random.next(random.next(8) == 0 ? maxSize : maxSize / 8);
                    const rd::LightmapAtlas atlas = valueOf(rd::packLightmapAtlas(sizes, settings));
                    CHECK(atlas.pageSize <= maxSize);
                    CHECK(atlas.pageCount > 1u);
                    std::uint64_t used = 0;
                    for (std::size_t i = 0; i < sizes.size(); ++i)
                    {
                        const rd::LightmapAtlasRect &a = atlas.rects[i];
                        REQUIRE(a.size == sizes[i]);
                        REQUIRE(a.page < atlas.pageCount);
                        REQUIRE(a.x + a.size <= atlas.pageSize);
                        REQUIRE(a.y + a.size <= atlas.pageSize);
                        used += static_cast<std::uint64_t>(a.size) * a.size;
                        for (std::size_t j = i + 1; j < sizes.size(); ++j)
                        {
                            const rd::LightmapAtlasRect &b = atlas.rects[j];
                            if (a.page != b.page)
                                continue;
                            const bool apart = a.x + a.size + padding <= b.x || b.x + b.size + padding <= a.x ||
                                               a.y + a.size + padding <= b.y || b.y + b.size + padding <= a.y;
                            REQUIRE(apart);
                        }
                    }
                    MESSAGE("padding " << padding << ", max " << maxSize << ": " << atlas.pageCount << " pages of " << atlas.pageSize
                                       << ", filled "
                                       << static_cast<double>(used) /
                                              (static_cast<double>(atlas.pageCount) * atlas.pageSize * atlas.pageSize));
                    const rd::LightmapAtlas again = valueOf(rd::packLightmapAtlas(sizes, settings));
                    for (std::size_t i = 0; i < sizes.size(); ++i)
                        REQUIRE((again.rects[i].page == atlas.rects[i].page && again.rects[i].x == atlas.rects[i].x &&
                                 again.rects[i].y == atlas.rects[i].y));
                }
        }
        SUBCASE("frozen layout (integers only: same on every platform)")
        {
            Lcg random;
            std::vector<std::uint32_t> sizes(200);
            for (std::uint32_t &s : sizes)
                s = 1 + random.next(120);
            const rd::LightmapAtlas atlas = valueOf(rd::packLightmapAtlas(sizes, atlasSettings(10.0f, 512, 2)));
            core::Fnv1a h;
            for (const rd::LightmapAtlasRect &r : atlas.rects)
            {
                h.u64(r.page);
                h.u64(r.x);
                h.u64(r.y);
            }
            MESSAGE("layout checksum " << h.value() << ", " << atlas.pageCount << " pages");
            CHECK(h.value() == 13932405445525713400u);
        }
    }

    TEST_CASE("M10-L7c2 texel G-buffer: covered area equals the expected area (plane, transformed cube, sphere)")
    {
        const Shape quad = plane({3.0f, 2.0f});
        const Shape cube = box(glm::vec3(0.5f, 1.0f, 0.25f));
        const Shape ball = sphere(1.0f);
        const glm::mat4 turned =
            glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(4.0f, 1.0f, -2.0f)), 0.7f, glm::vec3(0.3f, 1.0f, 0.2f));
        const std::vector<rd::LightmapAtlasInstance> instances{quad.instance(), cube.instance(turned), ball.instance()};
        const rd::LightmapSettings settings = atlasSettings(20.0f, 1024, 2);
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas, {.subsamples = 8}));
        REQUIRE(g.points.size() == g.texels.size());
        for (std::uint32_t i = 0; i < instances.size(); ++i)
        {
            CAPTURE(i);
            const rd::LightmapInstanceArea area = valueOf(rd::measureLightmapInstance(instances[i]));
            const double size = atlas.rects[i].size;
            const double expected = area.uvArea * size * size; // texels
            const double covered = coveredTexels(g, i);
            CHECK(covered == doctest::Approx(expected).epsilon(0.02));
            // Même chose en mètres carrés : texels / densité².
            const double density = atlas.rects[i].texelDensity;
            CHECK(covered / (density * density) == doctest::Approx(area.worldArea).epsilon(0.02));
            CHECK(g.sharedTexels[i] == 0u); // MeshBuilder : marge de 2 texels à 64, rectangles plus grands
        }
        // Rien hors des rectangles.
        for (std::size_t k = 0; k < g.texels.size(); ++k)
        {
            const std::uint32_t index = g.texels[k];
            const std::uint32_t object = g.objects[index];
            REQUIRE(object < instances.size());
            const rd::LightmapAtlasRect &r = atlas.rects[object];
            const std::uint32_t x = index % g.pageSize, y = (index / g.pageSize) % g.pageSize, page = index / (g.pageSize * g.pageSize);
            REQUIRE(page == r.page);
            REQUIRE((x >= r.x && x < r.x + r.size && y >= r.y && y < r.y + r.size));
            REQUIRE(g.points[k].position == g.positions[index]);
        }
    }

    TEST_CASE("M10-L7c2 texel G-buffer: triangles and charts smaller than a texel are still marked")
    {
        const rd::LightmapSettings settings;
        SUBCASE("tiny triangles, alone in their rectangle, some on a texel edge or corner")
        {
            // 300 instances d'un seul triangle, rectangle imposé de 32 texels : triangles de 1/100 ou 1/10000 de texel (moins que la
            // tolérance de contact), posés au hasard, sur une arête ou sur un coin de texel.
            Shape dust;
            Lcg random;
            for (std::uint32_t t = 0; t < 300; ++t)
            {
                const double cx = (random.next(32) + (t % 3 == 0 ? 0.0 : random.next(1000) / 1000.0)) / 32.0;
                const double cy = (random.next(32) + (t % 5 == 0 ? 0.0 : random.next(1000) / 1000.0)) / 32.0;
                const double s = (t % 2 == 0 ? 1e-2 : 1e-4) / 32.0;
                const glm::vec2 a(static_cast<float>(std::min(cx, 1.0 - 2 * s)), static_cast<float>(std::min(cy, 1.0 - 2 * s)));
                for (const glm::vec2 &uv : {a, a + glm::vec2(static_cast<float>(s), 0.0f), a + glm::vec2(0.0f, static_cast<float>(s))})
                {
                    dust.uv2.push_back(uv);
                    dust.positions.push_back(glm::vec3(uv.x, 0.0f, uv.y));
                    dust.normals.push_back(glm::vec3(0.0f, -1.0f, 0.0f));
                }
            }
            const std::uint32_t triangle[] = {0, 1, 2};
            std::vector<rd::LightmapAtlasInstance> instances(300);
            for (std::size_t t = 0; t < instances.size(); ++t)
            {
                instances[t].positions = std::span(dust.positions).subspan(3 * t, 3);
                instances[t].normals = std::span(dust.normals).subspan(3 * t, 3);
                instances[t].lightmapUvs = std::span(dust.uv2).subspan(3 * t, 3);
                instances[t].indices = triangle;
                instances[t].resolution = 32;
            }
            const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
            const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
            std::vector<std::uint32_t> marked(instances.size(), 0);
            for (const std::uint32_t index : g.texels)
            {
                const std::uint32_t object = g.objects[index];
                ++marked[object];
                // Le point du texel est sur le triangle : à moins de sa taille de son premier sommet ; normale des sommets.
                CHECK(glm::distance(g.positions[index], dust.positions[3 * object]) < 1e-3f);
                CHECK(g.normals[index] == glm::vec3(0.0f, -1.0f, 0.0f));
            }
            for (std::size_t t = 0; t < instances.size(); ++t)
            {
                CAPTURE(t);
                CHECK(marked[t] >= 1u);
                CHECK(marked[t] <= 4u);
            }
        }
        SUBCASE("a whole cube in one texel, and in 2 x 2 texels")
        {
            const Shape cube = box(glm::vec3(0.5f));
            for (const std::uint32_t resolution : {1u, 2u})
            {
                rd::LightmapAtlasInstance instance = cube.instance();
                instance.resolution = resolution;
                const std::vector<rd::LightmapAtlasInstance> instances{instance};
                const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
                const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
                CHECK(g.texels.size() == static_cast<std::size_t>(resolution) * resolution);
                CHECK(g.sharedTexels[0] == static_cast<std::uint32_t>(resolution) * resolution); // six charts dans si peu de texels
                for (const rd::LightmapSurfacePoint &p : g.points)
                {
                    CHECK(std::max({std::abs(p.position.x), std::abs(p.position.y), std::abs(p.position.z)}) == doctest::Approx(0.5f));
                    CHECK(glm::length(p.normal) == doctest::Approx(1.0f));
                }
            }
        }
    }

    TEST_CASE("M10-L7c2 texel G-buffer: exact positions and normals on a plane")
    {
        const Shape quad = plane({2.0f, 2.0f});
        const glm::mat4 transform = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f, 1.0f, -2.0f));
        const std::vector<rd::LightmapAtlasInstance> instances{quad.instance(transform)};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, atlasSettings(16.0f, 1024, 2)));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        const rd::LightmapAtlasRect &r = atlas.rects[0];
        std::size_t full = 0;
        for (const std::uint32_t index : g.texels)
        {
            const glm::vec3 p = g.positions[index], n = g.normals[index];
            CHECK(p.y == doctest::Approx(1.0f).epsilon(1e-6));
            CHECK((p.x >= 2.0f - 1e-5f && p.x <= 4.0f + 1e-5f && p.z >= -3.0f - 1e-5f && p.z <= -1.0f + 1e-5f));
            CHECK(n == glm::vec3(0.0f, 1.0f, 0.0f));
            if (g.coverage[index] < 1.0f)
                continue;
            // Texel entièrement couvert : son centre, exactement.
            ++full;
            const std::uint32_t x = index % g.pageSize - r.x, y = (index / g.pageSize) % g.pageSize - r.y;
            glm::dvec3 expected;
            REQUIRE(expectedPosition(quad, glm::dmat4(transform), glm::dvec2(x + 0.5, y + 0.5) / static_cast<double>(r.size), expected));
            CHECK(glm::distance(glm::dvec3(p), expected) < 1e-5);
        }
        CHECK(full > 0.7 * static_cast<double>(g.texels.size()));
    }

    TEST_CASE("M10-L7c2 texel G-buffer: exact positions and normals on a rotated, non-uniformly scaled cube")
    {
        const glm::vec3 half(0.5f, 1.0f, 0.75f);
        const Shape cube = box(half);
        const glm::mat4 transform = glm::scale(
            glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 2.0f, 0.5f)), 0.9f, glm::normalize(glm::vec3(1.0f, 2.0f, -0.5f))),
            glm::vec3(1.0f, 0.5f, 2.0f));
        const std::vector<rd::LightmapAtlasInstance> instances{cube.instance(transform)};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, atlasSettings(12.0f, 1024, 2)));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        const glm::dmat4 toLocal = glm::inverse(glm::dmat4(transform));
        const glm::dmat3 normalMatrix = glm::transpose(glm::inverse(glm::dmat3(transform)));
        const rd::LightmapAtlasRect &r = atlas.rects[0];
        CHECK(g.sharedTexels[0] == 0u);
        for (const std::uint32_t index : g.texels)
        {
            const glm::dvec3 local = glm::dvec3(toLocal * glm::dvec4(glm::dvec3(g.positions[index]), 1.0));
            // Sur la surface, et la normale est celle d'une face qui porte le point.
            bool onFace = false;
            for (int axis = 0; axis < 3 && !onFace; ++axis)
            {
                if (std::abs(std::abs(local[axis]) - half[axis]) > 1e-5)
                    continue;
                glm::dvec3 faceNormal(0.0);
                faceNormal[axis] = local[axis] > 0.0 ? 1.0 : -1.0;
                onFace = glm::distance(glm::dvec3(g.normals[index]), glm::normalize(normalMatrix * faceNormal)) < 1e-5;
            }
            CHECK(onFace);
            CHECK(std::abs(local.x) <= half.x + 1e-5);
            CHECK(std::abs(local.y) <= half.y + 1e-5);
            CHECK(std::abs(local.z) <= half.z + 1e-5);
            if (g.coverage[index] < 1.0f)
                continue;
            const std::uint32_t x = index % g.pageSize - r.x, y = (index / g.pageSize) % g.pageSize - r.y;
            glm::dvec3 expected;
            REQUIRE(expectedPosition(cube, glm::dmat4(transform), glm::dvec2(x + 0.5, y + 0.5) / static_cast<double>(r.size), expected));
            CHECK(glm::distance(glm::dvec3(g.positions[index]), expected) < 1e-5);
        }
        // Sans normales : celle de la face (sens anti-horaire), la même ici.
        Shape bare = cube;
        bare.normals.clear();
        const std::vector<rd::LightmapAtlasInstance> bareInstances{bare.instance(transform)};
        const rd::LightmapGBuffer gb = valueOf(rd::rasterizeLightmapGBuffer(bareInstances, atlas));
        REQUIRE(gb.texels == g.texels);
        for (const std::uint32_t index : g.texels)
            CHECK(glm::distance(gb.normals[index], g.normals[index]) < 1e-5f);
    }

    TEST_CASE("M10-L7c2 determinism: same bytes twice, with 1 or N threads, frozen checksum (cross-platform)")
    {
        std::vector<Shape> shapes{plane({4.0f, 3.0f}), box(glm::vec3(0.5f)), sphere(0.75f), box(glm::vec3(2.0f, 0.25f, 1.0f))};
        std::vector<rd::LightmapAtlasInstance> instances;
        for (int copy = 0; copy < 6; ++copy)
            for (std::size_t s = 0; s < shapes.size(); ++s)
            {
                const glm::mat4 t =
                    glm::translate(glm::mat4(1.0f), glm::vec3(static_cast<float>(copy) * 3.0f, 0.0f, static_cast<float>(s) * 3.0f));
                rd::LightmapAtlasInstance instance = shapes[s].instance(t);
                instance.lightmapScale = 0.5f + 0.25f * static_cast<float>(copy);
                instances.push_back(instance);
            }
        const rd::LightmapSettings settings = atlasSettings(10.0f, 128, 2); // petites pages : plusieurs pages
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
        CHECK(atlas.pageCount > 1u);
        const rd::LightmapGBuffer serial = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        core::TaskSystem one(1);
        core::TaskSystem many(8);
        const rd::LightmapGBuffer single = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas, {}, &one));
        const rd::LightmapGBuffer parallel = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas, {}, &many));
        const rd::LightmapGBuffer again = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas, {}, &many));
        const std::uint64_t sum = checksum(serial);
        CHECK(checksum(single) == sum);
        CHECK(checksum(parallel) == sum);
        CHECK(checksum(again) == sum);
        CHECK(parallel.texels == serial.texels);
        MESSAGE("G-buffer checksum " << sum << ", " << serial.texels.size() << " texels in " << atlas.pageCount << " pages of "
                                     << atlas.pageSize);
        CHECK(sum == 1943683323413489875u);
    }

    TEST_CASE("M10-L7c2 texel density debug view: checker coloured by density, empty texels dark, written with OROSMO_TEST_DUMP")
    {
        const Shape cube = box(glm::vec3(0.5f));
        const Shape quad = plane({2.0f, 2.0f});
        std::vector<rd::LightmapAtlasInstance> instances{quad.instance(), cube.instance(), cube.instance(), quad.instance()};
        instances[1].lightmapScale = 4.0f; // plus dense que demandé : rouge
        instances[2].resolution = 8;       // moins dense : bleu
        const rd::LightmapSettings settings = atlasSettings(10.0f, 1024, 2);
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));
        const rd::Image image = rd::lightmapTexelDensityImage(atlas, g, settings.texelsPerUnit, 0);
        REQUIRE(image.width == atlas.pageSize);
        REQUIRE_FALSE(image.empty());
        CHECK(rd::lightmapTexelDensityImage(atlas, g, settings.texelsPerUnit, 1).empty());
        if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
            (void)rd::savePng(image, std::filesystem::path(folder) / "m10-l7c2-texel-density.png");

        const auto pixel = [&](std::size_t index)
        {
            const std::uint32_t x = static_cast<std::uint32_t>(index % g.pageSize),
                                y = static_cast<std::uint32_t>((index / g.pageSize) % g.pageSize);
            const std::uint8_t *p = &image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4];
            return glm::ivec3(p[0], p[1], p[2]);
        };
        std::size_t seen[4] = {};
        for (std::size_t index = 0; index < g.flags.size(); ++index)
        {
            const glm::ivec3 c = pixel(index);
            if ((g.flags[index] & rd::kLightmapTexelValid) == 0)
            {
                REQUIRE(c == glm::ivec3(26));
                continue;
            }
            if ((g.flags[index] & rd::kLightmapTexelShared) != 0)
            {
                REQUIRE(c == glm::ivec3(255, 0, 255));
                continue;
            }
            const std::uint32_t object = g.objects[index];
            ++seen[object];
            if (object == 0 || object == 3)
                REQUIRE((c.g > c.r && c.g > c.b));
            else if (object == 1)
                REQUIRE((c.r > c.g && c.r > c.b));
            else
                REQUIRE((c.b > c.r && c.b > c.g));
        }
        CHECK((seen[0] > 0 && seen[1] > 0 && seen[2] > 0 && seen[3] > 0));
        // Damier d'un texel : deux voisins d'un même objet n'ont pas la même luminosité.
        const std::uint32_t first = g.texels.front();
        if (first + 1 < g.flags.size() && g.objects[first + 1] == g.objects[first] && g.flags[first] == rd::kLightmapTexelValid &&
            g.flags[first + 1] == rd::kLightmapTexelValid)
            CHECK(pixel(first) != pixel(first + 1));
    }

    TEST_CASE("M10-L7c2 atlas points baked by CpuLightmapTracer: cube on a floor under a sharp sun, lit and shadowed texels, no NaN")
    {
        // Sol de 4 x 4 m et cube de 1 m posé dessus ; soleil net (sourceAngle 0). Les points du texel G-buffer vont tels quels au
        // traceur de L7c-3 ; la scène du traceur est faite des mêmes triangles, objet = indice de l'instance.
        const Shape floor = plane({4.0f, 4.0f});
        const Shape cube = box(glm::vec3(0.5f));
        const std::vector<rd::LightmapAtlasInstance> instances{floor.instance(),
                                                               cube.instance(glm::translate(glm::mat4(1.0f), glm::vec3(0, 0.5f, 0)))};
        rd::LightmapSettings settings = atlasSettings(8.0f, 1024, 2);
        settings.directSamples = settings.environmentSamples = 4;
        settings.bounces = 0; // le direct seul (L7c-3) : tout ou rien sous un soleil net ; avec les rebonds de L7c-4, l'ombre s'éclaire
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, settings));
        const rd::LightmapGBuffer g = valueOf(rd::rasterizeLightmapGBuffer(instances, atlas));

        rd::LightmapScene scene;
        scene.materials.push_back({});
        for (std::uint32_t i = 0; i < instances.size(); ++i)
        {
            const rd::LightmapAtlasInstance &instance = instances[i];
            for (std::size_t t = 0; t < instance.indices.size(); t += 3)
            {
                rd::LightmapTriangle triangle;
                for (int k = 0; k < 3; ++k)
                    triangle.positions[static_cast<std::size_t>(k)] = glm::vec3(
                        instance.transform * glm::vec4(instance.positions[instance.indices[t + static_cast<std::size_t>(k)]], 1.0f));
                triangle.object = i;
                scene.triangles.push_back(triangle);
            }
        }
        const glm::vec3 propagation = glm::normalize(glm::vec3(0.3f, -1.0f, 0.2f));
        scene.lights.push_back(
            {.light = rd::directionalLight({.direction = propagation, .color = {1, 1, 1}, .intensity = 2}), .sourceAngle = 0.0f});

        core::TaskSystem tasks(4);
        rd::CpuLightmapTracer tracer(&tasks);
        std::vector<glm::vec3> radiance(g.points.size());
        REQUIRE(tracer.bake(scene, g.points, settings, radiance).has_value());

        const float full = 2.0f * glm::dot(glm::vec3(0, 1, 0), glm::vec3(0) - propagation);
        std::size_t floorLit = 0, floorShadowed = 0, cubeTop = 0, facingAway = 0;
        for (std::size_t k = 0; k < g.points.size(); ++k)
        {
            const glm::vec3 v = radiance[k];
            REQUIRE((std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)));
            REQUIRE((v.x >= 0.0f && v.y == v.x && v.z == v.x));
            const std::uint32_t object = g.objects[g.texels[k]];
            const glm::vec3 n = g.points[k].normal;
            const float cosine = std::max(glm::dot(n, glm::vec3(0) - propagation), 0.0f);
            if (cosine == 0.0f)
            {
                CHECK(v.x == 0.0f); // face tournée de l'autre côté
                ++facingAway;
            }
            else if (object == 1 && n.y > 0.99f)
            {
                CHECK(v.x == doctest::Approx(full).epsilon(1e-5)); // dessus du cube : rien au-dessus
                ++cubeTop;
            }
            else if (object == 0)
            {
                // Sol : soleil net, donc tout ou rien.
                const bool lit = v.x == doctest::Approx(full).epsilon(1e-5);
                CHECK((lit || v.x == 0.0f));
                ++(lit ? floorLit : floorShadowed);
            }
        }
        const std::size_t invalid = static_cast<std::size_t>(g.pageCount) * g.pageSize * g.pageSize - g.texels.size();
        MESSAGE(g.texels.size() << " texels baked (" << floorLit << " lit and " << floorShadowed << " shadowed on the floor, " << cubeTop
                                << " on the cube top, " << facingAway << " facing away), " << invalid << " invalid texels");
        CHECK(floorLit > 0u);
        CHECK(floorShadowed > 0u);
        CHECK(cubeTop > 0u);
        CHECK(facingAway > 0u);
        CHECK(invalid > 0u);
        // Ombre du cube sur le sol (pied compris) : ≈ 1 + 0,3 + 0,2 + 0,06 m² ; en texels du sol, à la densité de l'atlas.
        const double density = atlas.rects[0].texelDensity;
        const double shadowArea = static_cast<double>(floorShadowed) / (density * density);
        CHECK(shadowArea > 1.2);
        CHECK(shadowArea < 2.0);
    }

    TEST_CASE("M10-L7c2 texel G-buffer: bad arguments refused")
    {
        const Shape quad = plane({1.0f, 1.0f});
        const std::vector<rd::LightmapAtlasInstance> instances{quad.instance()};
        const rd::LightmapAtlas atlas = valueOf(rd::buildLightmapAtlas(instances, {}));
        CHECK((errorOf(rd::rasterizeLightmapGBuffer(instances, atlas, {.subsamples = 0})) == ErrorCode::kInvalidArgument));
        CHECK((errorOf(rd::rasterizeLightmapGBuffer(instances, atlas, {.subsamples = 9})) == ErrorCode::kInvalidArgument));
        CHECK((errorOf(rd::rasterizeLightmapGBuffer({}, atlas)) == ErrorCode::kInvalidArgument));
        rd::LightmapAtlas outside = atlas;
        outside.rects[0].x = atlas.pageSize;
        CHECK((errorOf(rd::rasterizeLightmapGBuffer(instances, outside)) == ErrorCode::kInvalidArgument));
        CHECK(valueOf(rd::rasterizeLightmapGBuffer(instances, atlas, {.subsamples = 1})).texels.size() > 0u);
    }
}
