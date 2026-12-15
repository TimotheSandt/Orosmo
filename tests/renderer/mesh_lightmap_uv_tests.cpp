// M10 L7c-1 : UV2 analytiques de MeshBuilder (cube 3 x 2, plan, sphère en bandes) et second flux de sommets de Mesh. Sans GPU.
#include <doctest/doctest.h>

#include <orosmo/renderer/mesh_builder.hpp>

#include "assets/chart_raster.hpp"
#include "support/result_support.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>
#include <span>
#include <tuple>
#include <vector>

namespace rd = orosmo::renderer;
using orosmo::core::ErrorCode;

namespace
{

std::vector<glm::vec2> pairs(const std::vector<float> &flat)
{
    std::vector<glm::vec2> out(flat.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = {flat[2 * i], flat[2 * i + 1]};
    return out;
}

} // namespace

TEST_SUITE("renderer/mesh")
{
    TEST_CASE("M10-L7c1 MeshBuilder lightmap UVs: cube 3 x 2, plane, sphere bands, shapes together: in [0,1]², no overlap, packMargin "
              "texels apart")
    {
        struct Shape
        {
            const char *name;
            std::size_t charts;
            void (*add)(rd::MeshBuilder &);
        };
        const std::array<Shape, 5> shapes{{
            {"cube", 6, [](rd::MeshBuilder &b) { b.addBox(glm::vec3(0.5f)); }},
            {"box", 6, [](rd::MeshBuilder &b) { b.addBox(glm::vec3(2.0f, 0.5f, 1.0f)); }},
            {"plane", 1, [](rd::MeshBuilder &b) { b.addPlane({4.0f, 4.0f}); }},
            {"sphere", 2 * 8, [](rd::MeshBuilder &b) { b.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), glm::vec3(0.0f), 8, 13); }},
            {"box + sphere + plane", 6 + 2 * 16 + 1,
             [](rd::MeshBuilder &b)
             {
                 b.addBox(glm::vec3(0.5f), glm::vec4(1.0f), glm::vec3(3.0f, 0.0f, 0.0f));
                 b.addSphere(glm::vec3(1.0f, 0.5f, 1.0f));
                 b.addPlane({10.0f, 2.0f});
             }},
        }};
        for (const rd::MeshLayout layout : {rd::MeshLayout::kColored, rd::MeshLayout::kPbr})
            for (const Shape &shape : shapes)
            {
                CAPTURE(shape.name);
                rd::MeshBuilder builder(layout);
                builder.enableLightmapUvs(2, 64);
                shape.add(builder);
                const rd::MeshData data = tests::valueOf(builder.build());
                REQUIRE(data.lightmapUvs.size() == 2 * builder.vertexCount());
                // La disposition choisie ne change pas : l'UV2 est dans son propre flux.
                CHECK(data.attributeSizes.size() == (layout == rd::MeshLayout::kColored ? 3u : 5u));
                const std::vector<glm::vec2> uv2 = pairs(data.lightmapUvs);
                const tests::ChartRaster raster = tests::rasterCharts(uv2, data.indices, 64, 2);
                CHECK(raster.inside);
                CHECK(raster.charts == shape.charts);
                CHECK(raster.minDistance >= 2);
                // Marge au bord : la moitié de packMargin.
                for (const glm::vec2 &uv : uv2)
                {
                    CHECK(uv.x >= 1.0f / 64.0f - 1e-6f);
                    CHECK(uv.y >= 1.0f / 64.0f - 1e-6f);
                    CHECK(uv.x <= 1.0f - 1.0f / 64.0f + 1e-6f);
                    CHECK(uv.y <= 1.0f - 1.0f / 64.0f + 1e-6f);
                }
            }
        // Cube : trois faces par rangée, deux rangées de même hauteur, faces carrées.
        rd::MeshBuilder cube;
        cube.enableLightmapUvs(2, 64).addBox(glm::vec3(1.0f));
        const std::vector<glm::vec2> uv2 = tests::valueOf(cube.lightmapUvs());
        std::vector<float> rows, columns;
        for (std::size_t f = 0; f < 6; ++f)
        {
            const glm::vec2 lo = glm::min(glm::min(uv2[4 * f], uv2[4 * f + 1]), glm::min(uv2[4 * f + 2], uv2[4 * f + 3]));
            const glm::vec2 hi = glm::max(glm::max(uv2[4 * f], uv2[4 * f + 1]), glm::max(uv2[4 * f + 2], uv2[4 * f + 3]));
            CHECK(hi.x - lo.x == doctest::Approx(hi.y - lo.y));
            CHECK(hi.x - lo.x > 0.3f); // presque un tiers
            rows.push_back(std::round(lo.y * 1000.0f));
            columns.push_back(std::round(lo.x * 1000.0f));
        }
        std::sort(rows.begin(), rows.end());
        std::sort(columns.begin(), columns.end());
        CHECK(std::unique(rows.begin(), rows.end()) - rows.begin() == 2);
        CHECK(std::unique(columns.begin(), columns.end()) - columns.begin() == 3);
        // Plan carré : tout le carré, moins la marge.
        rd::MeshBuilder plane;
        plane.enableLightmapUvs(2, 64).addPlane({3.0f, 3.0f});
        const std::vector<glm::vec2> planeUv = tests::valueOf(plane.lightmapUvs());
        for (const glm::vec2 &uv : planeUv)
        {
            CHECK((uv.x == doctest::Approx(1.0f / 64.0f) || uv.x == doctest::Approx(63.0f / 64.0f)));
            CHECK((uv.y == doctest::Approx(1.0f / 64.0f) || uv.y == doctest::Approx(63.0f / 64.0f)));
        }
    }

    TEST_CASE("M10-L7c1 MeshBuilder without enableLightmapUvs: same data as before, no UV2 ; with them, box and plane keep their vertices")
    {
        for (const rd::MeshLayout layout : {rd::MeshLayout::kColored, rd::MeshLayout::kPbr})
        {
            rd::MeshBuilder plain(layout);
            plain.addBox(glm::vec3(0.5f, 1.0f, 2.0f)).addPlane({2.0f, 3.0f}).addSphere(glm::vec3(1.0f));
            const rd::MeshData before = tests::valueOf(plain.build());
            CHECK(before.lightmapUvs.empty());
            CHECK_FALSE(plain.lightmapUvsEnabled());
            CHECK((tests::errorOf(plain.lightmapUvs()) == ErrorCode::kInvalidArgument));
            rd::MeshBuilder withUv2(layout);
            withUv2.enableLightmapUvs().addBox(glm::vec3(0.5f, 1.0f, 2.0f)).addPlane({2.0f, 3.0f});
            const rd::MeshData after = tests::valueOf(withUv2.build());
            rd::MeshBuilder same(layout);
            same.addBox(glm::vec3(0.5f, 1.0f, 2.0f)).addPlane({2.0f, 3.0f});
            const rd::MeshData reference = tests::valueOf(same.build());
            CHECK(after.vertices == reference.vertices);
            CHECK(after.indices == reference.indices);
            CHECK(after.attributeSizes == reference.attributeSizes);
            // Sphère : sommets dédoublés aux bords des bandes, mêmes triangles (mêmes positions, dans le même ordre).
            rd::MeshBuilder sphere(layout), sphereUv2(layout);
            sphere.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), glm::vec3(0.0f), 6, 9);
            sphereUv2.enableLightmapUvs().addSphere(glm::vec3(1.0f), glm::vec4(1.0f), glm::vec3(0.0f), 6, 9);
            REQUIRE(sphere.indexCount() == sphereUv2.indexCount());
            std::multiset<std::tuple<float, float, float>> a, b;
            for (std::size_t i = 0; i < sphere.indexCount(); ++i)
            {
                const glm::vec3 p = sphere.vertices()[sphere.indices()[i]].position;
                const glm::vec3 q = sphereUv2.vertices()[sphereUv2.indices()[i]].position;
                a.insert({p.x, p.y, p.z});
                b.insert({q.x, q.y, q.z});
            }
            CHECK(a == b);
        }
    }

    TEST_CASE("M10-L7c1 MeshBuilder lightmap UVs: given UV2 kept, vertices without UV2 and mixtures refused ; same calls, same UV2")
    {
        rd::MeshBuilder given;
        given.enableLightmapUvs();
        given.addVertex({}, glm::vec2(0.1f, 0.2f));
        given.addVertex({}, glm::vec2(0.9f, 0.2f));
        given.addVertex({}, glm::vec2(0.5f, 0.8f));
        given.addTriangle(0, 1, 2);
        CHECK((tests::valueOf(given.lightmapUvs())[1] == glm::vec2(0.9f, 0.2f)));

        rd::MeshBuilder late; // forme ajoutée avant la demande
        late.addBox(glm::vec3(1.0f)).enableLightmapUvs().addPlane({1.0f, 1.0f});
        CHECK((tests::errorOf(late.build()) == ErrorCode::kInvalidArgument));
        rd::MeshBuilder missing;
        missing.enableLightmapUvs().addBox(glm::vec3(1.0f));
        missing.addVertex({});
        CHECK((tests::errorOf(missing.lightmapUvs()) == ErrorCode::kInvalidArgument));
        rd::MeshBuilder mixed;
        mixed.enableLightmapUvs().addBox(glm::vec3(1.0f));
        mixed.addVertex({}, glm::vec2(0.5f));
        CHECK((tests::errorOf(mixed.lightmapUvs()) == ErrorCode::kInvalidArgument));
        rd::MeshBuilder badMargin;
        badMargin.enableLightmapUvs(0, 64).addPlane({1.0f, 1.0f});
        CHECK((tests::errorOf(badMargin.lightmapUvs()) == ErrorCode::kInvalidArgument));
        rd::MeshBuilder smallAtlas;
        smallAtlas.enableLightmapUvs(4, 8).addPlane({1.0f, 1.0f});
        CHECK((tests::errorOf(smallAtlas.lightmapUvs()) == ErrorCode::kInvalidArgument));

        const auto make = []
        {
            rd::MeshBuilder b;
            b.enableLightmapUvs(3, 128).addSphere(glm::vec3(1.0f, 2.0f, 1.0f)).addBox(glm::vec3(0.3f));
            return tests::valueOf(b.build()).lightmapUvs;
        };
        const std::vector<float> first = make();
        const std::vector<float> second = make();
        REQUIRE(first.size() == second.size());
        CHECK(std::memcmp(first.data(), second.data(), first.size() * sizeof(float)) == 0);
    }
}
