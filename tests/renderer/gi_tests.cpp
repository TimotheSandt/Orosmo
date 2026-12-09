// REN-15 (M10 L6) : éclairage global par sondes (GiFeature), suite GPU « renderer/gi/gpu » (les références CPU sont dans
// probe_volume_tests.cpp). Sur chaque backend (Vulkan, OpenGL), validation à 0 :
//   - boîte de Cornell simplifiée (mur rouge à gauche, vert à droite, lumière ponctuelle) : avec la grille, le sol près du mur
//     rouge rougit et celui près du mur vert verdit, sans elle non ; désactivé ou sans grille, l'image ne change pas ; la grille lue
//     sur le GPU, encodée puis rechargée sans capture donne la même image (format de L7) ;
//   - mur épais entre une pièce éclairée par un objet lumineux (émission captée) et une pièce noire : rien ne fuit à travers ;
//   - sonde de reflet : une sphère miroir (PBR, IBL bleue) reflète la pièce orange et non le ciel ;
//   - coût GPU des passes (minuteries du Profiler) pour un budget donné.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/assets/render_model.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

constexpr std::uint32_t kSize = 64;

// Retire le fournisseur de minuteries GPU du Profiler global (et ses requêtes en vol) à la sortie du test, même sur un
// REQUIRE qui échoue : le fournisseur local est détruit juste après (modèle : tests/core/profiler_gpu_timer_tests.cpp).
struct GpuTimerFactoryGuard
{
    const core::IGpuTimerFactory *previous = core::Profiler::GetGpuTimerFactory();
    GpuTimerFactoryGuard() = default;
    GpuTimerFactoryGuard(const GpuTimerFactoryGuard &) = delete;
    GpuTimerFactoryGuard &operator=(const GpuTimerFactoryGuard &) = delete;
    ~GpuTimerFactoryGuard()
    {
        core::Profiler::ClearGpuQueries();
        core::Profiler::SetGpuTimerFactory(previous);
    }
};

// Pavé (faces vers l'extérieur, sens anti-horaire) : un mur, un sol ou un objet, couleur par sommet (mesh.vert).
rd::MeshData box(const glm::vec3 &center, const glm::vec3 &half, const glm::vec3 &color, const std::string &name)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = name;
    const glm::vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int a = 0; a < 3; ++a)
    {
        for (const float sign : {-1.0f, 1.0f})
        {
            const glm::vec3 n = axes[a] * sign;
            const glm::vec3 u = axes[(a + 1) % 3];
            const glm::vec3 v = axes[(a + 2) % 3] * sign; // u × v = n
            const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
            for (const glm::vec2 c : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)})
            {
                const glm::vec3 p = center + (n + u * c.x + v * c.y) * half;
                d.vertices.insert(d.vertices.end(), {p.x, p.y, p.z, n.x, n.y, n.z, color.r, color.g, color.b});
            }
            d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    return d;
}

struct GiScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::optional<rd::LightManager> lights;
    std::unique_ptr<rd::PbrShaderCache> shaders;
    std::shared_ptr<rd::PbrDefaults> defaults;
    std::unique_ptr<as::TextureCache> textures;
    std::vector<std::unique_ptr<rd::Mesh>> meshes;
    std::vector<as::RenderModel *> models;
    rd::GiFeature *gi = nullptr;
    rd::Camera camera;

    explicit GiScene(Backend backend) : gpu(backend, {kSize, kSize})
    {
        if (!gpu.device)
        {
            return;
        }
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        renderer->setOutputResolution(kSize, kSize);
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights.emplace(std::move(*l));
        lights->setAmbientLight(glm::vec3(1.0f), 0.0f);
        REQUIRE(lights->upload().has_value());
        renderer->setLights(&*lights);
        camera.setAspect(kSize, kSize);
        camera.setFovDegrees(90.0f);
    }
    ~GiScene()
    {
        models.clear();
        renderer.reset();
    }

    rd::Mesh &add(const rd::MeshData &data)
    {
        auto mesh = rd::Mesh::create(*gpu.device, data);
        INFO((mesh ? std::string() : mesh.error().message));
        REQUIRE(mesh.has_value());
        meshes.push_back(std::make_unique<rd::Mesh>(std::move(*mesh)));
        return *meshes.back();
    }

    rd::GiFeature &addGi(const rd::GiSettings &settings)
    {
        auto feature = rd::GiFeature::create(*gpu.device, *library, *pipelines, shaderDir(), settings);
        INFO((feature ? std::string() : feature.error().message));
        REQUIRE(feature.has_value());
        auto added = renderer->addFeature(std::move(*feature));
        INFO((added ? std::string() : added.error().message));
        REQUIRE(added.has_value());
        gi = static_cast<rd::GiFeature *>(*added);
        return *gi;
    }

    void removeGi()
    {
        renderer->removeFeature(rd::GiFeature::kName);
        gi = nullptr;
    }

    TextureHandle render(int frames = 1, Extent2D size = {kSize, kSize})
    {
        const TextureHandle out = gpu.target(Format::kRGBA8Unorm, size, "gi.output");
        for (int i = 0; i < frames; ++i)
        {
            gpu.run(
                [&](CommandEncoder &e)
                {
                    REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                    REQUIRE(renderer->setCamera(camera).has_value());
                    for (const auto &mesh : meshes)
                    {
                        auto drawn = renderer->drawMesh(*mesh);
                        INFO((drawn ? std::string() : drawn.error().message));
                        REQUIRE(drawn.has_value());
                    }
                    for (as::RenderModel *model : models)
                    {
                        auto drawn = model->draw(*renderer, camera);
                        INFO((drawn ? std::string() : drawn.error().message));
                        REQUIRE(drawn.has_value());
                    }
                    auto ended = renderer->endFrame({out, Format::kRGBA8Unorm, size});
                    INFO((ended ? std::string() : ended.error().message));
                    REQUIRE(ended.has_value());
                });
        }
        return out;
    }

    // Pixel où se projette un point du monde (ligne 0 en haut, A26).
    std::pair<int, int> pixelOf(const glm::vec3 &world) const
    {
        const glm::vec4 clip = camera.matrix() * glm::vec4(world, 1.0f);
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        return {static_cast<int>((ndc.x * 0.5f + 0.5f) * kSize), static_cast<int>((0.5f - ndc.y * 0.5f) * kSize)};
    }

    std::array<int, 3> at(TextureHandle image, const std::pair<int, int> &p)
    {
        REQUIRE(p.first >= 0);
        REQUIRE(p.first < static_cast<int>(kSize));
        REQUIRE(p.second >= 0);
        REQUIRE(p.second < static_cast<int>(kSize));
        const auto c = rgba(gpu.pixel(image, p.first, p.second));
        return {c[0], c[1], c[2]};
    }
};

// Boîte de Cornell : intérieur [-2, 2] × [0, 3] × [-2, 2], murs de 0,2 m, lumière ponctuelle sous le plafond.
void buildCornell(GiScene &scene)
{
    const glm::vec3 white(0.75f);
    scene.add(box({0, -0.1f, 0}, {2.2f, 0.1f, 2.2f}, white, "cornell.floor"));
    scene.add(box({0, 3.1f, 0}, {2.2f, 0.1f, 2.2f}, white, "cornell.ceiling"));
    scene.add(box({-2.1f, 1.5f, 0}, {0.1f, 1.6f, 2.2f}, {0.85f, 0.05f, 0.05f}, "cornell.red"));
    scene.add(box({2.1f, 1.5f, 0}, {0.1f, 1.6f, 2.2f}, {0.05f, 0.85f, 0.05f}, "cornell.green"));
    scene.add(box({0, 1.5f, -2.1f}, {2.2f, 1.6f, 0.1f}, white, "cornell.back"));
    scene.add(box({0, 1.5f, 2.1f}, {2.2f, 1.6f, 0.1f}, white, "cornell.front"));
    // Portée infinie : sans atténuation (la portée finie ramène l'intensité au seuil 1/256 à cette distance).
    scene.lights->addLight(
        rd::pointLight({.position = {0.0f, 2.6f, 0.0f}, .color = glm::vec3(1.0f), .intensity = 1.0f, .range = INFINITY}));
    REQUIRE(scene.lights->upload().has_value());
    scene.camera.setPosition({0.0f, 2.2f, 1.8f});
    scene.camera.lookAt({0.0f, 0.0f, -0.2f});
}

constexpr rd::IrradianceVolumeDesc kCornellVolume{.boxMin = {-1.85f, 0.1f, -1.85f}, .boxMax = {1.85f, 2.9f, 1.85f}, .spacing = 0.925f};

rd::GiSettings fastSettings()
{
    rd::GiSettings s;
    s.probesPerFrame = 64;
    s.hysteresis = 0.5f;
    s.captureResolution = 16;
    s.reflectionSize = 32;
    s.reflectionMipLevels = 4;
    s.reflectionCaptureResolution = 32;
    s.reflectionSamples = 32;
    return s;
}

int diff(const std::array<int, 3> &a, const std::array<int, 3> &b)
{
    return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
}

// Sphère PBR (uv, sens anti-horaire vu de l'extérieur), métal blanc lisse.
as::Model mirrorSphereModel(const glm::vec3 &center, float radius)
{
    as::Model m;
    as::MeshPrimitive p;
    constexpr int kStacks = 24;
    constexpr int kSlices = 48;
    for (int i = 0; i <= kStacks; ++i)
    {
        const float theta = std::numbers::pi_v<float> * static_cast<float>(i) / kStacks;
        for (int j = 0; j <= kSlices; ++j)
        {
            const float phi = 2.0f * std::numbers::pi_v<float> * static_cast<float>(j) / kSlices;
            const glm::vec3 n(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi));
            p.positions.emplace_back(center + n * radius);
            p.normals.emplace_back(n);
            p.uv0.emplace_back(static_cast<float>(j) / kSlices, static_cast<float>(i) / kStacks);
        }
    }
    const auto index = [](int i, int j) { return static_cast<std::uint32_t>(i * (kSlices + 1) + j); };
    const auto triangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c)
    {
        const glm::vec3 pa = p.positions[a], pb = p.positions[b], pc = p.positions[c];
        const glm::vec3 outward = (pa + pb + pc) / 3.0f - center;
        if (glm::dot(glm::cross(pb - pa, pc - pa), outward) >= 0.0f)
        {
            p.indices.insert(p.indices.end(), {a, b, c});
        }
        else
        {
            p.indices.insert(p.indices.end(), {a, c, b});
        }
    };
    for (int i = 0; i < kStacks; ++i)
    {
        for (int j = 0; j < kSlices; ++j)
        {
            if (i > 0)
            {
                triangle(index(i, j), index(i + 1, j), index(i, j + 1));
            }
            if (i + 1 < kStacks)
            {
                triangle(index(i, j + 1), index(i + 1, j), index(i + 1, j + 1));
            }
        }
    }
    p.material = 0;
    m.meshes.push_back({"sphere", {p}});
    as::MaterialData mat;
    mat.name = "gi.mirror";
    mat.baseColorFactor = {1, 1, 1, 1};
    mat.metallicFactor = 1.0f;
    mat.roughnessFactor = 0.0f;
    m.materials.push_back(mat);
    m.nodes.resize(1);
    m.nodes[0].mesh = 0;
    m.scenes.push_back({"s", {0}});
    m.defaultScene = 0;
    return m;
}

} // namespace

TEST_SUITE("renderer/gi/gpu")
{
    TEST_CASE("GI Cornell box: with the irradiance volume the floor near the red wall turns red and near the green wall green; "
              "disabled or without a volume the image is unchanged; read back, encoded and reloaded the volume gives the same image")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            const auto nearRed = scene.pixelOf({-1.6f, 0.0f, 0.0f});
            const auto nearGreen = scene.pixelOf({1.6f, 0.0f, 0.0f});

            const TextureHandle reference = scene.render();
            const auto redBefore = scene.at(reference, nearRed);
            const auto greenBefore = scene.at(reference, nearGreen);
            INFO("without GI: near red ", redBefore[0], " ", redBefore[1], " ", redBefore[2], ", near green ", greenBefore[0], " ",
                 greenBefore[1], " ", greenBefore[2]);

            rd::GiFeature &gi = scene.addGi(fastSettings());
            // Enregistré, sans grille : même image.
            const TextureHandle empty = scene.render();
            CHECK(diff(scene.at(empty, nearRed), redBefore) <= 1);
            CHECK(diff(scene.at(empty, nearGreen), greenBefore) <= 1);

            REQUIRE(gi.setVolume(kCornellVolume).has_value());
            REQUIRE(gi.volume() != nullptr);
            CHECK(gi.volume()->probeCount() == 125);
            const TextureHandle lit = scene.render(8);
            CHECK(gi.stats().probesCaptured == 64);
            CHECK(gi.stats().framesPerSweep == 2);
            CHECK(gi.stats().drawsReplayed == 6);
            const auto redAfter = scene.at(lit, nearRed);
            const auto greenAfter = scene.at(lit, nearGreen);
            INFO("with GI: near red ", redAfter[0], " ", redAfter[1], " ", redAfter[2], ", near green ", greenAfter[0], " ", greenAfter[1],
                 " ", greenAfter[2]);
            // Le rebond du mur rouge ajoute surtout du rouge près de lui, celui du mur vert surtout du vert.
            CHECK(redAfter[0] - redBefore[0] > (redAfter[1] - redBefore[1]) + 8);
            CHECK(greenAfter[1] - greenBefore[1] > (greenAfter[0] - greenBefore[0]) + 8);
            CHECK(redAfter[0] > redBefore[0] + 8);

            // Lu sur le GPU, encodé, décodé : même contenu ; renvoyé dans un plugin neuf sans capture : même image.
            auto read = gi.readVolumeData();
            INFO((read ? std::string() : read.error().message));
            REQUIRE(read.has_value());
            CHECK(read->consistent());
            CHECK(std::ranges::count(read->state, rd::kProbeValid) > 0);
            auto decoded = rd::decodeIrradianceVolume(rd::encodeIrradianceVolume(*read));
            REQUIRE(decoded.has_value());
            scene.removeGi();
            rd::GiSettings frozen = fastSettings();
            frozen.dynamicUpdates = false;
            rd::GiFeature &baked = scene.addGi(frozen);
            REQUIRE(baked.setVolumeData(*decoded).has_value());
            const TextureHandle reloaded = scene.render();
            CHECK(baked.stats().probesCaptured == 0);
            CHECK(diff(scene.at(reloaded, nearRed), redAfter) <= 3);
            CHECK(diff(scene.at(reloaded, nearGreen), greenAfter) <= 3);

            // Désactivé : l'image d'avant.
            baked.setEnabled(false);
            const TextureHandle off = scene.render();
            CHECK(diff(scene.at(off, nearRed), redBefore) <= 1);
            CHECK(diff(scene.at(off, nearGreen), greenBefore) <= 1);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("GI thick wall: a room lit by a glowing object (emission captured) does not leak through a thick wall into a dark room")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            const glm::vec3 white(0.75f);
            scene.add(box({0, -0.1f, 0}, {3.6f, 0.1f, 2.0f}, white, "rooms.floor"));
            scene.add(box({0, 1.25f, 0}, {0.2f, 1.25f, 2.0f}, white, "rooms.wall")); // 0,4 m d'épaisseur, 2,5 m de haut
            rd::Mesh &lamp = scene.add(box({-2.2f, 0.4f, 0}, glm::vec3(0.4f), white, "rooms.lamp"));
            lamp.setGlow({6.0f, 6.0f, 6.0f, 0.0f}); // seule source : l'émission de l'objet, vue par les sondes
            rd::GiFeature &gi = scene.addGi(fastSettings());
            // Sondes de part et d'autre du mur (x = ±0,5) : la cellule qui le traverse mélangerait les deux pièces sans visibilité.
            REQUIRE(gi.setVolume({.boxMin = {-3.5f, 0.25f, -1.5f}, .boxMax = {3.5f, 1.75f, 1.5f}, .spacing = 1.0f}).has_value());
            CHECK((gi.volume()->counts() == glm::uvec3(8, 3, 4)));

            // Pièce sombre, au pied du mur.
            scene.camera.setPosition({0.9f, 3.5f, 0.0f});
            scene.camera.lookAt({0.25f, 0.0f, 0.0f});
            const auto darkFloor = scene.pixelOf({0.3f, 0.0f, 0.0f});
            const auto dark = scene.at(scene.render(6), darkFloor);
            // Pièce éclairée, au pied du mur.
            scene.camera.setPosition({-0.9f, 3.5f, 0.0f});
            scene.camera.lookAt({-0.25f, 0.0f, 0.0f});
            const auto litFloor = scene.pixelOf({-0.3f, 0.0f, 0.0f});
            const auto lit = scene.at(scene.render(2), litFloor);
            INFO("dark room ", dark[0], " ", dark[1], " ", dark[2], ", lit room ", lit[0], " ", lit[1], " ", lit[2]);
            CHECK(lit[0] >= 10);
            CHECK(*std::ranges::max_element(dark) <= 3);

            auto data = gi.readVolumeData();
            REQUIRE(data.has_value());
            // Sondes de la pièce éclairée (x = -0,5) : lumière ; de la pièce sombre (x = 0,5) : rien.
            const glm::vec3 up(0, 1, 0);
            const auto probe = [&](std::uint32_t x) { return data->irradiance[data->layout.probeIndex({x, 0, 1})].evaluate(up); };
            CHECK(probe(3).r > 0.02f);
            CHECK(probe(4).r < 1e-3f);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("GI reflection probe: a mirror sphere (PBR, blue IBL sky) reflects the orange room, not the sky; read back and "
              "reloaded, the probe gives the same reflection")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            const glm::vec3 orange(1.0f, 0.5f, 0.0f);
            scene.add(box({0, -0.1f, 0}, {2.7f, 0.1f, 2.7f}, orange, "room.floor"));
            scene.add(box({0, 4.1f, 0}, {2.7f, 0.1f, 2.7f}, orange, "room.ceiling"));
            scene.add(box({-2.6f, 2.0f, 0}, {0.1f, 2.1f, 2.7f}, orange, "room.left"));
            scene.add(box({2.6f, 2.0f, 0}, {0.1f, 2.1f, 2.7f}, orange, "room.right"));
            scene.add(box({0, 2.0f, -2.6f}, {2.7f, 2.1f, 0.1f}, orange, "room.back"));
            scene.add(box({0, 2.0f, 2.6f}, {2.7f, 2.1f, 0.1f}, orange, "room.front"));
            scene.lights->setAmbientLight(glm::vec3(1.0f), 1.0f);
            REQUIRE(scene.lights->upload().has_value());

            rd::IblSettings iblSettings;
            iblSettings.cubeSize = 16;
            iblSettings.mipLevels = 3;
            iblSettings.samples = 16;
            iblSettings.brdfLutSize = 32;
            auto ibl = rd::IblFeature::create(*scene.gpu.device, *scene.library, *scene.pipelines, shaderDir(), iblSettings);
            REQUIRE(ibl.has_value());
            REQUIRE((*ibl)->setEnvironment(rd::uniformEquirect({0.0f, 0.0f, 1.0f}, 32, 16)).has_value());
            REQUIRE(scene.renderer->addFeature(std::move(*ibl)).has_value());
            scene.shaders = std::make_unique<rd::PbrShaderCache>(*scene.library, shaderDir());
            auto d = rd::PbrDefaults::create(*scene.gpu.device);
            REQUIRE(d.has_value());
            scene.defaults = *d;
            scene.textures = std::make_unique<as::TextureCache>(*scene.gpu.device);
            const auto sphereModel = [&](const std::vector<rd::Define> &defines)
            {
                as::RenderModelOptions options;
                options.sourceKey = "gi.mirror";
                options.extraDefines = defines;
                auto model = as::RenderModel::create(*scene.gpu.device, mirrorSphereModel({0.0f, 1.5f, 0.0f}, 1.0f), *scene.textures,
                                                     *scene.shaders, scene.defaults, options);
                INFO((model ? std::string() : model.error().message));
                REQUIRE(model.has_value());
                return std::make_unique<as::RenderModel>(std::move(*model));
            };
            scene.camera.setFovDegrees(60.0f);
            scene.camera.setPosition({0.0f, 1.5f, 2.3f});
            scene.camera.lookAt({0.0f, 1.5f, 0.0f});
            const std::pair<int, int> center{kSize / 2, kSize / 2};

            auto plain = sphereModel(rd::iblDefines());
            scene.models = {plain.get()};
            const auto sky = scene.at(scene.render(), center);
            INFO("without the probe: ", sky[0], " ", sky[1], " ", sky[2]);
            CHECK(sky[2] > sky[0] + 40); // le ciel bleu de l'IBL

            rd::GiFeature &gi = scene.addGi(fastSettings());
            std::vector<rd::Define> defines = rd::iblDefines();
            defines.push_back(rd::giDefines().front());
            auto mirrored = sphereModel(defines);
            scene.models = {mirrored.get()};
            const auto unchanged = scene.at(scene.render(), center); // GI sans sonde : le ciel reste
            CHECK(diff(unchanged, sky) <= 2);
            auto probe =
                gi.addReflectionProbe({.position = {0.0f, 3.0f, 0.0f}, .boxMin = {-2.5f, 0.0f, -2.5f}, .boxMax = {2.5f, 4.0f, 2.5f}});
            REQUIRE(probe.has_value());
            const auto room = scene.at(scene.render(2), center);
            INFO("with the probe: ", room[0], " ", room[1], " ", room[2]);
            CHECK(gi.stats().reflectionsCaptured == 1);
            CHECK(room[0] > room[2] + 60); // la pièce orange
            CHECK(room[1] > room[2] + 20);

            // Lu, encodé, décodé, renvoyé sans capture : même reflet.
            auto read = gi.readReflectionProbe(*probe);
            REQUIRE(read.has_value());
            CHECK(read->consistent());
            auto decoded = rd::decodeReflectionProbe(rd::encodeReflectionProbe(*read));
            REQUIRE(decoded.has_value());
            rd::GiSettings frozen = gi.settings();
            frozen.dynamicUpdates = false;
            REQUIRE(gi.setSettings(frozen).has_value());
            gi.removeReflectionProbe(*probe);
            auto again = gi.addReflectionProbe(decoded->desc);
            REQUIRE(again.has_value());
            CHECK(diff(scene.at(scene.render(), center), sky) <= 2); // pas encore chargée : le ciel
            REQUIRE(gi.setReflectionProbeData(*again, *decoded).has_value());
            const auto reloaded = scene.at(scene.render(), center);
            CHECK(gi.stats().reflectionsCaptured == 0);
            CHECK(diff(reloaded, room) <= 3);
            scene.models.clear();
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("GI GPU cost: per-pass time of the captures, projection and reflection prefilter for a given budget")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            if (!scene.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                continue;
            }
            buildCornell(scene);
            rd::GiSettings settings; // budget par défaut : 8 sondes de 6 × 16² texels, une sonde de reflet 6 × 64² -> 128², 6 niveaux
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kCornellVolume).has_value());
            REQUIRE(gi.addReflectionProbe({.position = {0.0f, 1.5f, 0.0f}, .boxMin = {-2.0f, 0.0f, -2.0f}, .boxMax = {2.0f, 3.0f, 2.0f}})
                        .has_value());
            rd::ProfilerGpuTimerFactory timers(*scene.gpu.device);
            GpuTimerFactoryGuard guard; // détruit avant timers : le Profiler global ne garde pas de pointeur pendant
            core::Profiler::SetGpuTimerFactory(&timers);
            const std::string prefix = scene.renderer->renderGraph().profilePrefix();
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {kSize, kSize}, "gi.cost");
            std::uint64_t probeUpdates = 0;
            std::uint32_t reflectionsCaptured = 0;
            std::uint32_t drawsReplayed = 0;
            for (int i = 0; i < 8; ++i)
            {
                scene.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        timers.setEncoder(&e);
                        REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                        REQUIRE(scene.renderer->setCamera(scene.camera).has_value());
                        for (const auto &mesh : scene.meshes)
                        {
                            REQUIRE(scene.renderer->drawMesh(*mesh).has_value());
                        }
                        REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {kSize, kSize}}).has_value());
                        timers.setEncoder(nullptr);
                    });
                core::Profiler::Process();
                probeUpdates = gi.stats().probeUpdates;
                reflectionsCaptured += gi.stats().reflectionsCaptured;
                drawsReplayed = std::max(drawsReplayed, gi.stats().drawsReplayed);
            }
            // Le verdict ne dépend pas d'un temps GPU positif : un échantillon du Profiler peut manquer (requête pas prête
            // avant le délai, logiciel lent sous ASan), le temps vaut alors 0 et il est rapporté comme indisponible.
            const auto ms = [&](const char *pass)
            {
                const double t = std::chrono::duration<double, std::milli>(core::Profiler::GetLastTime(prefix + pass)).count();
                return t > 0.0 ? std::to_string(t) + " ms" : std::string("mesure indisponible");
            };
            MESSAGE(std::string(tests::backendName(backend)), " GI budget ", settings.probesPerFrame, " probes x 6 x ",
                    settings.captureResolution, "^2, ", drawsReplayed, " draws: capture ", ms("gi.capture"), ", projection ",
                    ms("gi.project"), "; reflection capture ", ms("gi.reflection.capture"), ", prefilter ", ms("gi.reflection.filter"),
                    " (scene ", ms("scene"), ")");
            // Assertions fonctionnelles : les passes mesurées ont bien tourné pendant ces images.
            CHECK(probeUpdates >= settings.probesPerFrame);
            CHECK(reflectionsCaptured >= 1);
            CHECK(drawsReplayed > 0);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}
