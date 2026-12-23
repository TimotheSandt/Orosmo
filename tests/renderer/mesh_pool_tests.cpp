// G1464 : maillages de même topologie dans les mêmes tampons (`MeshPool`), dessinés ensemble (G1462) avec la même image qu'un par
// un ; places rendues et reprises ; ce qui ne peut pas être partagé garde ses tampons.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/mesh_pool.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <algorithm>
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

    TEST_CASE("G1462 boxes of a pool are drawn together: same picture as one by one")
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

    TEST_CASE(
        "G1462 merged draws follow the scene's programs when the first area light arrives, between two images or in the middle of one")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr Extent2D kSize{64, 64};
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            auto context = rd::RenderContext::create(*gpu.device, tests::repoRoot(__FILE__) / "shaders" / "rhi");
            auto defaults = rd::PbrDefaults::create(*gpu.device);
            REQUIRE(defaults.has_value());
            rd::PbrMaterialDesc desc;
            desc.params.baseColorFactor = {0.9f, 0.6f, 0.3f, 1.0f};
            auto material = rd::PbrMaterial::create(*gpu.device, desc, *defaults);
            REQUIRE(material.has_value());
            rd::MeshPool pool;
            std::vector<rd::Mesh> meshes; // sans programme imposé : ceux de la scène, un par sorte (couleurs, PBR)
            for (int i = 0; i < 48; ++i)
            {
                const float t = static_cast<float>(i) / 48.0f;
                const bool pbr = i % 2 == 1;
                auto data = rd::MeshBuilder(pbr ? rd::MeshLayout::kPbr : rd::MeshLayout::kColored)
                                .addBox(glm::vec3(0.12f + 0.15f * t), {t, 1.0f - t, 0.5f, 1.0f})
                                .build();
                REQUIRE(data.has_value());
                auto mesh = pool.create(*gpu.device, *data);
                REQUIRE(mesh.has_value());
                mesh->setPosition({static_cast<float>(i % 8) * 0.7f - 2.5f, static_cast<float>(i / 8) * 0.7f - 1.8f, 0.4f * t});
                mesh->setRotation({20.0f * t, 50.0f * t, 0.0f});
                if (pbr)
                {
                    mesh->setMaterial(*material);
                }
                meshes.push_back(std::move(*mesh));
            }
            rd::Camera camera;
            camera.setAspect(kSize.width, kSize.height);
            camera.setPosition({0.0f, 0.0f, 6.0f});
            camera.setOrientation({0.0f, 0.0f, -1.0f});
            const TextureHandle out = gpu.target(Format::kRGBA8Unorm, kSize, "output");

            // La première lampe de surface arrive avant le dessin `at` de la deuxième image. Une scène neuve par essai : elle garde ensuite
            // les programmes complets (SceneRenderer::keepAreaLights).
            struct Run
            {
                std::vector<std::vector<std::byte>> pictures;
                std::vector<std::uint32_t> merged;
            };
            const auto run = [&](bool merging, int at)
            {
                Run result;
                auto renderer = rd::SceneRenderer::create(*context);
                REQUIRE(renderer.has_value());
                auto lights = rd::LightManager::create(*gpu.device);
                REQUIRE(lights.has_value());
                lights->setAmbientLight(glm::vec3(1.0f), 0.2f);
                REQUIRE(lights->upload().has_value());
                (*renderer)->setLights(&*lights);
                (*renderer)->setOutputResolution(static_cast<int>(kSize.width), static_cast<int>(kSize.height));
                (*renderer)->setDrawMerging(merging);
                const auto bare = [&]
                {
                    return std::ranges::any_of((*renderer)->shaderDefines(),
                                               [](const rd::Define &define) { return define.first == rd::kNoAreaLightsDefine; });
                };
                for (int image = 0; image < 3; ++image)
                {
                    gpu.run(
                        [&](CommandEncoder &e)
                        {
                            const auto light = [&]
                            {
                                lights->addLight(rd::rectLight({.position = {0.0f, 2.5f, 2.0f},
                                                                .direction = {0.0f, -1.0f, -0.6f},
                                                                .width = 3.0f,
                                                                .height = 1.0f,
                                                                .intensity = 6.0f,
                                                                .range = 12.0f}));
                                REQUIRE(lights->upload().has_value());
                            };
                            CHECK(bare() == (image < 2)); // les programmes de la scène n'ont le calcul qu'après l'arrivée de la lampe
                            if (image == 1 && at < 0)
                            {
                                light();
                            }
                            REQUIRE((*renderer)->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE((*renderer)->setCamera(camera).has_value());
                            for (std::size_t i = 0; i < meshes.size(); ++i)
                            {
                                if (image == 1 && static_cast<int>(i) == at)
                                {
                                    light();
                                }
                                REQUIRE((*renderer)->drawMesh(meshes[i]).has_value());
                            }
                            REQUIRE((*renderer)->endFrame({out, Format::kRGBA8Unorm, kSize}).has_value());
                        });
                    TextureCopy copy;
                    copy.size = {kSize.width, kSize.height, 1};
                    auto bytes = gpu.device->readTexture(out, copy);
                    REQUIRE(bytes.has_value());
                    result.pictures.push_back(std::move(*bytes));
                    result.merged.push_back((*renderer)->mergedDrawCount());
                }
                if (merging && !(*renderer)->drawMerging())
                {
                    result.merged.clear(); // pas de regroupement sur ce pilote
                }
                return result;
            };
            for (const int at : {-1, 0, 20}) // avant l'image ; après beginFrame ; entre deux dessins d'un même groupe
            {
                CAPTURE(at);
                const Run one = run(false, at);
                const Run merged = run(true, at);
                REQUIRE(one.pictures.size() == merged.pictures.size());
                for (std::size_t image = 0; image < one.pictures.size(); ++image)
                {
                    CAPTURE(image);
                    CHECK(one.merged[image] == 0);
                    CHECK(one.pictures[image] == merged.pictures[image]);
                    if (!merged.merged.empty())
                    {
                        // Par sorte, 24 maillages : blocs de 1, 1, 2, 4, 8 et 16 places (dont 8 prises), donc deux groupes de 8. La lampe
                        // au vingtième dessin sépare le bloc de 8 (2 avant, 6 après) : il n'est pas regroupé dans cette image.
                        CHECK(merged.merged[image] == (at == 20 && image == 1 ? 16 : 32));
                    }
                }
                CHECK(one.pictures[0] != one.pictures[1]); // la lampe éclaire, dès l'image où elle arrive
                // Et comme à la suivante, sauf si des dessins étaient déjà enregistrés sans elle (G1420 : ils la voient à l'image d'après).
                CHECK((one.pictures[1] == one.pictures[2]) == (at <= 0));
            }
            CHECK(gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1464 a mesh of a pool and its copy (Mesh::share): updateVertices on either leaves the other alone")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::MeshPool pool;
            const rd::MeshData before = box(0.5f, {1, 1, 1, 1});
            const rd::MeshData data = box(1.0f, {1, 0, 0, 1});
            const std::size_t floats = data.vertices.size();
            const std::vector<float> moved(3, 9.0f);
            std::vector<float> changed = data.vertices;
            std::ranges::copy(moved, changed.begin());
            for (const bool onCopy : {true, false})
            {
                CAPTURE(onCopy);
                auto first = pool.create(*gpu.device, before); // la place voisine
                auto second = pool.create(*gpu.device, before);
                auto third = pool.create(*gpu.device, before);
                auto mesh = pool.create(*gpu.device, data);
                REQUIRE(mesh.has_value());
                CHECK(mesh->vertexOffset() > 0);
                auto copy = mesh->share("copy");
                REQUIRE(copy.has_value());
                CHECK(copy->vertexBuffer() == mesh->vertexBuffer());
                CHECK(copy->vertexOffset() == mesh->vertexOffset());
                rd::Mesh &written = onCopy ? *copy : *mesh;
                const rd::Mesh &other = onCopy ? *mesh : *copy;
                REQUIRE(written.updateVertices(moved).has_value());
                CHECK(readBack(*gpu.device, written, floats) == changed);
                CHECK(readBack(*gpu.device, other, floats) == data.vertices);
                CHECK(readBack(*gpu.device, *third, floats) == before.vertices);
                // Chacun a les siens : une autre écriture ne refait pas de copie.
                const BufferHandle own = written.vertexBuffer();
                REQUIRE(written.updateVertices(moved, 3).has_value());
                CHECK(written.vertexBuffer() == own);
                // Un maillage seul à sa place y écrit sur place.
                const BufferHandle block = third->vertexBuffer();
                REQUIRE(third->updateVertices(moved).has_value());
                CHECK(third->vertexBuffer() == block);
                CHECK(readBack(*gpu.device, other, floats) == data.vertices);
            }
            CHECK(gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1464 a pool given two devices keeps their buffers apart")
    {
        if (std::ranges::count(tests::backendsToRun(), Backend::kVulkan) == 0)
        {
            MESSAGE("needs two Vulkan devices: skipped");
            return;
        }
        Gpu a(Backend::kVulkan);
        Gpu b(Backend::kVulkan);
        REQUIRE(a.device);
        REQUIRE(b.device);
        rd::MeshPool pool;
        const rd::MeshData data = box(1.0f, {1, 0, 0, 1});
        std::vector<rd::Mesh> meshes;
        for (Gpu *gpu : {&a, &b, &a, &b})
        {
            auto mesh = pool.create(*gpu->device, data);
            REQUIRE(mesh.has_value());
            CHECK(readBack(*gpu->device, *mesh, data.vertices.size()) == data.vertices);
            auto bytes = gpu->device->readBuffer(mesh->indexBuffer(), 0, data.indices.size() * sizeof(std::uint32_t));
            REQUIRE(bytes.has_value());
            std::vector<std::uint32_t> indices(data.indices.size());
            std::memcpy(indices.data(), bytes->data(), bytes->size());
            CHECK(indices == data.indices);
            meshes.push_back(std::move(*mesh));
        }
        CHECK(meshes[0].indexBuffer() == meshes[2].indexBuffer()); // toujours partagés sur un même périphérique
        CHECK(meshes[1].indexBuffer() == meshes[3].indexBuffer());
        meshes.clear();
        CHECK(a.device->validationErrorCount() == 0);
        CHECK(b.device->validationErrorCount() == 0);
    }
}
