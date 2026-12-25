// RHI-02 (lot B4) : couche de scène sur le RHI : caméra, lumières, maillage, rendu de scène avec mise à l'échelle, extensions de fin
// d'image, et parité avec l'image de référence du rendu hérité (docs/BASELINE/reference/). Contexte hors écran.
#include <doctest/doctest.h>

#include "support/test_support.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/render_feature.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <filesystem>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;

namespace
{

// Racine du dépôt déduite de ce fichier (les tests tournent depuis apps/demo : __FILE__ est relatif à ce dossier).
fs::path repoRoot() { return tests::repoRoot(__FILE__); }
fs::path shaderDir() { return repoRoot() / "shaders" / "rhi"; }

struct Scene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;

    explicit Scene(Backend backend) : gpu(backend)
    {
        if (!gpu.device)
        {
            return;
        }
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        renderer = std::move(*created);
    }
    ~Scene()
    {
        renderer.reset(); // le renderer d'abord : il référence la bibliothèque et le cache
    }

    TextureHandle output(std::uint32_t w, std::uint32_t h) { return gpu.target(Format::kRGBA8Unorm, {w, h}, "output"); }
};

// Un triangle plein écran en coordonnées d'écran (z = 0), couleur du sommet donnée, normale +Z.
rd::MeshData triangleData(const std::array<float, 3> &color)
{
    rd::MeshData d;
    // position, normale, couleur
    d.vertices = {-3, -3, -1, 0, 0, 1, color[0], color[1], color[2], //
                  3,  -3, -1, 0, 0, 1, color[0], color[1], color[2], //
                  0,  3,  -1, 0, 0, 1, color[0], color[1], color[2]};
    d.indices = {0, 1, 2};
    d.attributeSizes = {3, 3, 3};
    d.name = "triangle";
    return d;
}

} // namespace

TEST_SUITE("renderer/camera")
{
    TEST_CASE("Camera (REN-02): reverse-Z projections in [0, 1]; data() has the std140 layout; jitter shifts the projection")
    {
        rd::Camera camera;
        camera.setPosition({1.0f, 2.0f, 3.0f});
        camera.setFovDegrees(75.0f);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(1000.0f);
        camera.setAspect(1280, 720);
        const glm::mat4 view = glm::lookAt(glm::vec3(1, 2, 3), glm::vec3(1, 2, 3) + glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
        // Reverse-Z borné : la projection [0, 1] de glm avec les plans échangés.
        const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(75.0f), 1280.0f / 720.0f, 1000.0f, 0.1f);
        CHECK(camera.matrix() == proj * view);
        const rd::CameraData data = camera.data();
        CHECK(data.position[0] == 1.0f);
        CHECK(data.position[2] == 3.0f);
        CHECK(std::memcmp(data.matrix, glm::value_ptr(proj * view), sizeof data.matrix) == 0);

        camera.setJitter({0.01f, -0.02f});
        CHECK(camera.projectionMatrix()[2][0] == doctest::Approx(proj[2][0] - 0.01f)); // w = -z_vue : NDC décalé de +jitter
        CHECK(camera.projectionMatrix()[2][1] == doctest::Approx(proj[2][1] + 0.02f));
        {
            // Un point projeté est décalé de +jitter en NDC (même convention que l'orthographique et les vecteurs de mouvement).
            const glm::vec4 p = camera.projectionMatrix() * glm::vec4(0.3f, -0.2f, -4.0f, 1.0f);
            const glm::vec4 q = proj * glm::vec4(0.3f, -0.2f, -4.0f, 1.0f);
            CHECK(p.x / p.w - q.x / q.w == doctest::Approx(0.01f));
            CHECK(p.y / p.w - q.y / q.w == doctest::Approx(-0.02f));
        }
        camera.setAspect(10, 0); // hauteur nulle : pas de division par zéro
        CHECK(camera.aspect() == 1.0f);

        // Profondeur : 1 au plan proche, 0 au plan lointain (reverse-Z) ; plan lointain infini : profondeur = proche / distance.
        rd::Camera depthCam;
        depthCam.setNearPlane(0.5f);
        depthCam.setFarPlane(100.0f);
        auto depthAt = [&](const rd::Camera &c, float distance)
        {
            const glm::vec4 clip = c.projectionMatrix() * glm::vec4(0.0f, 0.0f, -distance, 1.0f);
            return clip.z / clip.w;
        };
        CHECK(depthAt(depthCam, 0.5f) == doctest::Approx(1.0f));
        CHECK(depthAt(depthCam, 100.0f) == doctest::Approx(0.0f).epsilon(1e-6));
        CHECK(depthAt(depthCam, 10.0f) > depthAt(depthCam, 20.0f)); // le plus proche a la plus grande profondeur
        rd::Camera infinite;                                        // défaut : plan lointain infini
        infinite.setNearPlane(0.5f);
        CHECK_FALSE(std::isfinite(infinite.farPlane()));
        CHECK(depthAt(infinite, 0.5f) == doctest::Approx(1.0f));
        CHECK(depthAt(infinite, 50.0f) == doctest::Approx(0.01f));
        CHECK(depthAt(infinite, 1e7f) > 0.0f); // jamais découpé au loin
        // Orthographique : hauteur visible, aspect, reverse-Z aussi.
        rd::Camera ortho;
        ortho.setAspect(2.0f);
        ortho.setNearPlane(1.0f);
        ortho.setFarPlane(101.0f);
        ortho.setOrthographic(10.0f);
        CHECK((ortho.projection() == rd::Camera::Projection::kOrthographic));
        const glm::vec4 corner = ortho.projectionMatrix() * glm::vec4(10.0f, 5.0f, -1.0f, 1.0f);
        CHECK(corner.x == doctest::Approx(1.0f));
        CHECK(corner.y == doctest::Approx(1.0f));
        CHECK(corner.z == doctest::Approx(1.0f));
        CHECK(depthAt(ortho, 101.0f) == doctest::Approx(0.0f).epsilon(1e-6));
        // Rendu relatif à la caméra : la vue n'a plus de translation, data(true) envoie la position (0, 0, 0).
        const glm::vec4 world = camera.matrix() * glm::vec4(5.0f, 6.0f, 7.0f, 1.0f);
        const glm::vec4 relative = camera.relativeMatrix() * glm::vec4(glm::vec3(5.0f, 6.0f, 7.0f) - camera.position(), 1.0f);
        for (int c = 0; c < 4; ++c)
        {
            CHECK(relative[c] == doctest::Approx(world[c]).epsilon(1e-5));
        }
        CHECK(camera.data(true).position[0] == 0.0f);
    }

    TEST_CASE("Camera: movement and rotation; the pitch cannot go within 10 degrees of the vertical")
    {
        rd::Camera camera;
        camera.moveForward(2.0f);
        CHECK(camera.position().z == doctest::Approx(-2.0f));
        camera.moveRight(1.0f);
        CHECK(camera.position().x == doctest::Approx(1.0f));
        camera.moveUp(0.5f);
        CHECK(camera.position().y == doctest::Approx(0.5f));
        camera.rotateYaw(90.0f);
        CHECK(camera.orientation().x == doctest::Approx(-1.0f).epsilon(1e-4));
        rd::Camera pitch;
        pitch.rotatePitch(45.0f);
        CHECK(pitch.orientation().y > 0.5f);
        const glm::vec3 before = pitch.orientation();
        pitch.rotatePitch(40.0f); // 85° : à moins de 10° de la verticale, refusé
        CHECK(pitch.orientation() == before);
        pitch.rotateRoll(30.0f);
        CHECK(pitch.up() != glm::vec3(0, 1, 0));
    }
}

TEST_SUITE("renderer/light")
{
    TEST_CASE("Light constructors, equality and the GPU layout")
    {
        const rd::Light sun = rd::directionalLight({2, -3, 0.5f}, {1, 0.5f, 0.25f}, 2.0f);
        CHECK((sun.type == rd::LightType::kDirectional));
        CHECK(sun == rd::directionalLight({2, -3, 0.5f}, {1, 0.5f, 0.25f}, 2.0f));
        CHECK_FALSE(sun == rd::directionalLight({2, -3, 0.5f}, {1, 0.5f, 0.25f}, 3.0f));
        CHECK_FALSE(sun == rd::ambientLight({1, 1, 1}, 0.2f));
        CHECK(rd::pointLight({0, 1, 0}, {1, 1, 1}, 1.0f, 0.1f, 0.2f).a == 0.1f);
        CHECK(rd::spotLight({0, 1, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, 0.9f, 0.95f, 0.1f, 0.2f).innerCone == 0.95f);
        CHECK(sizeof(rd::GpuLight) == 112); // REN-42 : 96 + la forme des lumières de surface
        CHECK(sizeof(rd::GpuLightHeader) == 48);
    }

    TEST_CASE("LightManager: upload writes the std430 block; the buffer grows; remove and reset")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            auto created = rd::LightManager::create(*gpu.device, 2);
            REQUIRE(created.has_value());
            rd::LightManager &lights = *created;
            lights.setAmbientLight({1, 0.5f, 0.25f}, 0.2f);
            lights.addLight(rd::directionalLight({2, -3, 0.5f}, {0.99f, 0.76f, 0.81f}, 1.0f));
            REQUIRE(lights.upload().has_value());
            CHECK_FALSE(lights.dirty());
            auto bytes = lights.buffer().read(0, rd::kLightArrayOffset + sizeof(rd::GpuLight)); // REN-42 : table LTC entre les deux
            REQUIRE(bytes.has_value());
            std::int32_t size;
            float ambient[5];
            std::memcpy(&size, bytes->data(), 4);
            std::memcpy(ambient, bytes->data() + 16, 20);
            CHECK(size == 1);
            CHECK(ambient[0] == 1.0f);
            CHECK(ambient[1] == 0.5f);
            CHECK(ambient[2] == 0.25f);
            CHECK(ambient[4] == 0.2f); // AmbientLightStrength à l'offset 32
            std::int32_t type;
            float direction[3];
            float strength;
            std::memcpy(&type, bytes->data() + rd::kLightArrayOffset, 4);
            std::memcpy(direction, bytes->data() + rd::kLightArrayOffset + 32, 12);
            std::memcpy(&strength, bytes->data() + rd::kLightArrayOffset + 60, 4);
            CHECK(type == 2);
            CHECK(direction[1] == -3.0f);
            CHECK(strength == 1.0f);

            const rhi::BufferHandle before = lights.buffer().handle();
            for (int i = 0; i < 10; ++i)
            {
                lights.addLight(rd::ambientLight({1, 1, 1}, 0.1f * static_cast<float>(i)));
            }
            REQUIRE(lights.upload().has_value()); // 11 lumières > capacité 2 : le tampon grandit
            CHECK(lights.buffer().handle() != before);
            CHECK(lights.buffer().size() >= rd::kLightArrayOffset + 11 * sizeof(rd::GpuLight));
            lights.removeLight(0);
            lights.removeLight(rd::ambientLight({1, 1, 1}, 0.1f * 3.0f));
            CHECK(lights.lights().size() == 9);
            lights.removeLight(99); // hors limites : sans effet
            CHECK(lights.lights().size() == 9);
            lights.resetAmbientLight();
            CHECK(lights.ambient().strength == 0.0f);
            CHECK(lights.light(50) == nullptr); // hors limites : aucune exception (CLAUDE.md règle 10)
            CHECK((tests::errorOf(lights.setLight(50, rd::ambientLight({1, 1, 1}, 1.0f))) == ErrorCode::kOutOfRange));
            REQUIRE(lights.upload().has_value());
            CHECK_FALSE(lights.dirty());
            REQUIRE(lights.setLight(0, rd::ambientLight({1, 1, 1}, 0.5f)).has_value());
            CHECK(lights.dirty()); // la seule écriture passe par setLight, qui marque le tampon
            CHECK(lights.light(0)->strength == 0.5f);
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/mesh")
{
    TEST_CASE("Mesh: an index past the last vertex and an update offset that would overflow are refused (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::MeshData bad = triangleData({1, 0, 0});
            bad.indices = {0, 1, 3}; // 3 sommets : l'index 3 n'existe pas
            auto refused = rd::Mesh::create(*gpu.device, bad);
            REQUIRE_FALSE(refused.has_value());
            CHECK((tests::errorOf(refused) == ErrorCode::kOutOfRange));
            auto mesh = rd::Mesh::create(*gpu.device, triangleData({1, 0, 0}));
            REQUIRE(mesh.has_value());
            const std::vector<float> patch{1, 2, 3};
            auto wrapped = mesh->updateVertices(patch, std::numeric_limits<std::size_t>::max() / sizeof(float) + 1); // * 4 reboucle à 0
            REQUIRE_FALSE(wrapped.has_value());
            CHECK((tests::errorOf(wrapped) == ErrorCode::kOutOfRange));
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Mesh: normals follow the model rotation (normal matrix computed per object) (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            // Triangle plein écran de normale +X, tourné de 90° autour de Z : la normale devient +Y, alignée sur la direction de la
            // lumière directionnelle (+Y, convention de mesh.frag : diffuse = dot(normale, direction)). Sans rotation de la normale, la
            // diffuse serait nulle (normale perpendiculaire).
            rd::MeshData data = triangleData({1, 1, 1});
            for (std::size_t v = 0; v < 3; ++v)
            {
                data.vertices[v * 9 + 3] = 1.0f;
                data.vertices[v * 9 + 4] = 0.0f;
                data.vertices[v * 9 + 5] = 0.0f;
            }
            auto mesh = rd::Mesh::create(*scene.gpu.device, data);
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->addLight(rd::directionalLight({0.0f, 1.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, 1.0f));
            REQUIRE(lights->upload().has_value());
            scene.renderer->setLights(&*lights);
            rd::Camera camera;
            camera.setAspect(8, 8);
            camera.setFarPlane(100.0f);
            const TextureHandle out = scene.output(8, 8);
            scene.renderer->setOutputResolution(8, 8);
            auto brightness = [&]()
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        REQUIRE(scene.renderer->drawMesh(*mesh, camera).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                    });
                return static_cast<int>(rgba(scene.gpu.pixel(out, 4, 4))[0]);
            };
            const int sideways = brightness();
            mesh->setRotation({0.0f, 0.0f, 90.0f}); // le triangle reste dans le plan z = -1 vu de face ; seule la normale tourne
            const int facing = brightness();
            CHECK(facing > sideways + 20);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Mesh: vertex layout from attribute sizes, instancing, transform, updates, RAII release")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            {
                rd::MeshData d = triangleData({1, 0, 0});
                d.instances = {0, 0, 1, 1, 0, 0, 1, 2, 2, 0, 0, 1}; // 2 instances de (vec3, vec3)...
                d.instanceAttributeSizes = {3, 3};
                auto mesh = rd::Mesh::create(*gpu.device, d);
                INFO((mesh ? std::string() : mesh.error().message));
                REQUIRE(mesh.has_value());
                REQUIRE(mesh->vertexBuffers().size() == 2);
                CHECK(mesh->vertexBuffers()[0].stride == 36);
                CHECK((mesh->vertexBuffers()[1].stepRate == rhi::VertexStepRate::kInstance));
                REQUIRE(mesh->vertexAttributes().size() == 5);
                CHECK(mesh->vertexAttributes()[2].offset == 24);
                CHECK(mesh->vertexAttributes()[3].location == 3);
                CHECK(mesh->vertexAttributes()[4].offset == 12);
                CHECK(mesh->instanceCount() == 2);
                CHECK(mesh->indexCount() == 3);
                CHECK(mesh->instanced());

                mesh->setPosition({1, 2, 3});
                mesh->setRotation({90, 0, 0});
                mesh->setScale({2, 2, 2});
                glm::mat4 expected(1.0f);
                expected = glm::translate(expected, glm::vec3(1, 2, 3));
                expected = glm::rotate(expected, glm::radians(90.0f), glm::vec3(1, 0, 0));
                expected = glm::rotate(expected, 0.0f, glm::vec3(0, 1, 0));
                expected = glm::rotate(expected, 0.0f, glm::vec3(0, 0, 1));
                expected = glm::scale(expected, glm::vec3(2));
                CHECK(mesh->modelMatrix() == expected);
                REQUIRE(mesh->uploadTransform().has_value());

                const std::vector<float> patch{9, 9, 9};
                CHECK(mesh->updateVertices(patch, 3).has_value());
                CHECK_FALSE(mesh->updateVertices(patch, 1000).has_value());
                CHECK(mesh->updateInstances(patch, 0).has_value());
                rd::Mesh moved = std::move(*mesh);
                CHECK_FALSE(mesh->valid());
                CHECK(moved.valid());
                CHECK(gpu->stats().buffers == 4); // sommets, index, instances, modèle
            }
            CHECK(gpu->stats().buffers == 0);
            CHECK(gpu->stats().bindGroups == 0);

            rd::MeshData wide = triangleData({1, 0, 0});
            wide.attributeSizes = {3, 3, 5};
            CHECK((tests::errorOf(rd::Mesh::create(*gpu.device, wide)) == ErrorCode::kInvalidArgument));
            rd::MeshData ragged = triangleData({1, 0, 0});
            ragged.vertices.pop_back();
            CHECK((tests::errorOf(rd::Mesh::create(*gpu.device, ragged)) == ErrorCode::kInvalidArgument));
            CHECK_FALSE(rd::Mesh::create(*gpu.device, {}).has_value());
            gpu.expectNoValidationErrors();
        }
    }
}

TEST_SUITE("renderer/scene")
{
    TEST_CASE("SceneRenderer: a lit triangle reaches the output; the scene target keeps the render resolution")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangleData({0.5f, 0.25f, 1.0f}));
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);

            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight({1, 1, 1}, 1.0f); // éclairage 1 : couleur du sommet inchangée
            REQUIRE(lights->upload().has_value());
            scene.renderer->setLights(&*lights);

            rd::Camera camera;
            camera.setAspect(8, 8);
            camera.setFarPlane(100.0f);
            const TextureHandle out = scene.output(8, 8);
            scene.renderer->setOutputResolution(8, 8);
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(scene.renderer->setCamera(camera).has_value());
                    auto drawn = scene.renderer->drawMesh(*mesh, camera);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                });
            const auto px = rgba(scene.gpu.pixel(out, 4, 4));
            CHECK(near(px[0], 128));
            CHECK(near(px[1], 64));
            CHECK(near(px[2], 255));
            CHECK(scene.renderer->frameWidth() == 8);
            CHECK(scene.renderer->sceneTarget().colorCount() == 1);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("A63: setRenderIntoOutput draws the scene straight into the output (no upscale pass, same pixels) only when nothing else "
              "needs the scene target")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangleData({0.5f, 0.25f, 1.0f}));
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight({1, 1, 1}, 1.0f);
            REQUIRE(lights->upload().has_value());
            scene.renderer->setLights(&*lights);
            rd::Camera camera;
            camera.setAspect(8, 8);
            camera.setFarPlane(100.0f);
            scene.renderer->setOutputResolution(8, 8);

            auto frame = [&](TextureHandle out)
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        REQUIRE(scene.renderer->drawMesh(*mesh, camera).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                    });
            };
            auto order = [&]() { return scene.renderer->renderGraph().executionOrder(); };
            auto has = [](const std::vector<std::string> &passes, const char *name)
            { return std::find(passes.begin(), passes.end(), name) != passes.end(); };

            CHECK_FALSE(scene.renderer->renderIntoOutput()); // désactivé par défaut
            const TextureHandle copied = scene.output(8, 8);
            frame(copied);
            CHECK_FALSE(scene.renderer->renderedIntoOutput());
            CHECK(has(order(), "upscale"));

            scene.renderer->setRenderIntoOutput(true);
            const TextureHandle direct = scene.output(8, 8);
            frame(direct);
            CHECK(scene.renderer->renderedIntoOutput());
            CHECK_FALSE(has(order(), "upscale"));
            CHECK(has(order(), "scene"));
            for (const auto &[x, y] : {std::pair{4, 4}, std::pair{0, 0}, std::pair{7, 7}, std::pair{2, 5}})
            {
                CHECK(scene.gpu.pixel(direct, x, y) == scene.gpu.pixel(copied, x, y));
            }
            CHECK((tests::errorOf(scene.renderer->saveColorPng("unused.png")) == ErrorCode::kUnsupported)); // cible de scène pas écrite

            // Mise à l'échelle demandée : la copie revient (la scène est plus petite que la sortie).
            scene.renderer->setUpscalingEnabled(true);
            scene.renderer->setRenderScale(0.5f);
            const TextureHandle scaled = scene.output(8, 8);
            frame(scaled);
            CHECK_FALSE(scene.renderer->renderedIntoOutput());
            CHECK(has(order(), "upscale"));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: render scale shrinks the scene target and upscales into the full-size output; modes and passes are extension "
              "points")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangleData({1, 1, 1}));
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight({1, 1, 1}, 1.0f);
            REQUIRE(lights->upload().has_value());
            scene.renderer->setLights(&*lights);
            rd::Camera camera;
            camera.setAspect(16, 16);
            scene.renderer->setOutputResolution(16, 16);
            scene.renderer->setRenderScale(0.5f);
            CHECK(scene.renderer->upscalingEnabled());
            scene.renderer->setRenderScale(2.0f); // refusé : hors de (0, 1]
            CHECK(scene.renderer->renderScale() == 0.5f);

            struct CountingPass final : rd::IPostProcessPass
            {
                int calls = 0;
                std::string name() const noexcept override { return "count"; }
                orosmo::core::Result<> process(rd::FrameContext &, rd::RenderTarget &target) override
                {
                    ++calls;
                    CHECK(target.width() == 8);
                    return {};
                }
            };
            auto pass = std::make_unique<CountingPass>();
            CountingPass *counting = pass.get();
            scene.renderer->addPostProcessPass(std::move(pass));

            struct RecordingMode final : rd::IUpscaleMode
            {
                int calls = 0;
                std::string name() const noexcept override { return "recording"; }
                orosmo::core::Result<> upscale(rd::FrameContext &, const rd::RenderTarget &source,
                                               const rd::UpscaleTarget &destination) override
                {
                    ++calls;
                    CHECK(source.width() == 8);
                    CHECK(destination.size.width == 16);
                    return {};
                }
            };
            auto mode = std::make_unique<RecordingMode>();
            RecordingMode *recording = mode.get();
            scene.renderer->registerUpscaleMode(std::move(mode));
            CHECK(scene.renderer->registeredUpscaleModes().size() == 2);
            CHECK(scene.renderer->activeUpscaleMode() == "bilinear-blit");
            CHECK_FALSE(scene.renderer->setActiveUpscaleMode("unknown"));

            const TextureHandle out = scene.output(16, 16);
            auto frame = [&]()
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        REQUIRE(scene.renderer->drawMesh(*mesh, camera).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {16, 16}}).has_value());
                    });
            };
            frame();
            CHECK(scene.renderer->frameWidth() == 8);
            CHECK(scene.renderer->sceneTarget().width() == 8);
            CHECK(counting->calls == 1);
            CHECK(rgba(scene.gpu.pixel(out, 8, 8))[0] > 0); // la mise à l'échelle bilinéaire a rempli la sortie
            CHECK(scene.renderer->setActiveUpscaleMode("recording"));
            frame();
            CHECK(recording->calls == 1);
            CHECK(counting->calls == 2); // exécutée à chaque image
            scene.renderer->removePostProcessPass("count");
            frame(); // plus appelée : l'objet est détruit, le test ne le relit pas (aucun accès invalide ne doit être signalé par ASan)

            // Revue PR #37 : un post-traitement qui se retire pendant son exécution n'est détruit qu'à la fin de l'image.
            struct SelfRemovingPass final : rd::IPostProcessPass
            {
                rd::SceneRenderer *renderer = nullptr;
                int *calls = nullptr;
                std::string name() const noexcept override { return "self-removing"; }
                orosmo::core::Result<> process(rd::FrameContext &, rd::RenderTarget &) override
                {
                    ++*calls;
                    renderer->removePostProcessPass("self-removing");
                    CHECK(name() == "self-removing"); // l'objet vit encore (ASan)
                    return {};
                }
            };
            int selfCalls = 0;
            auto self = std::make_unique<SelfRemovingPass>();
            self->renderer = scene.renderer.get();
            self->calls = &selfCalls;
            scene.renderer->addPostProcessPass(std::move(self));
            frame();
            CHECK(selfCalls == 1);
            frame();
            CHECK(selfCalls == 1); // retiré à la fin de l'image précédente
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: temporal resources (Halton jitter, history, motion vectors, sampled depth) follow the active modes")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            struct TemporalMode final : rd::IUpscaleMode
            {
                std::string name() const noexcept override { return "temporal"; }
                rd::UpscaleRequirements requirements() const noexcept override { return {.needsJitter = true, .needsHistory = true}; }
                orosmo::core::Result<> upscale(rd::FrameContext &, const rd::RenderTarget &, const rd::UpscaleTarget &) override
                {
                    return {};
                }
            };
            scene.renderer->registerUpscaleMode(std::make_unique<TemporalMode>());
            REQUIRE(scene.renderer->setActiveUpscaleMode("temporal"));
            scene.renderer->setUpscalingEnabled(
                true); // un mode n'est exécuté (et ne reçoit le jitter) que si la mise à l'échelle est active
            scene.renderer->setOutputResolution(8, 4);
            scene.renderer->setMotionVectorsEnabled(true);
            scene.renderer->setDepthAsTextureEnabled(true);
            const TextureHandle out = scene.output(8, 4);
            rd::Camera camera;
            auto frame = [&]()
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 4}}).has_value());
                    });
            };
            frame();
            // Halton(1, 2) = 0,5 -> 0 ; Halton(1, 3) = 1/3 -> -(1/3) / hauteur de rendu.
            CHECK(scene.renderer->cameraJitter().x == doctest::Approx(0.0f));
            CHECK(scene.renderer->cameraJitter().y == doctest::Approx(-(1.0f / 3.0f) / 4.0f));
            CHECK(camera.jitter() == scene.renderer->cameraJitter());
            CHECK(scene.renderer->sceneTarget().colorCount() == 2);
            CHECK((scene.renderer->sceneTarget().info().colorFormats[1] == Format::kRG16Float));
            CHECK(scene.renderer->sceneTarget().info().depthSampled);
            frame();
            CHECK(scene.renderer->cameraJitter().x != 0.0f); // image suivante : Halton(2, 2) = 0,25
            scene.renderer->setCameraJitter({0.0f, 0.0f});   // manuel
            CHECK((scene.renderer->jitterMode() == rd::SceneRenderer::JitterMode::kManual));
            frame();
            CHECK(scene.renderer->cameraJitter() == glm::vec2(0.0f));
            scene.renderer->resetTemporalHistory();
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: misuse is reported, a disabled upscale mode leaves the output alone, unscaled rendering still presents")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            rd::Camera camera;
            auto encoder = scene.gpu->createCommandEncoder();
            CHECK((tests::errorOf(scene.renderer->beginFrame(*encoder)) == ErrorCode::kInvalidArgument)); // pas de résolution
            scene.renderer->setOutputResolution(4, 4);
            const TextureHandle out = scene.output(4, 4);
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangleData({1, 0, 0}));
            REQUIRE(mesh.has_value());
            CHECK((tests::errorOf(scene.renderer->drawMesh(*mesh, camera)) == ErrorCode::kInvalidArgument)); // hors image
            CHECK((tests::errorOf(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}})) == ErrorCode::kInvalidArgument));
            REQUIRE(scene.renderer->beginFrame(*encoder, {.clearColor = {0, 1, 0, 1}}).has_value());
            CHECK((tests::errorOf(scene.renderer->beginFrame(*encoder)) == ErrorCode::kInvalidArgument));    // déjà ouverte
            CHECK((tests::errorOf(scene.renderer->drawMesh(*mesh, camera)) == ErrorCode::kInvalidArgument)); // pas de programme
            REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
            REQUIRE(scene.gpu->submit(std::move(encoder)).has_value());
            CHECK(rgba(scene.gpu.pixel(out, 2, 2))[1] == 255); // sans échelle : la scène est tout de même présentée en 1:1

            REQUIRE(scene.renderer->setActiveUpscaleMode("disabled"));
            CHECK(scene.renderer->activeUpscaleMode() == "disabled");
            const TextureHandle untouched = scene.output(4, 4);
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e).has_value());
                    REQUIRE(scene.renderer->endFrame({untouched, Format::kRGBA8Unorm, {4, 4}}).has_value()); // scale 1 : copie 1:1 de repli
                });
            CHECK(rgba(scene.gpu.pixel(untouched, 2, 2))[3] == 255);
            // Chemin impossible quels que soient les droits du processus : un composant parent est un FICHIER ordinaire.
            tests::TempDir dir("engine_scene_png");
            dir.write("not-a-directory", "x");
            CHECK_FALSE(scene.renderer->saveColorPng(dir.path / "not-a-directory" / "shot.png").has_value());
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: upscale modes are initialized before activation and shut down when replaced; a refusal keeps the active "
              "mode; a mode does not run while upscaling is disabled (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            struct Counting final : rd::IUpscaleMode
            {
                std::string id;
                bool accept = true;
                int inits = 0, shutdowns = 0, runs = 0;
                std::string name() const noexcept override { return id; }
                bool initialize(rhi::Device &) override
                {
                    ++inits;
                    return accept;
                }
                void shutdown() override { ++shutdowns; }
                orosmo::core::Result<> upscale(rd::FrameContext &, const rd::RenderTarget &, const rd::UpscaleTarget &) override
                {
                    ++runs;
                    return {};
                }
            };
            auto first = std::make_unique<Counting>();
            first->id = "first";
            auto broken = std::make_unique<Counting>();
            broken->id = "broken";
            broken->accept = false;
            Counting *a = first.get();
            Counting *b = broken.get();
            scene.renderer->registerUpscaleMode(std::move(first));
            scene.renderer->registerUpscaleMode(std::move(broken));
            REQUIRE(scene.renderer->setActiveUpscaleMode("first"));
            CHECK(a->inits == 1);
            CHECK_FALSE(scene.renderer->setActiveUpscaleMode("broken")); // initialize échoue
            CHECK(b->inits == 1);
            CHECK(scene.renderer->activeUpscaleMode() == "first"); // l'ancien reste actif, pas arrêté
            CHECK(a->shutdowns == 0);

            scene.renderer->setOutputResolution(4, 4);
            const TextureHandle out = scene.output(4, 4);
            auto frame = [&]()
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 1, 1}}).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
                    });
            };
            frame(); // mise à l'échelle désactivée : le mode ne tourne pas, la scène est copiée 1:1
            CHECK(a->runs == 0);
            CHECK(rgba(scene.gpu.pixel(out, 1, 1)) == std::array<std::uint8_t, 4>{0, 0, 255, 255});
            scene.renderer->setUpscalingEnabled(true);
            frame();
            CHECK(a->runs == 1);

            REQUIRE(scene.renderer->setActiveUpscaleMode("bilinear-blit"));
            CHECK(a->shutdowns == 1); // remplacé : arrêté
            REQUIRE(scene.renderer->setActiveUpscaleMode("first"));
            CHECK(a->inits == 2);
            REQUIRE(scene.renderer->setActiveUpscaleMode("disabled"));
            CHECK(a->shutdowns == 2);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: frame generation reads the PREVIOUS image as history, resets it on the first frame, exposes its output; an "
              "unsupported mode is refused (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            struct Recording final : rd::IFrameGenerationMode
            {
                rd::FrameGenerationModeDesc desc{.name = "recording"};
                bool supported = true;
                bool hadPrevious = false;
                bool reset = false;
                std::array<std::uint8_t, 4> previous{};
                rhi::TextureHandle produce;
                int shutdowns = 0;
                const rd::FrameGenerationModeDesc &description() const noexcept override { return desc; }
                bool isSupported(const rhi::Capabilities &) const noexcept override { return supported; }
                bool initialize(rhi::Device &) override { return true; }
                void shutdown() override { ++shutdowns; }
                orosmo::core::Result<> generateFrame(rd::FrameContext &context, const rd::FrameGenerationInput &input,
                                                     rd::FrameGenerationOutput &output) override
                {
                    hadPrevious = !input.previousColor.isNull();
                    reset = input.resetHistory;
                    if (hadPrevious)
                    {
                        auto px = context.device.readTexture(input.previousColor, {.offset = {1, 1, 0}, .size = {1, 1, 1}});
                        REQUIRE(px.has_value());
                        previous = rgba(*px);
                    }
                    output.generatedFrame = produce;
                    return {};
                }
            };
            auto unsupported = std::make_unique<Recording>();
            unsupported->supported = false;
            auto refused = scene.renderer->setFrameGenerationMode(std::move(unsupported));
            REQUIRE_FALSE(refused.has_value());
            CHECK((tests::errorOf(refused) == ErrorCode::kUnsupported));

            auto mode = std::make_unique<Recording>();
            Recording *rec = mode.get();
            rec->produce = scene.output(4, 4);
            REQUIRE(scene.renderer->setFrameGenerationMode(std::move(mode)).has_value());
            auto other = std::make_unique<Recording>();
            other->supported = false;
            CHECK_FALSE(scene.renderer->setFrameGenerationMode(std::move(other)).has_value());
            CHECK(rec->shutdowns == 0); // le mode actif n'a pas été arrêté par le refus

            scene.renderer->setOutputResolution(4, 4);
            const TextureHandle out = scene.output(4, 4);
            auto frame = [&](std::array<float, 4> clear)
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e, {.clearColor = clear}).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
                    });
            };
            frame({1, 0, 0, 1}); // rouge
            CHECK_FALSE(rec->hadPrevious);
            CHECK(rec->reset);
            CHECK(scene.renderer->generatedFrame() == rec->produce);
            frame({0, 1, 0, 1}); // vert : le mode doit voir le rouge de l'image précédente
            REQUIRE(rec->hadPrevious);
            CHECK_FALSE(rec->reset);
            CHECK(rec->previous == std::array<std::uint8_t, 4>{255, 0, 0, 255});
            REQUIRE(scene.renderer->setFrameGenerationMode(nullptr).has_value());
            CHECK(scene.renderer->generatedFrame().isNull());
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: lights selected after beginFrame light the first draw (G99)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangleData({1, 1, 1}));
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight({1, 1, 1}, 1.0f);
            REQUIRE(lights->upload().has_value());
            rd::Camera camera;
            camera.setAspect(4, 4);
            camera.setFarPlane(100.0f);
            const TextureHandle out = scene.output(4, 4);
            scene.renderer->setOutputResolution(4, 4);
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e).has_value());
                    scene.renderer->setLights(&*lights); // comme World::Render : après beginFrame
                    REQUIRE(scene.renderer->setCamera(camera).has_value());
                    REQUIRE(scene.renderer->drawMesh(*mesh, camera).has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
                });
            CHECK(rgba(scene.gpu.pixel(out, 2, 2))[0] > 200); // éclairé dès la première image (l'ambiante nulle donnerait du noir)
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer sends the push constants of the revision that built the pipeline it draws with (fallback after a failed link)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            tests::TempDir dir("engine_scene_push");
            // Même interface que mesh.vert ; le fragment lit sa couleur dans les push constants (premier entier : fil de fer).
            std::ifstream meshVs(shaderDir() / "mesh.vert");
            std::stringstream vs;
            vs << meshVs.rdbuf();
            dir.write("m.vert", vs.str());
            dir.write("m.frag", "#version 450\nlayout(location = 0) in vec3 normal;\nlayout(location = 1) in vec3 "
                                "crntPos;\nlayout(location = 2) in vec3 color;\n"
                                "layout(push_constant) uniform Push { int wire; int pad0; int pad1; int pad2; vec4 tint; } pc;\n"
                                "layout(location = 0) out vec4 FragColor;\nvoid main() { FragColor = pc.tint; }\n");
            auto program = scene.library->loadGraphics(dir.path / "m.vert", dir.path / "m.frag");
            REQUIRE(program.has_value());
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangleData({1, 1, 1}));
            REQUIRE(mesh.has_value());
            mesh->setProgram(*program);
            rd::Camera camera;
            camera.setAspect(4, 4);
            camera.setFarPlane(100.0f);
            const TextureHandle out = scene.output(4, 4);
            scene.renderer->setOutputResolution(4, 4);
            auto drawWithTint = [&](const glm::vec4 &tint)
            {
                std::array<std::byte, 32> push{};
                std::memcpy(push.data() + 16, &tint, 16);
                mesh->setPushConstants(push);
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        REQUIRE(scene.renderer->drawMesh(*mesh, camera).has_value());
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
                    });
                return rgba(scene.gpu.pixel(out, 2, 2));
            };
            CHECK(drawWithTint({1, 0, 0, 1}) == std::array<std::uint8_t, 4>{255, 0, 0, 255});

            // Nouvelle révision : plus de push constants et une interface qui ne se lie plus (vec4 au lieu de vec3).
            dir.write("m.frag", "#version 450\nlayout(location = 0) in vec4 normal;\nlayout(location = 0) out vec4 FragColor;\nvoid main() "
                                "{ FragColor = normal; }\n");
            REQUIRE(scene.library->pollHotReload() == 1);
            CHECK((*program)->reflection().pushConstantSize == 0u);
            // L'ancien pipeline continue ; ses constantes doivent être celles de CE dessin (vert), pas celles du précédent (rouge).
            CHECK(drawWithTint({0, 1, 0, 1}) == std::array<std::uint8_t, 4>{0, 255, 0, 255});
            CHECK(scene.pipelines->lastError().has_value());
        }
    }

    TEST_CASE("G1462 a reloaded program that no longer links: the draws keep their last pipeline, one by one, instead of failing the frame")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            tests::TempDir dir("engine_scene_merge_reload");
            std::ifstream meshVs(shaderDir() / "mesh.vert");
            std::stringstream vs;
            vs << meshVs.rdbuf();
            dir.write("m.vert", vs.str());
            dir.write("m.frag", "#version 450\nlayout(location = 2) in vec3 color;\nlayout(location = 0) out vec4 FragColor;\n"
                                "void main() { FragColor = vec4(color, 1.0); }\n");
            auto program = scene.library->loadGraphics(dir.path / "m.vert", dir.path / "m.frag");
            REQUIRE(program.has_value());
            std::vector<rd::Mesh> meshes;
            for (int i = 0; i < 12; ++i)
            {
                auto mesh = i == 0 ? rd::Mesh::create(*scene.gpu.device, triangleData({0, 1, 0})) : meshes.front().share("copy");
                REQUIRE(mesh.has_value());
                mesh->setProgram(*program);
                meshes.push_back(std::move(*mesh));
            }
            rd::Camera camera;
            camera.setAspect(4, 4);
            camera.setFarPlane(100.0f);
            const TextureHandle out = scene.output(4, 4);
            scene.renderer->setOutputResolution(4, 4);
            const auto draw = [&](std::size_t count)
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        for (std::size_t i = 0; i < count; ++i)
                        {
                            REQUIRE(scene.renderer->drawMesh(meshes[i], camera).has_value());
                        }
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
                    });
                return rgba(scene.gpu.pixel(out, 2, 2));
            };
            const std::array<std::uint8_t, 4> green{0, 255, 0, 255};
            CHECK(draw(1) == green); // trop peu pour regrouper : la variante à table n'existe pas encore
            dir.write("m.frag", "#version 450\nlayout(location = 2) in vec4 color;\nlayout(location = 0) out vec4 FragColor;\n"
                                "void main() { FragColor = color.grba; }\n");
            REQUIRE(scene.library->pollHotReload() == 1);
            CHECK(draw(meshes.size()) == green);
            CHECK(scene.renderer->mergedDrawCount() == 0);
        }
    }

    TEST_CASE(
        "SceneRenderer: the first SUPPORTED mode of a name is chosen; a failing end of frame leaves no stale generated image nor history")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            struct Named final : rd::IUpscaleMode
            {
                bool supported = true;
                int inits = 0;
                std::string name() const noexcept override { return "dup"; }
                bool supports(const rhi::Capabilities &) const noexcept override { return supported; }
                bool initialize(rhi::Device &) override
                {
                    ++inits;
                    return true;
                }
                orosmo::core::Result<> upscale(rd::FrameContext &, const rd::RenderTarget &, const rd::UpscaleTarget &) override
                {
                    return {};
                }
            };
            auto unsupported = std::make_unique<Named>();
            unsupported->supported = false;
            auto supported = std::make_unique<Named>();
            Named *chosen = supported.get();
            scene.renderer->registerUpscaleMode(std::move(unsupported));
            scene.renderer->registerUpscaleMode(std::move(supported));
            REQUIRE(scene.renderer->setActiveUpscaleMode("dup"));
            CHECK(chosen->inits == 1);

            struct Flaky final : rd::IFrameGenerationMode
            {
                rd::FrameGenerationModeDesc desc{.name = "flaky"};
                bool fail = false;
                bool reset = false;
                bool hadPrevious = false;
                rhi::TextureHandle produce;
                const rd::FrameGenerationModeDesc &description() const noexcept override { return desc; }
                bool isSupported(const rhi::Capabilities &) const noexcept override { return true; }
                bool initialize(rhi::Device &) override { return true; }
                void shutdown() override {}
                orosmo::core::Result<> generateFrame(rd::FrameContext &, const rd::FrameGenerationInput &input,
                                                     rd::FrameGenerationOutput &output) override
                {
                    reset = input.resetHistory;
                    hadPrevious = !input.previousColor.isNull();
                    if (fail)
                    {
                        return orosmo::core::makeError(ErrorCode::kUnknown, "flaky");
                    }
                    output.generatedFrame = produce;
                    return {};
                }
            };
            auto mode = std::make_unique<Flaky>();
            Flaky *flaky = mode.get();
            flaky->produce = scene.output(4, 4);
            REQUIRE(scene.renderer->setFrameGenerationMode(std::move(mode)).has_value());
            scene.renderer->setOutputResolution(4, 4);
            const TextureHandle out = scene.output(4, 4);
            auto frame = [&]()
            {
                auto e = scene.gpu->createCommandEncoder();
                REQUIRE(scene.renderer->beginFrame(*e).has_value());
                auto ended = scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}});
                REQUIRE(scene.gpu->submit(std::move(e)).has_value());
                return ended.has_value();
            };
            REQUIRE(frame());
            CHECK_FALSE(scene.renderer->generatedFrame().isNull());
            REQUIRE(frame());
            CHECK(flaky->hadPrevious); // historique écrit à l'image 1
            flaky->fail = true;
            CHECK_FALSE(frame());                             // l'image 3 échoue avant d'écrire l'historique
            CHECK(scene.renderer->generatedFrame().isNull()); // pas le handle d'une image précédente
            flaky->fail = false;
            REQUIRE(frame());
            CHECK_FALSE(flaky->hadPrevious); // l'historique n'a pas été écrit à l'image 3 : pas d'image précédente valide...
            CHECK(flaky->reset);             // ...et une réinitialisation est signalée

            // Échec APRÈS la passe « history » (plugin dont la passe s'exécute ensuite) : la copie a réussi, mais l'image a échoué :
            // l'historique n'est pas publié comme « image précédente ».
            struct LateFailure final : rd::RenderFeature
            {
                bool fail = false;
                std::string name() const override { return "late.failure"; }
                orosmo::core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
                {
                    builder.graph()
                        .addPass("late.failure", rd::PassType::kGeneric, [this](rd::RenderPassContext &) -> orosmo::core::Result<>
                                 { return fail ? orosmo::core::makeError(ErrorCode::kUnknown, "late") : orosmo::core::Result<>{}; })
                        .sideEffect();
                    return {};
                }
            };
            auto late = scene.renderer->addFeature(std::make_unique<LateFailure>());
            REQUIRE(late.has_value());
            auto *lateFailure = static_cast<LateFailure *>(*late);
            REQUIRE(frame());
            REQUIRE(frame());
            CHECK(flaky->hadPrevious);
            lateFailure->fail = true;
            CHECK_FALSE(frame());
            const auto order = scene.renderer->renderGraph().executionOrder();
            CHECK(std::find(order.begin(), order.end(), "history") < std::find(order.begin(), order.end(), "late.failure"));
            lateFailure->fail = false;
            REQUIRE(frame());
            CHECK_FALSE(flaky->hadPrevious);
            CHECK(flaky->reset);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: a mesh drawn twice in one frame keeps both poses; transparents stay out of the depth prepass; the frame "
              "format is the one of beginFrame")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            auto program = scene.library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
            REQUIRE(program.has_value());
            auto quad = [&](const std::array<float, 3> &c)
            {
                rd::MeshData d;
                d.vertices = {-1, -1, 0, 0, 0, 1, c[0], c[1], c[2], 1,  -1, 0, 0, 0, 1, c[0], c[1], c[2],
                              1,  1,  0, 0, 0, 1, c[0], c[1], c[2], -1, 1,  0, 0, 0, 1, c[0], c[1], c[2]};
                d.indices = {0, 1, 2, 0, 2, 3};
                d.attributeSizes = {3, 3, 3};
                auto mesh = rd::Mesh::create(*scene.gpu.device, d);
                REQUIRE(mesh.has_value());
                mesh->setProgram(*program);
                return std::move(*mesh);
            };
            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight({1, 1, 1}, 1.0f);
            REQUIRE(lights->upload().has_value());
            scene.renderer->setLights(&*lights);
            rd::Camera camera;
            camera.setAspect(8, 8);
            camera.setNearPlane(0.1f);
            camera.setFarPlane(100.0f);
            camera.setOrthographic(8.0f); // une unité = un pixel
            scene.renderer->setOutputResolution(8, 8);
            const TextureHandle out = scene.output(8, 8);

            // Un maillage, deux poses dans la même image : chaque dessin garde la sienne (tranche du modèle par dessin).
            auto red = quad({1, 0, 0});
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(scene.renderer->setCamera(camera).has_value());
                    red.setPosition({-2.0f, 0.0f, -5.0f});
                    REQUIRE(scene.renderer->drawMesh(red, camera).has_value());
                    red.setPosition({2.0f, 0.0f, -5.0f});
                    REQUIRE(scene.renderer->drawMesh(red, camera).has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                });
            CHECK(rgba(scene.gpu.pixel(out, 2, 4))[0] > 200); // première pose (x = -2 : colonnes 1 et 2)
            CHECK(rgba(scene.gpu.pixel(out, 5, 4))[0] > 200); // seconde pose (x = 2 : colonnes 5 et 6)
            CHECK(rgba(scene.gpu.pixel(out, 0, 4))[0] < 10);

            // Pré-passe (REN-04) : un transparent n'y écrit pas sa profondeur. Le verre (rouge, devant) est dessiné AVANT l'opaque
            // (vert, derrière) : l'opaque, qui retrouve sa propre profondeur de pré-passe, doit passer. Si la pré-passe avait écrit
            // la profondeur du verre, l'opaque serait caché et le pixel resterait rouge.
            scene.renderer->setDepthPrepass(true);
            auto glass = quad({1, 0, 0});
            glass.setAovMaterial({rd::BlendMode::kBlend, {}});
            glass.setPosition({0.0f, 0.0f, -3.0f});
            auto wall = quad({0, 1, 0});
            wall.setPosition({0.0f, 0.0f, -6.0f});
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(scene.renderer->setCamera(camera).has_value());
                    REQUIRE(scene.renderer->drawMesh(glass, camera).has_value());
                    REQUIRE(scene.renderer->drawMesh(wall, camera).has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                });
            const auto covered = rgba(scene.gpu.pixel(out, 4, 4));
            CHECK(covered[1] > 200);
            CHECK(covered[0] < 10);
            scene.renderer->setDepthPrepass(false);

            // setSceneColorFormat pendant l'image : la cible et les pipelines de CETTE image gardent le format de beginFrame.
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(scene.renderer->setSceneColorFormat(Format::kRGBA16Float).has_value());
                    REQUIRE(scene.renderer->setCamera(camera).has_value());
                    REQUIRE(scene.renderer->drawMesh(wall, camera).has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                });
            CHECK((scene.renderer->sceneTarget().info().colorFormats[0] == Format::kRGBA8Unorm));
            CHECK(rgba(scene.gpu.pixel(out, 4, 4))[1] > 200);
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(scene.renderer->setCamera(camera).has_value());
                    REQUIRE(scene.renderer->drawMesh(wall, camera).has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {8, 8}}).has_value());
                });
            CHECK((scene.renderer->sceneTarget().info().colorFormats[0] == Format::kRGBA16Float)); // appliqué à l'image suivante
            CHECK(rgba(scene.gpu.pixel(out, 4, 4))[1] > 200);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("SceneRenderer: beginFrame is refused while the frame executes (from a draw played by endFrame), then available again")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            scene.renderer->setOutputResolution(4, 4);
            const TextureHandle out = scene.output(4, 4);
            bool refused = false;
            for (int frame = 0; frame < 2; ++frame)
            {
                const bool fail = frame == 0;
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e).has_value());
                        REQUIRE(scene.renderer
                                    ->drawCustom(
                                        [&](CommandEncoder &encoder, rhi::BindGroupHandle) -> orosmo::core::Result<>
                                        {
                                            // Ré-entrée : vider les dessins maintenant invaliderait ce rappel.
                                            refused = !scene.renderer->beginFrame(encoder).has_value();
                                            return fail ? orosmo::core::makeError(ErrorCode::kUnknown, "draw failed")
                                                        : orosmo::core::Result<>{};
                                        })
                                    .has_value());
                        const auto ended = scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}});
                        CHECK(ended.has_value() == !fail);
                    });
                CHECK(refused);
            }
            // Après un échec comme après un succès, le renderer est de nouveau disponible.
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e).has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
                });
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1462 a program freed and another made at the same address in one frame: the mesh is drawn with the new one")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            std::ifstream file(shaderDir() / "mesh.vert");
            std::stringstream vertex;
            vertex << file.rdbuf();
            tests::TempDir dir("engine_scene_program");
            dir.write("m.vert", vertex.str());
            const auto program = [&](const char *name, const char *color)
            {
                dir.write(name, std::string("#version 450\nlayout(location = 0) in vec3 normal;\nlayout(location = 1) in vec3 crntPos;\n"
                                            "layout(location = 2) in vec3 color;\nlayout(location = 9) flat in uint shadowFlags;\n"
                                            "layout(location = 0) out vec4 FragColor;\n"
                                            "void main() { FragColor = vec4(") +
                                    color + ", 1.0) * (1.0 + 1e-6 * abs(normal.x + crntPos.x + color.x + float(shadowFlags))); }\n");
                auto made = scene.library->loadGraphics(dir.path / "m.vert", dir.path / name);
                REQUIRE(made.has_value());
                return *made;
            };
            scene.renderer->setDrawMerging(false); // le regroupement garde les programmes en vie
            auto mesh = rd::Mesh::create(*scene.gpu.device, triangleData({1, 1, 1}));
            REQUIRE(mesh.has_value());
            rd::Camera camera;
            camera.setAspect(4, 4);
            camera.setFarPlane(100.0f);
            const TextureHandle out = scene.output(4, 4);
            scene.renderer->setOutputResolution(4, 4);
            bool reused = false;
            std::vector<std::shared_ptr<rd::ShaderProgram>> others; // à une autre adresse : gardés, pour ne pas la reprendre
            scene.gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(scene.renderer->beginFrame(e).has_value());
                    REQUIRE(scene.renderer->setCamera(camera).has_value());
                    mesh->setProgram(program("red.frag", "1.0, 0.0, 0.0"));
                    const auto address = reinterpret_cast<std::uintptr_t>(mesh->program().get());
                    mesh->setPosition({0.0f, 0.0f, -5.0f}); // derrière
                    REQUIRE(scene.renderer->drawMesh(*mesh).has_value());
                    mesh->setProgram(nullptr); // le maillage en était le seul propriétaire
                    for (int i = 0; i < 16 && !reused; ++i)
                    {
                        others.push_back(program("green.frag", "0.0, 1.0, 0.0"));
                        reused = reinterpret_cast<std::uintptr_t>(others.back().get()) == address;
                    }
                    mesh->setProgram(others.back());
                    mesh->setPosition({0.0f, 0.0f, 0.0f});
                    REQUIRE(scene.renderer->drawMesh(*mesh).has_value());
                    REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {4, 4}}).has_value());
                });
            if (!reused)
            {
                MESSAGE("the allocator did not give the address again: nothing proven here");
            }
            CHECK(rgba(scene.gpu.pixel(out, 2, 2)) == std::array<std::uint8_t, 4>{0, 255, 0, 255});
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "G1483 draws out of the camera's view are dropped: same picture to the byte, plugins keep the whole geometry; a moved vertex, "
        "an unknown box or a shader of the game are never dropped")
    {
        // Plugin qui rejoue la géométrie : il doit la recevoir entière.
        struct Replayer final : rd::RenderFeature
        {
            std::string name() const override { return "replayer"; }
            bool wantsSceneGeometry() const noexcept override { return true; }
            orosmo::core::Result<> declarePasses(rd::RenderGraphBuilder &builder) override
            {
                builder.graph()
                    .addPass("replay", rd::PassType::kGeneric,
                             [this](rd::RenderPassContext &ctx) -> orosmo::core::Result<>
                             {
                                 draws = ctx.frame()->geometry != nullptr ? ctx.frame()->geometry->size() : 0;
                                 return {};
                             })
                    .sideEffect();
                return {};
            }
            std::size_t draws = 0;
        };
        FOR_EACH_BACKEND(backend)
        {
            constexpr int kSide = 48;
            Scene scene(backend);
            REQUIRE(scene.gpu.device);
            auto added = scene.renderer->addFeature(std::make_unique<Replayer>());
            REQUIRE(added.has_value());
            const auto *replayer = static_cast<const Replayer *>(*added);
            auto lights = rd::LightManager::create(*scene.gpu.device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight(glm::vec3(1.0f), 0.5f);
            lights->addLight(rd::directionalLight({.direction = {0.3f, -1.0f, -0.5f}, .color = glm::vec3(1.0f), .intensity = 0.5f}));
            REQUIRE(lights->upload().has_value());
            scene.renderer->setLights(&*lights);
            scene.renderer->setOutputResolution(kSide, kSide);
            const TextureHandle out = scene.output(kSide, kSide);
            auto data = rd::MeshBuilder(rd::MeshLayout::kColored).addBox(glm::vec3(0.4f), {0.9f, 0.5f, 0.2f, 1.0f}).build();
            REQUIRE(data.has_value());
            auto box = rd::Mesh::create(*scene.gpu.device, *data);
            REQUIRE(box.has_value());
            // Un cercle autour de la caméra : devant, à cheval sur les bords, sur les côtés, derrière.
            constexpr int kCount = 48;
            const auto placeOn = [](rd::Mesh &mesh, int i)
            {
                const float angle = 2.0f * glm::pi<float>() * static_cast<float>(i) / static_cast<float>(kCount);
                mesh.setPosition({5.0f * std::sin(angle), 0.8f * std::sin(5.0f * angle), -5.0f * std::cos(angle)});
                mesh.setRotation({0.0f, 40.0f * static_cast<float>(i), 15.0f});
            };
            rd::Camera camera;
            camera.setAspect(kSide, kSide);
            camera.setPosition({0.0f, 0.0f, 0.0f});
            camera.setOrientation({0.0f, 0.0f, -1.0f});
            const auto picture = [&](bool culling, rd::Mesh *extra = nullptr)
            {
                scene.renderer->setFrustumCulling(culling);
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        REQUIRE(scene.renderer->setCamera(camera).has_value());
                        for (int i = 0; i < kCount; ++i)
                        {
                            placeOn(*box, i);
                            REQUIRE(scene.renderer->drawMesh(*box).has_value());
                        }
                        if (extra != nullptr)
                        {
                            REQUIRE(scene.renderer->drawMesh(*extra).has_value());
                        }
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {kSide, kSide}}).has_value());
                    });
                auto bytes = scene.gpu->readTexture(out);
                REQUIRE(bytes.has_value());
                return *bytes;
            };
            CHECK(scene.renderer->frustumCulling()); // allumé par défaut
            for (const bool merging : {true, false})
            {
                for (const bool prepass : {false, true})
                {
                    for (const bool relative : {false, true})
                    {
                        CAPTURE(merging);
                        CAPTURE(prepass);
                        CAPTURE(relative);
                        scene.renderer->setDrawMerging(merging);
                        scene.renderer->setDepthPrepass(prepass);
                        scene.renderer->setCameraRelative(relative);
                        const auto whole = picture(false);
                        CHECK(scene.renderer->culledDrawCount() == 0);
                        const auto culled = picture(true);
                        CHECK(scene.renderer->culledDrawCount() > kCount / 2); // champ de 45 à 60 degrés : au moins la moitié est dehors
                        CHECK(scene.renderer->culledDrawCount() < kCount);
                        CHECK(replayer->draws == kCount);
                        CHECK((whole == culled));
                        CHECK(std::ranges::count_if(whole, [](std::byte b) { return b != std::byte{0}; }) > kSide * kSide + 200);
                    }
                }
            }
            scene.renderer->setCameraRelative(false);
            const auto plain = picture(true);
            const std::uint32_t dropped = scene.renderer->culledDrawCount();

            // Sommets réécrits devant la caméra, la boîte de `create` est derrière : inconnue, donc dessiné.
            auto moved = rd::Mesh::create(*scene.gpu.device, *data);
            REQUIRE(moved.has_value());
            moved->setPosition({0.0f, 0.0f, 20.0f});
            const auto behind = picture(true, &*moved);
            CHECK((behind == plain));
            CHECK(scene.renderer->culledDrawCount() == dropped + 1);
            std::vector<float> vertices = data->vertices;
            const std::size_t stride = vertices.size() / 24;
            for (std::size_t v = 0; v < vertices.size(); v += stride)
            {
                vertices[v + 2] -= 23.0f;
            }
            REQUIRE(moved->updateVertices(vertices).has_value());
            const auto rewritten = picture(true, &*moved);
            CHECK_FALSE((rewritten == plain));
            CHECK(scene.renderer->culledDrawCount() == dropped);
            // Sa boîte donnée, il est de nouveau écarté quand elle est dehors.
            moved->setDeformedBounds({{-0.4f, -0.4f, -23.4f}, {0.4f, 0.4f, -22.6f}});
            CHECK((picture(true, &*moved) == rewritten));
            moved->setPosition({0.0f, 0.0f, 60.0f});
            CHECK((picture(true, &*moved) == plain));
            CHECK(scene.renderer->culledDrawCount() == dropped + 1);

            // Vertex shader du jeu qui déplace ses sommets de derrière la caméra à devant : jamais écarté.
            tests::TempDir dir("g1483");
            std::ifstream source(shaderDir() / "mesh.vert");
            std::stringstream text;
            text << source.rdbuf();
            std::string shader = text.str();
            const std::string line = "crntPos = vec3(model.model * vec4(aPos, 1.0f));";
            const std::size_t at = shader.find(line);
            REQUIRE(at != std::string::npos);
            shader.replace(at, line.size(), "crntPos = vec3(model.model * vec4(aPos, 1.0f)) - vec3(0.0f, 0.0f, 23.0f);");
            std::ofstream(dir.path / "mesh.vert") << shader;
            auto program = scene.library->loadGraphics(dir.path / "mesh.vert", shaderDir() / "mesh.frag");
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            auto own = rd::Mesh::create(*scene.gpu.device, *data);
            REQUIRE(own.has_value());
            own->setPosition({0.0f, 0.0f, 20.0f});
            own->setProgram(*program);
            CHECK_FALSE((picture(true, &*own) == plain));
            CHECK(scene.renderer->culledDrawCount() == dropped);
            scene.gpu.expectNoValidationErrors();
        }
    }
}
