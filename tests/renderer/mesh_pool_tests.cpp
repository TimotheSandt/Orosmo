// G1464 : maillages de même topologie dans les mêmes tampons (`MeshPool`), dessinés en un seul appel (G1462) avec la même image qu'un par
// un ; places rendues et reprises ; ce qui ne peut pas être partagé garde ses tampons.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/mesh_pool.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <cstring>
#include <memory>
#include <optional>
#include <vector>

namespace rd = orosmo::renderer;

namespace
{

rd::MeshData box(float half, const glm::vec4 &color)
{
    auto data = rd::MeshBuilder(rd::MeshLayout::kColored).addBox(glm::vec3(half), color).build();
    REQUIRE(data.has_value());
    return *data;
}

std::vector<float> readBack(Device &device, const rd::Mesh &mesh, std::size_t floats)
{
    const std::uint64_t first = static_cast<std::uint64_t>(mesh.vertexOffset()) * mesh.vertexBuffers()[0].stride;
    auto bytes = device.readBuffer(mesh.vertexBuffer(), first, floats * sizeof(float));
    REQUIRE(bytes.has_value());
    std::vector<float> out(floats);
    std::memcpy(out.data(), bytes->data(), bytes->size());
    return out;
}

} // namespace

TEST_SUITE("renderer/mesh-pool")
{
    TEST_CASE("G1464 boxes share an index buffer and blocks of vertices; each keeps its own; a freed place is taken again")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            std::vector<rd::Mesh> meshes;
            std::vector<rd::MeshData> data;
            {
                rd::MeshPool pool;
                for (int i = 0; i < 10; ++i)
                {
                    data.push_back(box(0.1f + 0.1f * static_cast<float>(i), glm::vec4(0.1f * static_cast<float>(i), 0.5f, 0.2f, 1.0f)));
                    auto mesh = pool.create(*gpu.device, data.back());
                    REQUIRE(mesh.has_value());
                    CHECK(mesh->staticVertices());
                    CHECK(mesh->localBounds().max.x == doctest::Approx(0.1f + 0.1f * static_cast<float>(i)));
                    CHECK(mesh->vertexBufferSize() == data.back().vertices.size() * sizeof(float));
                    meshes.push_back(std::move(*mesh));
                }
                for (const rd::Mesh &mesh : meshes)
                {
                    CHECK(mesh.indexBuffer() == meshes[0].indexBuffer());
                }
                CHECK(meshes[8].vertexBuffer() == meshes[9].vertexBuffer()); // blocs de 1, 1, 2, 4 puis 8 places
                CHECK(meshes[9].vertexOffset() == 24);
                // Place rendue, puis reprise.
                meshes[8].reset();
                data[8] = box(3.0f, glm::vec4(1.0f));
                auto again = pool.create(*gpu.device, data[8]);
                REQUIRE(again.has_value());
                CHECK(again->vertexBuffer() == meshes[9].vertexBuffer());
                CHECK(again->vertexOffset() == 0);
                meshes[8] = std::move(*again);
                // Une autre topologie, un index hors des sommets, un second flux d'UV2.
                auto sphere = rd::MeshBuilder(rd::MeshLayout::kColored).addSphere(glm::vec3(1.0f)).build();
                REQUIRE(sphere.has_value());
                auto other = pool.create(*gpu.device, *sphere);
                REQUIRE(other.has_value());
                CHECK(other->indexBuffer() != meshes[0].indexBuffer());
                rd::MeshData wrong = data[0];
                wrong.indices.back() = 1000;
                CHECK_FALSE(pool.create(*gpu.device, wrong).has_value());
                auto builder = rd::MeshBuilder(rd::MeshLayout::kColored);
                builder.enableLightmapUvs();
                auto lit = builder.addBox(glm::vec3(0.5f)).build();
                REQUIRE(lit.has_value());
                auto own = pool.create(*gpu.device, *lit);
                REQUIRE(own.has_value());
                CHECK(own->vertexOffset() == 0);
                CHECK(own->indexBuffer() != meshes[0].indexBuffer());
            }
            // La réserve est partie : les maillages restent valides, chacun avec ses sommets ; en réécrire un ne touche pas son voisin.
            const std::vector<float> moved(3, 7.0f);
            REQUIRE(meshes[9].updateVertices(moved).has_value());
            CHECK_FALSE(meshes[9].updateVertices(moved, data[9].vertices.size() - 1).has_value());
            data[9].vertices[0] = data[9].vertices[1] = data[9].vertices[2] = 7.0f;
            for (std::size_t i = 0; i < meshes.size(); ++i)
            {
                CAPTURE(i);
                CHECK(readBack(*gpu.device, meshes[i], data[i].vertices.size()) == data[i].vertices);
            }
            meshes.clear();
            CHECK(gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1462 boxes of a pool are drawn in one call: same picture as one by one")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr Extent2D kSize{64, 64};
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            auto context = rd::RenderContext::create(*gpu.device, tests::repoRoot(__FILE__) / "shaders" / "rhi");
            auto renderer = rd::SceneRenderer::create(*context);
            REQUIRE(renderer.has_value());
            auto lights = rd::LightManager::create(*gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight(glm::vec3(1.0f), 0.4f);
            lights->addLight(rd::directionalLight({.direction = {0.3f, -1.0f, -0.5f}, .color = glm::vec3(1.0f), .intensity = 0.6f}));
            REQUIRE(lights->upload().has_value());
            (*renderer)->setLights(&*lights);
            (*renderer)->setOutputResolution(static_cast<int>(kSize.width), static_cast<int>(kSize.height));
            rd::Camera camera;
            camera.setAspect(kSize.width, kSize.height);
            camera.setPosition({0.0f, 0.0f, 6.0f});
            camera.setOrientation({0.0f, 0.0f, -1.0f});
            rd::MeshPool pool;
            std::vector<rd::Mesh> meshes;
            for (int i = 0; i < 32; ++i)
            {
                const float t = static_cast<float>(i) / 32.0f;
                auto mesh = pool.create(*gpu.device, box(0.15f + 0.2f * t, glm::vec4(t, 1.0f - t, 0.5f, 1.0f)));
                REQUIRE(mesh.has_value());
                mesh->setPosition({static_cast<float>(i % 8) * 0.7f - 2.5f, static_cast<float>(i / 8) * 0.9f - 1.4f, 0.4f * t});
                mesh->setRotation({20.0f * t, 50.0f * t, 0.0f});
                meshes.push_back(std::move(*mesh));
            }
            meshes[20].setScale({-1.0f, 1.0f, 1.0f}); // miroir : autre sens des faces, donc autre pipeline
            const TextureHandle out = gpu.target(Format::kRGBA8Unorm, kSize, "output");
            const auto picture = [&](bool merged)
            {
                (*renderer)->setDrawMerging(merged);
                gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE((*renderer)->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        REQUIRE((*renderer)->setCamera(camera).has_value());
                        for (rd::Mesh &mesh : meshes)
                        {
                            REQUIRE((*renderer)->drawMesh(mesh).has_value());
                        }
                        REQUIRE((*renderer)->endFrame({out, Format::kRGBA8Unorm, kSize}).has_value());
                    });
                TextureCopy copy;
                copy.size = {kSize.width, kSize.height, 1};
                auto bytes = gpu.device->readTexture(out, copy);
                REQUIRE(bytes.has_value());
                return *bytes;
            };
            const auto one = picture(false);
            CHECK((*renderer)->mergedDrawCount() == 0);
            const auto merged = picture(true);
            if ((*renderer)->drawMerging())
            {
                CHECK((*renderer)->mergedDrawCount() == 23); // blocs de 8 et de 16 places, moins le miroir
            }
            CHECK(one == merged);
            // Mode de debug : programme remplacé, dessins un par un, sans erreur.
            REQUIRE((*renderer)->setDebugView(rd::DebugView::kAlbedo).has_value());
            (void)picture(true);
            CHECK((*renderer)->mergedDrawCount() == 0);
            CHECK(gpu.device->validationErrorCount() == 0);
        }
    }
}
