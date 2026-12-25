// REN-21 (AOV à la demande), REN-41 (transparents sans AOV par défaut), REN-35 (modes de debug, gel du frustum).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/test_support.hpp"

#include <orosmo/renderer/aov.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/debug_view.hpp>
#include <orosmo/renderer/forward_plus.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/render_feature.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/texture.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;

namespace
{
fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

float halfToFloat(std::uint16_t h)
{
    const int exponent = (h >> 10) & 31;
    const float mantissa = static_cast<float>(h & 1023);
    const float sign = (h & 0x8000) != 0 ? -1.0f : 1.0f;
    if (exponent == 0)
    {
        return sign * std::ldexp(mantissa, -24);
    }
    return sign * std::ldexp(1.0f + mantissa / 1024.0f, exponent - 15);
}

rd::MeshData triangle()
{
    rd::MeshData d;
    d.vertices = {-3, -3, -1, 0, 0, 1, 1, 1, 1, 3, -3, -1, 0, 0, 1, 1, 1, 1, 0, 3, -1, 0, 0, 1, 1, 1, 1};
    d.indices = {0, 1, 2};
    d.attributeSizes = {3, 3, 3};
    d.name = "aov.triangle";
    return d;
}

struct AovScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    explicit AovScene(Backend backend) : gpu(backend)
    {
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        renderer->setOutputResolution(8, 8);
    }
    ~AovScene() { renderer.reset(); }

    // Une image : le triangle (programme compilé pour les AOV actifs) vu par `camera`. Un maillage sans programme (matériau
    // PBR) passe par `drawMesh(mesh)`, qui résout le programme de son matériau pour les AOV actifs.
    void frame(rd::Mesh &mesh, rd::Camera &camera, TextureHandle out)
    {
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                auto drawn = mesh.program() != nullptr ? renderer->drawMesh(mesh, camera) : renderer->drawMesh(mesh);
                INFO((drawn ? std::string() : drawn.error().message));
                REQUIRE(drawn.has_value());
                REQUIRE(renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
            });
    }
};
} // namespace

TEST_SUITE("renderer/aov")
{
    TEST_CASE("AOV set, layout, resolve rules and shader macros (CPU)")
    {
        const rd::AovSet set{rd::Aov::kObjectId, rd::Aov::kNormals};
        CHECK(set.count() == 2);
        const rd::AovLayout layout(set);
        CHECK(layout.attachmentCount() == 3);
        CHECK(*layout.index(rd::Aov::kNormals) == 1); // l'ordre est celui de l'énumération, pas de la demande
        CHECK(*layout.index(rd::Aov::kObjectId) == 2);
        CHECK_FALSE(layout.index(rd::Aov::kMotion).has_value());
        const auto formats = layout.colorFormats(Format::kRGBA8Unorm);
        REQUIRE(formats.size() == 3);
        CHECK((formats[1] == Format::kRG16Float));
        CHECK((formats[2] == Format::kR32Uint));
        CHECK(rd::aovShaderDefines({}).empty());
        const auto defines = rd::aovShaderDefines(set);
        REQUIRE(defines.size() == 2);
        CHECK(defines[0].first == "OROSMO_AOV_NORMALS");
        CHECK(defines[0].second == "1");
        // Identifiants jamais moyennés ; normales renormalisées ; profondeur : échantillon le plus proche.
        CHECK((rd::aovResolveRule(rd::Aov::kObjectId) == rd::AovResolve::kNearestNoBlend));
        CHECK((rd::aovResolveRule(rd::Aov::kNormals) == rd::AovResolve::kAverageRenormalized));
        CHECK((rd::aovResolveRule(rd::Aov::kLinearDepth) == rd::AovResolve::kNearestSample));
        CHECK(rd::aovFromName("object-id") == rd::Aov::kObjectId);
        CHECK_FALSE(rd::aovFromName("nope").has_value());
        // G1410 : sans géométrie, la réflectance dit « mat » : une réflexion ne la prend pas pour un miroir.
        CHECK(rd::aovFromName("reflectance") == rd::Aov::kReflectance);
        CHECK((rd::aovInfo(rd::Aov::kReflectance).format == Format::kRGBA8Unorm));
        CHECK(rd::aovInfo(rd::Aov::kReflectance).clear == std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f});
    }

    TEST_CASE("REN-41: a transparent material writes no AOV unless it asks for it")
    {
        const rd::AovSet active{rd::Aov::kMotion, rd::Aov::kNormals, rd::Aov::kObjectId};
        CHECK(rd::aovWrites({rd::BlendMode::kOpaque, {}}, active) == active);
        CHECK(rd::aovWrites({rd::BlendMode::kMask, {}}, active) == active);
        CHECK(rd::aovWrites({rd::BlendMode::kBlend, {}}, active).empty());
        CHECK(rd::aovWrites({rd::BlendMode::kAdditive, {}}, active).empty());
        CHECK(rd::aovWrites({rd::BlendMode::kTransmission, {rd::Aov::kNormals}}, active) == rd::AovSet{rd::Aov::kNormals});
        // Un AOV non actif n'est jamais écrit, même demandé.
        CHECK(rd::aovWrites({rd::BlendMode::kBlend, {rd::Aov::kEmission}}, active).empty());
        // Masques d'écriture du pipeline.
        std::vector<rhi::ColorTargetState> targets;
        rd::aovColorTargets(targets, rd::AovLayout(active), Format::kRGBA8Unorm, {}, 4);
        REQUIRE(targets.size() == 4);
        CHECK((targets[0].writeMask == rhi::ColorWriteMask::kAll));
        for (std::size_t i = 1; i < 4; ++i)
        {
            CHECK((targets[i].writeMask == rhi::ColorWriteMask::kNone));
        }
        // Un programme à une seule sortie n'écrit que la couleur.
        rd::aovColorTargets(targets, rd::AovLayout(active), Format::kRGBA8Unorm, active, 1);
        CHECK((targets[1].writeMask == rhi::ColorWriteMask::kNone));
    }

    TEST_CASE("REN-35: debug view names, LOD colors, frustum freeze (CPU)")
    {
        for (const rd::DebugView v : {rd::DebugView::kNone, rd::DebugView::kNormals, rd::DebugView::kAlbedo, rd::DebugView::kOverdraw,
                                      rd::DebugView::kLod, rd::DebugView::kWireframe, rd::DebugView::kMotion, rd::DebugView::kLightmapUv,
                                      rd::DebugView::kCascades, rd::DebugView::kClusters})
        {
            CHECK(rd::debugViewFromName(rd::debugViewName(v)) == v);
        }
        CHECK_FALSE(rd::debugViewFromName("x").has_value());
        CHECK(rd::lodDebugColor(0) != rd::lodDebugColor(1));
        CHECK(rd::lodDebugColor(0) == rd::lodDebugColor(7));
        const auto viewA = rd::CullView::fromMatrices(glm::mat4(1.0f), glm::mat4(1.0f), 100.0f);
        auto viewB = viewA;
        viewB.eye = {5, 5, 5};
        rd::FrustumFreeze freeze;
        CHECK(freeze.apply(viewB).eye == viewB.eye);
        freeze.freeze(viewA, glm::mat4(1.0f));
        CHECK(freeze.apply(viewB).eye == viewA.eye);
        freeze.unfreeze();
        CHECK(freeze.apply(viewB).eye == viewB.eye);
    }

    TEST_CASE("REN-21: with no AOV requested, the scene target has the color only (nothing extra is allocated)")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program =
                scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");
            scene.frame(*mesh, camera, out);
            CHECK(scene.renderer->sceneTarget().colorCount() == 1);
            CHECK(scene.renderer->activeAovs().empty());
            CHECK(scene.renderer->aovLayout().attachmentCount() == 1);
            CHECK(scene.renderer->aovShaderDefines().empty());
            CHECK_FALSE(scene.renderer->renderGraph().findTexture("scene.motion").valid());
            CHECK_FALSE(scene.renderer->renderGraph().findTexture("scene.aov.normals").valid());
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-21: normals, object id, linear depth and motion are written on demand; transparents write none (REN-41)")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.renderer->declareAov(rd::Aov::kNormals).has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kObjectId).has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kLinearDepth).has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kMotion).has_value());
            const rd::AovLayout layout(scene.renderer->activeAovs());
            auto program =
                scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            mesh->setObjectId(7);
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");

            scene.frame(*mesh, camera, out);
            const rd::RenderTarget &target = scene.renderer->sceneTarget();
            REQUIRE(target.colorCount() == 5);
            const auto id = target.readPixelUInt(*layout.index(rd::Aov::kObjectId), 4, 4);
            REQUIRE(id.has_value());
            CHECK(*id == 7);
            const auto depth = scene.gpu.pixel(target.color(*layout.index(rd::Aov::kLinearDepth)), 4, 4);
            float linear = 0.0f;
            std::memcpy(&linear, depth.data(), 4);
            CHECK(linear == doctest::Approx(1.0f).epsilon(0.01));
            const auto normal = scene.gpu.pixel(target.color(*layout.index(rd::Aov::kNormals)), 4, 4);
            std::uint16_t nx = 0, ny = 0;
            std::memcpy(&nx, normal.data(), 2);
            std::memcpy(&ny, normal.data() + 2, 2);
            CHECK(halfToFloat(nx) == doctest::Approx(0.5f).epsilon(0.01)); // +Z : octEncode = (0.5, 0.5)
            CHECK(halfToFloat(ny) == doctest::Approx(0.5f).epsilon(0.01));
            auto motion = [&]()
            {
                const auto m = scene.gpu.pixel(target.color(*layout.index(rd::Aov::kMotion)), 4, 4);
                std::uint16_t mx = 0;
                std::memcpy(&mx, m.data(), 2);
                return halfToFloat(mx);
            };
            CHECK(std::abs(motion()) < 1e-4f); // première image : aucun mouvement
            scene.frame(*mesh, camera, out);
            CHECK(std::abs(motion()) < 1e-4f);      // caméra et objet immobiles
            camera.setPosition({0.5f, 0.0f, 0.0f}); // la caméra se décale vers +X : la géométrie glisse vers -X à l'écran
            scene.frame(*mesh, camera, out);
            CHECK(motion() < -0.01f);
            // Hors géométrie : valeurs d'effacement (identifiant 0).
            rd::MeshData small = triangle();
            for (std::size_t v = 0; v < 3; ++v)
            {
                small.vertices[v * 9] *= 0.05f;
                small.vertices[v * 9 + 1] *= 0.05f;
            }
            auto tiny = rd::Mesh::create(*scene.gpu.device, small);
            REQUIRE(tiny.has_value());
            tiny->setProgram(*program);
            tiny->setObjectId(9);
            tiny->setAovMaterial({rd::BlendMode::kBlend, {}});
            camera.setPosition({0.0f, 0.0f, 0.0f});
            scene.frame(*tiny, camera, out);
            const auto none = scene.renderer->sceneTarget().readPixelUInt(*layout.index(rd::Aov::kObjectId), 4, 4);
            REQUIRE(none.has_value());
            CHECK(*none == 0); // transparent : n'écrit pas son identifiant
            tiny->setAovMaterial({rd::BlendMode::kBlend, {rd::Aov::kObjectId}});
            scene.frame(*tiny, camera, out);
            const auto asked = scene.renderer->sceneTarget().readPixelUInt(*layout.index(rd::Aov::kObjectId), 4, 4);
            REQUIRE(asked.has_value());
            CHECK(*asked == 9); // demandé explicitement
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-21: the textured variant writes every AOV (motion, id, albedo from the texture); linear depth is right in orthographic")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            for (const rd::Aov aov : {rd::Aov::kMotion, rd::Aov::kObjectId, rd::Aov::kLinearDepth, rd::Aov::kAlbedo})
            {
                REQUIRE(scene.renderer->declareAov(aov).has_value());
            }
            const rd::AovLayout layout(scene.renderer->activeAovs());
            auto defines = scene.renderer->aovShaderDefines();
            defines.emplace_back("OROSMO_TEXTURED", "1");
            // Avant le correctif : `color` inconnu de mesh.frag (albédo) et sorties de mouvement / identifiant absentes du sommet.
            auto program = scene.library->loadGraphics(shaderDir() / "mesh_textured.vert", shaderDir() / "mesh.frag", defines);
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            const std::uint8_t texel[4] = {51, 102, 204, 255};
            rd::TextureInfo info;
            info.filter = rd::FilterMode::kNearest;
            auto texture = rd::Texture::create(*scene.gpu.device, info, std::as_bytes(std::span(texel)));
            REQUIRE(texture.has_value());
            rd::MeshData d;
            d.vertices = {-4, -4, 0, 0, 0, 1, 0, 1, 4, -4, 0, 0, 0, 1, 1, 1, 4, 4, 0, 0, 0, 1, 1, 0, -4, 4, 0, 0, 0, 1, 0, 0};
            d.indices = {0, 1, 2, 0, 2, 3};
            d.attributeSizes = {3, 3, 2};
            d.name = "aov.textured";
            auto mesh = rd::Mesh::create(*scene.gpu.device, d);
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            mesh->setObjectId(11);
            mesh->setPosition({0.0f, 0.0f, -5.0f});
            const rd::TextureBinding binding[] = {{texture->handle(), texture->sampler()}};
            REQUIRE(mesh->setTextures(binding).has_value());
            rd::Camera camera;
            camera.setAspect(8, 8);
            camera.setNearPlane(0.1f);
            camera.setFarPlane(100.0f);
            camera.setOrthographic(8.0f);
            scene.frame(*mesh, camera, scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out"));
            const rd::RenderTarget &target = scene.renderer->sceneTarget();
            const auto id = target.readPixelUInt(*layout.index(rd::Aov::kObjectId), 4, 4);
            REQUIRE(id.has_value());
            CHECK(*id == 11);
            const auto albedo = rgba(scene.gpu.pixel(target.color(*layout.index(rd::Aov::kAlbedo)), 4, 4));
            CHECK(near(albedo[0], 51, 2));
            CHECK(near(albedo[1], 102, 2));
            CHECK(near(albedo[2], 204, 2));
            // Orthographique : gl_FragCoord.w vaut 1 partout ; la distance le long de l'axe de la vue est 5.
            const auto depth = scene.gpu.pixel(target.color(*layout.index(rd::Aov::kLinearDepth)), 4, 4);
            float linear = 0.0f;
            std::memcpy(&linear, depth.data(), 4);
            CHECK(linear == doctest::Approx(5.0f).epsilon(0.01));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-21 (G1215): the material and emission AOVs hold the roughness, metal and emission of a PBR material, or of the draw for "
              "the default program")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.renderer->declareAov(rd::Aov::kMaterial).has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kEmission).has_value());
            const rd::AovLayout layout(scene.renderer->activeAovs());
            struct Surface
            {
                float roughness, metallic, emission[3];
            };
            const auto readSurface = [&]
            {
                const rd::RenderTarget &target = scene.renderer->sceneTarget();
                const auto material = scene.gpu.pixel(target.color(*layout.index(rd::Aov::kMaterial)), 4, 4); // RG8Unorm
                const auto emission = scene.gpu.pixel(target.color(*layout.index(rd::Aov::kEmission)), 4, 4); // RGBA16Float
                Surface s{std::to_integer<int>(material[0]) / 255.0f, std::to_integer<int>(material[1]) / 255.0f, {}};
                for (std::size_t c = 0; c < 3; ++c)
                {
                    std::uint16_t half = 0;
                    std::memcpy(&half, emission.data() + c * 2, 2);
                    s.emission[c] = halfToFloat(half);
                }
                return s;
            };
            const auto expectSurface = [](const Surface &s, float roughness, float metallic, const glm::vec3 &emission)
            {
                CHECK(std::abs(s.roughness - roughness) <= 1.0f / 255.0f); // quantification 8 bits
                CHECK(std::abs(s.metallic - metallic) <= 1.0f / 255.0f);
                for (std::size_t c = 0; c < 3; ++c)
                {
                    CHECK(s.emission[c] == doctest::Approx(emission[c]).epsilon(0.002)); // 0,25 / 0,5 / 1 / 2 : exacts en demi-flottant
                }
            };
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");

            // Matériau PBR (mesh_pbr.frag) : rugosité, métal et émission du matériau ; le maillage n'a pas de programme à lui.
            auto defaults = rd::PbrDefaults::create(*scene.gpu.device);
            REQUIRE(defaults.has_value());
            rd::PbrMaterialDesc desc;
            desc.params.roughness = 0.3f;
            desc.params.metallic = 0.75f;
            desc.params.emissive = {0.25f, 0.5f, 1.0f};
            auto material = rd::PbrMaterial::create(*scene.gpu.device, desc, *defaults);
            REQUIRE(material.has_value());
            auto box = rd::MeshBuilder().addBox({1.0f, 1.0f, 1.0f}).create(*scene.gpu.device);
            REQUIRE(box.has_value());
            box->setMaterial(*material);
            box->setPosition({0.0f, 0.0f, -3.0f});
            scene.frame(*box, camera, out);
            expectSurface(readSurface(), 0.3f, 0.75f, {0.25f, 0.5f, 1.0f});

            // Programme par défaut (mesh.frag) : `Mesh::setSurface` et `Mesh::setGlow` ; sans eux (0,5 ; 0) et pas d'émission.
            auto program =
                scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
            REQUIRE(program.has_value());
            auto triangleMesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(triangleMesh.has_value());
            triangleMesh->setProgram(*program);
            scene.frame(*triangleMesh, camera, out);
            expectSurface(readSurface(), 0.5f, 0.0f, {0.0f, 0.0f, 0.0f});
            triangleMesh->setSurface(0.2f, 0.6f);
            triangleMesh->setGlow({0.125f, 0.5f, 2.0f, 0.0f});
            scene.frame(*triangleMesh, camera, out);
            expectSurface(readSurface(), 0.2f, 0.6f, {0.125f, 0.5f, 2.0f});
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1410: the reflectance AOV holds the square root of F0 and the roughness, of a PBR material or of the draw for the default "
              "program; exactly 0.2 for a dielectric; matte where nothing is drawn")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.renderer->declareAov(rd::Aov::kReflectance).has_value());
            const std::uint32_t index = *rd::AovLayout(scene.renderer->activeAovs()).index(rd::Aov::kReflectance);
            const auto expectReflectance = [&](std::uint32_t x, std::uint32_t y, const glm::vec4 &expected)
            {
                const auto got = rgba(scene.gpu.pixel(scene.renderer->sceneTarget().color(index), x, y));
                for (int c = 0; c < 4; ++c)
                {
                    CAPTURE(c);
                    CHECK(near(got[static_cast<std::size_t>(c)], static_cast<int>(std::lround(expected[c] * 255.0f)), 1));
                }
                return got;
            };
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");
            auto defaults = rd::PbrDefaults::create(*scene.gpu.device);
            REQUIRE(defaults.has_value());
            rd::PbrMaterialDesc desc;
            desc.params.baseColorFactor = {0.25f, 0.5f, 1.0f, 1.0f};
            desc.params.roughness = 0.3f;
            desc.params.metallic = 0.5f;
            auto material = rd::PbrMaterial::create(*scene.gpu.device, desc, *defaults);
            REQUIRE(material.has_value());
            auto box = rd::MeshBuilder().addBox({1.0f, 1.0f, 1.0f}).create(*scene.gpu.device);
            REQUIRE(box.has_value());
            box->setMaterial(*material);
            box->setPosition({0.0f, 0.0f, -3.0f});
            scene.frame(*box, camera, out);
            const auto root = [](float base, float metallic) { return std::sqrt(0.04f + (base - 0.04f) * metallic); };
            expectReflectance(4, 4, {root(0.25f, 0.5f), root(0.5f, 0.5f), root(1.0f, 0.5f), 0.3f});
            expectReflectance(0, 0, {0.0f, 0.0f, 0.0f, 1.0f}); // rien de dessiné

            auto program =
                scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
            REQUIRE(program.has_value());
            auto triangleMesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(triangleMesh.has_value());
            triangleMesh->setProgram(*program);
            scene.frame(*triangleMesh, camera, out);
            CHECK(expectReflectance(4, 4, {0.2f, 0.2f, 0.2f, 0.5f})[0] == 51); // diélectrique : 0,04 au bit près
            triangleMesh->setSurface(0.2f, 1.0f);
            scene.frame(*triangleMesh, camera, out);
            expectReflectance(4, 4, {1.0f, 1.0f, 1.0f, 0.2f}); // métal blanc
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-35: the albedo view of a textured mesh shows its texture; a vertex-colored mesh keeps its colors")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            const std::uint8_t texel[4] = {51, 102, 204, 255};
            rd::TextureInfo info;
            info.filter = rd::FilterMode::kNearest;
            auto texture = rd::Texture::create(*scene.gpu.device, info, std::as_bytes(std::span(texel)));
            REQUIRE(texture.has_value());
            auto texturedProgram =
                scene.library->loadGraphics(shaderDir() / "mesh_textured.vert", shaderDir() / "mesh.frag", {{"OROSMO_TEXTURED", "1"}});
            REQUIRE(texturedProgram.has_value());
            rd::MeshData d;
            // uv (0.9, 0.9) partout : sans la variante texturée, l'albédo serait (0.9, 0.9, 0) (les uv lus comme une couleur).
            d.vertices = {-3, -3, -1, 0, 0, 1, 0.9f, 0.9f, 3, -3, -1, 0, 0, 1, 0.9f, 0.9f, 0, 3, -1, 0, 0, 1, 0.9f, 0.9f};
            d.indices = {0, 1, 2};
            d.attributeSizes = {3, 3, 2};
            d.name = "aov.textured.albedo";
            auto textured = rd::Mesh::create(*scene.gpu.device, d);
            REQUIRE(textured.has_value());
            textured->setProgram(*texturedProgram);
            const rd::TextureBinding binding[] = {{texture->handle(), texture->sampler()}};
            REQUIRE(textured->setTextures(binding).has_value());
            REQUIRE(scene.renderer->setDebugView(rd::DebugView::kAlbedo).has_value());
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");
            scene.frame(*textured, camera, out);
            const auto px = rgba(scene.gpu.pixel(out, 4, 4));
            CHECK(near(px[0], 51, 2));
            CHECK(near(px[1], 102, 2));
            CHECK(near(px[2], 204, 2));
            // Le maillage à couleurs de sommets garde sa variante (couleur du sommet).
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            rd::MeshData colored = triangle();
            for (std::size_t v = 0; v < 3; ++v)
            {
                colored.vertices[v * 9 + 6] = 0.8f;
                colored.vertices[v * 9 + 7] = 0.4f;
                colored.vertices[v * 9 + 8] = 0.2f;
            }
            auto plain = rd::Mesh::create(*scene.gpu.device, colored);
            REQUIRE(plain.has_value());
            plain->setProgram(*program);
            scene.frame(*plain, camera, out);
            const auto vc = rgba(scene.gpu.pixel(out, 4, 4));
            CHECK(near(vc[0], 204, 2));
            CHECK(near(vc[2], 51, 2));
            REQUIRE(scene.renderer->setDebugView(rd::DebugView::kNone).has_value());
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10-L7c1 the uv2 debug view shows the UV2 of the second vertex stream, the same picture on Vulkan and OpenGL ; nothing "
              "changes otherwise")
    {
        // Pas de FOR_EACH_BACKEND (un SUBCASE relance le cas) : les images des deux backends sont gardées pour les comparer.
        std::vector<std::vector<std::array<std::uint8_t, 4>>> pictures;
        for (const Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            // UV2 linéaires dans la position, dans une seule case du damier (u dans [0,51 ; 0,62], v dans [0,26 ; 0,37]) : un
            // dégradé sans bord de case.
            rd::MeshData withUv2 = triangle();
            for (std::size_t v = 0; v < 3; ++v)
            {
                const float x = withUv2.vertices[v * 9], y = withUv2.vertices[v * 9 + 1];
                withUv2.lightmapUvs.insert(withUv2.lightmapUvs.end(),
                                           {0.51f + (x + 3.0f) / 6.0f * 0.11f, 0.26f + (y + 3.0f) / 6.0f * 0.11f});
            }
            auto mesh = rd::Mesh::create(*scene.gpu.device, withUv2);
            REQUIRE(mesh.has_value());
            CHECK(mesh->hasLightmapUvs());
            CHECK(mesh->vertexBuffers().size() == 1); // le second flux n'est pas dans la disposition commune
            mesh->setProgram(*program);
            auto plain = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(plain.has_value());
            CHECK_FALSE(plain->hasLightmapUvs());
            plain->setProgram(*program);
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");
            const auto picture = [&]()
            {
                std::vector<std::array<std::uint8_t, 4>> px;
                for (int y = 0; y < 8; ++y)
                    for (int x = 0; x < 8; ++x)
                        px.push_back(rgba(scene.gpu.pixel(out, x, y)));
                return px;
            };
            // Sans vue de debug : l'UV2 ne change rien à l'image.
            scene.frame(*plain, camera, out);
            const auto before = picture();
            scene.frame(*mesh, camera, out);
            CHECK(picture() == before);

            REQUIRE(scene.renderer->setDebugView(rd::DebugView::kLightmapUv).has_value());
            scene.frame(*mesh, camera, out);
            const auto view = picture();
            // Centre : rouge = u, vert = v, bleu 0,15, case paire (u dans la case 4, v dans la case 2 : facteur 1).
            const auto &center = view[4 * 8 + 4];
            CHECK(center[0] >= 128);
            CHECK(center[0] <= 160);
            CHECK(center[1] >= 64);
            CHECK(center[1] <= 96);
            CHECK(near(center[2], 38, 2));
            CHECK(view[4 * 8 + 7][0] > view[4 * 8 + 0][0]); // u croît avec x
            // Un maillage sans UV2 : le gris violet « pas d'UV2 ».
            scene.frame(*plain, camera, out);
            const auto none = rgba(scene.gpu.pixel(out, 4, 4));
            CHECK(near(none[0], 64, 2));
            CHECK(near(none[1], 26, 2));
            CHECK(near(none[2], 64, 2));
            REQUIRE(scene.renderer->setDebugView(rd::DebugView::kNone).has_value());
            scene.frame(*mesh, camera, out);
            CHECK(picture() == before);
            scene.gpu.expectNoValidationErrors();
            pictures.push_back(view);
        }
        if (pictures.size() == 2)
        {
            int differing = 0;
            for (std::size_t i = 0; i < pictures[0].size(); ++i)
                for (int c = 0; c < 4; ++c)
                    differing += std::abs(int(pictures[0][i][c]) - int(pictures[1][i][c])) > 2 ? 1 : 0;
            CHECK(differing == 0);
        }
    }

    TEST_CASE("REN-21: after a gap in tracking (mesh not drawn), the previous model is the current one: no false motion")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.renderer->declareAov(rd::Aov::kMotion).has_value());
            const rd::AovLayout layout(scene.renderer->activeAovs());
            auto program =
                scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");
            auto motion = [&]()
            {
                const auto m = scene.gpu.pixel(scene.renderer->sceneTarget().color(*layout.index(rd::Aov::kMotion)), 4, 4);
                std::uint16_t mx = 0;
                std::memcpy(&mx, m.data(), 2);
                return halfToFloat(mx);
            };
            scene.frame(*mesh, camera, out);  // suivi à l'image 1, en x = 0
            for (int gap = 0; gap < 2; ++gap) // deux images sans le maillage
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                    });
            }
            mesh->setPosition({0.3f, 0.0f, 0.0f}); // déplacé pendant l'interruption
            scene.frame(*mesh, camera, out);
            CHECK(std::abs(motion()) < 1e-4f); // pas de mouvement depuis la pose d'il y a trois images
            mesh->setPosition({0.0f, 0.0f, 0.0f});
            scene.frame(*mesh, camera, out); // images consécutives : le mouvement est mesuré
            CHECK(motion() < -0.01f);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-21: a feature that requires an AOV adds it to the scene pass")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            struct Wants final : rd::RenderFeature
            {
                std::string name() const override { return "wants.normals"; }
                rd::AovSet requiredAovs() const override { return {rd::Aov::kNormals}; }
                orosmo::core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
                {
                    seen = builder.aov(rd::Aov::kNormals).valid();
                    return {};
                }
                bool seen = false;
            };
            auto added = scene.renderer->addFeature(std::make_unique<Wants>());
            REQUIRE(added.has_value());
            auto program =
                scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            rd::Camera camera;
            camera.setAspect(8, 8);
            scene.frame(*mesh, camera, scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out"));
            CHECK(static_cast<Wants *>(*added)->seen);
            CHECK(scene.renderer->sceneTarget().colorCount() == 2);
            scene.renderer->removeFeature("wants.normals");
            scene.frame(*mesh, camera, scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out2"));
            CHECK(scene.renderer->sceneTarget().colorCount() == 1); // le plugin parti, plus rien n'est alloué
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-35: albedo, overdraw, wireframe and normals views render")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            rd::Camera camera;
            camera.setAspect(8, 8);
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");
            for (const rd::DebugView view :
                 {rd::DebugView::kAlbedo, rd::DebugView::kOverdraw, rd::DebugView::kWireframe, rd::DebugView::kNormals})
            {
                INFO(rd::debugViewName(view));
                REQUIRE(scene.renderer->setDebugView(view).has_value());
                auto program =
                    scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
                REQUIRE(program.has_value());
                rd::MeshData data = triangle();
                for (std::size_t v = 0; v < 3; ++v)
                {
                    data.vertices[v * 9 + 6] = 0.2f;
                    data.vertices[v * 9 + 7] = 0.4f;
                    data.vertices[v * 9 + 8] = 0.8f;
                }
                auto mesh = rd::Mesh::create(*scene.gpu.device, data);
                REQUIRE(mesh.has_value());
                mesh->setProgram(*program);
                scene.frame(*mesh, camera, out);
                const auto px = rgba(scene.gpu.pixel(out, 4, 4));
                if (view == rd::DebugView::kAlbedo)
                {
                    CHECK(near(px[0], 51, 2));
                    CHECK(near(px[2], 204, 2));
                }
                else if (view == rd::DebugView::kOverdraw)
                {
                    CHECK(near(px[0], 32, 2)); // une couche = 1/8
                }
                else if (view == rd::DebugView::kNormals)
                {
                    CHECK(near(px[2], 255, 2)); // +Z : bleu
                }
            }
            REQUIRE(scene.renderer->setDebugView(rd::DebugView::kNone).has_value());
            CHECK(scene.renderer->activeAovs().empty()); // sorti du mode : plus d'AOV
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-21: AOVs stay correct with an HDR (RGBA16F) scene target")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.renderer->setSceneColorFormat(Format::kRGBA16Float).has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kObjectId).has_value());
            const rd::AovLayout layout(scene.renderer->activeAovs());
            auto program =
                scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            mesh->setObjectId(5);
            rd::Camera camera;
            camera.setAspect(8, 8);
            scene.frame(*mesh, camera, scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out"));
            const rd::RenderTarget &target = scene.renderer->sceneTarget();
            CHECK((target.info().colorFormats[0] == Format::kRGBA16Float));
            const auto id = target.readPixelUInt(*layout.index(rd::Aov::kObjectId), 4, 4);
            REQUIRE(id.has_value());
            CHECK(*id == 5);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-21 + REN-04: with forward+ (depth prepass) the AOVs are written once, by the scene pass only")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            // Même condition que ForwardPlusLighting::create : sans la capacité, on passe ; avec, l'activation doit réussir.
            if (!rd::ForwardPlusLighting::supportedBy(scene.gpu->capabilities()))
            {
                MESSAGE("forward+ unsupported on this backend (compute or storage buffer bindings missing)");
                continue;
            }
            auto fp = rd::enableForwardPlus(*scene.renderer, *scene.gpu.device, *scene.library, *scene.pipelines, shaderDir());
            INFO((fp ? std::string() : fp.error().message));
            REQUIRE(fp.has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kObjectId).has_value());
            REQUIRE(scene.renderer->declareAov(rd::Aov::kLinearDepth).has_value());
            const rd::AovLayout layout(scene.renderer->activeAovs());
            auto defines = rd::forwardPlusDefines();
            for (const auto &d : scene.renderer->aovShaderDefines())
            {
                defines.push_back(d);
            }
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", defines);
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangle());
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            mesh->setObjectId(3);
            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight({1, 1, 1}, 1.0f);
            REQUIRE(lights->upload().has_value());
            scene.renderer->setLights(&*lights);
            rd::Camera camera;
            camera.setAspect(8, 8);
            scene.frame(*mesh, camera, scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out"));
            const auto order = scene.renderer->renderGraph().executionOrder();
            CHECK(std::find(order.begin(), order.end(), "depth-prepass") != order.end());
            const rd::RenderTarget &target = scene.renderer->sceneTarget();
            const auto id = target.readPixelUInt(*layout.index(rd::Aov::kObjectId), 4, 4);
            REQUIRE(id.has_value());
            CHECK(*id == 3);
            const auto depth = scene.gpu.pixel(target.color(*layout.index(rd::Aov::kLinearDepth)), 4, 4);
            float linear = 0.0f;
            std::memcpy(&linear, depth.data(), 4);
            CHECK(linear == doctest::Approx(1.0f).epsilon(0.01));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-21 + REN-06: shadow casters are drawn into the shadow atlas only, never into the AOVs of the scene pass")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::ShaderLibraryConfig config;
            config.includeRoots = {shaderDir()};
            rd::ShaderLibrary library(*gpu.device, config);
            rd::PipelineCache pipelines(*gpu.device);
            auto created = rd::SceneRenderer::create(*gpu.device, library, pipelines, {.shaderDirectory = shaderDir()});
            REQUIRE(created.has_value());
            auto renderer = std::move(*created);
            rd::ShadowSettings settings;
            settings.atlasSize = 512;
            settings.cascadeCount = 2;
            settings.cascadeResolution = 256;
            settings.maxDistance = 20.0f;
            auto feature = rd::ShadowFeature::create(*gpu.device, library, pipelines, shaderDir(), settings);
            REQUIRE(feature.has_value());
            auto added = renderer->addFeature(std::move(*feature));
            REQUIRE(added.has_value());
            auto *shadows = static_cast<rd::ShadowFeature *>(*added);
            REQUIRE(renderer->declareAov(rd::Aov::kObjectId).has_value());
            const rd::AovLayout layout(renderer->activeAovs());
            auto l = rd::LightManager::create(*gpu.device);
            REQUIRE(l.has_value());
            rd::Light sun = rd::directionalLight({0, 1, 0}, {1, 1, 1}, 1.0f);
            sun.shadowMode = rd::ShadowMode::kDynamic;
            l->addLight(sun);
            REQUIRE(l->upload().has_value());
            renderer->setLights(&*l);
            shadows->setLights(&*l);
            renderer->setOutputResolution(16, 16);
            auto receiver = shadows->receiverProgramWith(renderer->aovShaderDefines());
            REQUIRE(receiver.has_value());
            auto quad = [&](float x0, float z0, float x1, float z1, float y)
            {
                rd::MeshData d;
                d.vertices = {x0, y, z0, 0, 1, 0, 0.5f, 0.5f, 0.5f, x1, y, z0, 0, 1, 0, 0.5f, 0.5f, 0.5f,
                              x1, y, z1, 0, 1, 0, 0.5f, 0.5f, 0.5f, x0, y, z1, 0, 1, 0, 0.5f, 0.5f, 0.5f};
                d.indices = {0, 1, 2, 0, 2, 3};
                d.attributeSizes = {3, 3, 3};
                d.name = "aov.quad";
                auto m = rd::Mesh::create(*gpu.device, d);
                REQUIRE(m.has_value());
                return std::move(*m);
            };
            rd::Mesh ground = quad(-10, -10, 10, 10, 0.0f);
            rd::Mesh caster = quad(-4, -4, 4, 4, 2.0f);
            ground.setProgram(*receiver);
            ground.setMaterialGroup(shadows->receiverGroup());
            ground.setObjectId(11);
            REQUIRE(shadows->addMeshCaster(caster, {{-4, 2, -4}, {4, 2, 4}}, rd::CasterMobility::kStatic).has_value());
            rd::Camera camera;
            camera.setPosition({0.0f, 10.0f, 0.0f});
            camera.setOrientation({0.0f, -1.0f, 0.0f});
            camera.setUp({0.0f, 0.0f, -1.0f});
            camera.setAspect(16, 16);
            camera.setNearPlane(0.1f);
            camera.setFarPlane(50.0f);
            camera.setOrthographic(20.0f);
            const TextureHandle out = gpu.target(Format::kRGBA8Unorm, {16, 16}, "out");
            gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(renderer->setCamera(camera).has_value());
                    REQUIRE(renderer->drawMesh(ground, camera).has_value());
                    auto r = renderer->endFrame({out, Format::kRGBA8Unorm, {16, 16}});
                    INFO((r ? std::string() : r.error().message));
                    REQUIRE(r.has_value());
                });
            // Sous le caster (ombre) comme ailleurs : l'AOV est celui du sol ; le caster n'écrit rien dans la scène.
            const auto shadowed = renderer->sceneTarget().readPixelUInt(*layout.index(rd::Aov::kObjectId), 8, 8);
            const auto lit = renderer->sceneTarget().readPixelUInt(*layout.index(rd::Aov::kObjectId), 1, 1);
            REQUIRE(shadowed.has_value());
            REQUIRE(lit.has_value());
            CHECK(*shadowed == 11);
            CHECK(*lit == 11);
            gpu.expectNoValidationErrors();
            renderer.reset();
        }
    }

    TEST_CASE(
        "REN-35: the debug view keeps its resources alive until the encoder is submitted (synchronous read between recording and submit)")
    {
        FOR_EACH_BACKEND(backend)
        {
            AovScene scene(backend);
            REQUIRE(scene.gpu.device);
            for (const rd::DebugView view : {rd::DebugView::kNormals, rd::DebugView::kMotion})
            {
                REQUIRE(scene.renderer->setDebugView(view).has_value());
                auto program =
                    scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", scene.renderer->aovShaderDefines());
                REQUIRE(program.has_value());
                auto mesh = rd::Mesh::create(*scene.gpu.device, triangle());
                REQUIRE(mesh.has_value());
                mesh->setProgram(*program);
                rd::Camera camera;
                camera.setAspect(8, 8);
                const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "out");
                const TextureHandle probe = scene.gpu.target(Format::kRGBA8Unorm, {8, 8}, "probe");
                for (int image = 0; image < 4; ++image)
                {
                    scene.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE(scene.renderer->setCamera(camera).has_value());
                            REQUIRE(scene.renderer->drawMesh(*mesh, camera).has_value());
                            REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                            // Soumission synchrone AVANT le submit de cet encodeur (ex. une lecture de statistiques GPU).
                            (void)scene.gpu.pixel(probe, 0, 0);
                            auto other = scene.gpu.device->createCommandEncoder();
                            REQUIRE(scene.gpu.device->submit(std::move(other)).has_value());
                            scene.gpu.device->waitIdle();
                        });
                }
                scene.gpu.expectNoValidationErrors();
            }
        }
    }
}
