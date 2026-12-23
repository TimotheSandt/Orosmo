// REN-15 (M10 L6) : éclairage global par sondes (GiFeature), suite GPU « renderer/gi/gpu » (les références CPU sont dans
// probe_volume_tests.cpp). Sur chaque backend (Vulkan, OpenGL), validation à 0 :
//   - boîte de Cornell simplifiée (mur rouge à gauche, vert à droite, lumière ponctuelle) : avec la grille, le sol près du mur
//     rouge rougit et celui près du mur vert verdit, sans elle non ; désactivé ou sans grille, l'image ne change pas ; la grille lue
//     sur le GPU, encodée puis rechargée sans capture donne la même image (format de L7) ;
//   - mur épais entre une pièce éclairée par un objet lumineux (émission captée) et une pièce noire : rien ne fuit à travers ;
//   - sonde de reflet : une sphère miroir (PBR, IBL bleue) reflète la pièce orange et non le ciel ;
//   - coût GPU des passes (minuteries du Profiler) pour un budget donné.
// Suite « renderer/baked-lighting/gpu » (M10 L7, REN-16) : cuisson (`GiBake`), lumières Baked, chargement sans compute, en fin de
// fichier.
#include <doctest/doctest.h>

#include "renderer/counting_device.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/assets/render_model.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/half_lighting.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <system_error>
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
    // M10 L7 : périphérique qui annonce d'autres capacités (sans compute) ; tout le reste de la scène passe par lui.
    std::unique_ptr<tests::CountingDevice> counting;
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

    explicit GiScene(Backend backend, bool withoutCompute = false) : gpu(backend, {kSize, kSize})
    {
        if (!gpu.device)
        {
            return;
        }
        if (withoutCompute)
        {
            counting = std::make_unique<tests::CountingDevice>(*gpu.device);
            Capabilities caps = gpu.device->capabilities();
            caps.compute = false;
            counting->capabilitiesOverride = caps;
        }
        rd::ShaderLibraryConfig config;
        config.includeRoots = {shaderDir()};
        library = std::make_unique<rd::ShaderLibrary>(device(), config);
        pipelines = std::make_unique<rd::PipelineCache>(device());
        auto created = rd::SceneRenderer::create(device(), *library, *pipelines, {.shaderDirectory = shaderDir()});
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        renderer->setOutputResolution(kSize, kSize);
        auto l = rd::LightManager::create(device());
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

    Device &device() { return counting ? static_cast<Device &>(*counting) : *gpu.device; }

    rd::Mesh &add(const rd::MeshData &data)
    {
        auto mesh = rd::Mesh::create(device(), data);
        INFO((mesh ? std::string() : mesh.error().message));
        REQUIRE(mesh.has_value());
        meshes.push_back(std::make_unique<rd::Mesh>(std::move(*mesh)));
        return *meshes.back();
    }

    rd::GiFeature &addGi(const rd::GiSettings &settings)
    {
        auto feature = rd::GiFeature::create(device(), *library, *pipelines, shaderDir(), settings);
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

// La pièce et la caméra de la boîte de Cornell, sans lumière : intérieur [-2, 2] × [0, 3] × [-2, 2], murs de 0,2 m.
void buildCornellRoom(GiScene &scene)
{
    const glm::vec3 white(0.75f);
    scene.add(box({0, -0.1f, 0}, {2.2f, 0.1f, 2.2f}, white, "cornell.floor"));
    scene.add(box({0, 3.1f, 0}, {2.2f, 0.1f, 2.2f}, white, "cornell.ceiling"));
    scene.add(box({-2.1f, 1.5f, 0}, {0.1f, 1.6f, 2.2f}, {0.85f, 0.05f, 0.05f}, "cornell.red"));
    scene.add(box({2.1f, 1.5f, 0}, {0.1f, 1.6f, 2.2f}, {0.05f, 0.85f, 0.05f}, "cornell.green"));
    scene.add(box({0, 1.5f, -2.1f}, {2.2f, 1.6f, 0.1f}, white, "cornell.back"));
    scene.add(box({0, 1.5f, 2.1f}, {2.2f, 1.6f, 0.1f}, white, "cornell.front"));
    scene.camera.setPosition({0.0f, 2.2f, 1.8f});
    scene.camera.lookAt({0.0f, 0.0f, -0.2f});
}

// Boîte de Cornell : la pièce, et une lumière ponctuelle sous le plafond.
void buildCornell(GiScene &scene)
{
    buildCornellRoom(scene);
    // Portée infinie : sans atténuation (la portée finie ramène l'intensité au seuil 1/256 à cette distance).
    scene.lights->addLight(
        rd::pointLight({.position = {0.0f, 2.6f, 0.0f}, .color = glm::vec3(1.0f), .intensity = 1.0f, .range = INFINITY}));
    REQUIRE(scene.lights->upload().has_value());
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

// M10 L6b : grille plus petite (27 sondes) pour des phases courtes.
constexpr rd::IrradianceVolumeDesc kSmallCornellVolume{.boxMin = {-1.85f, 0.1f, -1.85f}, .boxMax = {1.85f, 2.9f, 1.85f}, .spacing = 1.85f};

// Images rendues jusqu'à ce que l'éclairage global se rendorme (kOnChange), 400 au plus.
int renderUntilAsleep(GiScene &scene, const rd::GiFeature &gi)
{
    int frames = 0;
    do
    {
        scene.render();
        ++frames;
    } while (gi.stats().updating && frames < 400);
    INFO("the probes still update after ", frames, " frames (bound of renderUntilAsleep)");
    REQUIRE_FALSE(gi.stats().updating);
    return frames;
}

// Passes « gi.* » exécutées à la dernière image.
std::size_t giPasses(GiScene &scene)
{
    const std::vector<std::string> order = scene.renderer->renderGraph().executionOrder();
    return static_cast<std::size_t>(std::ranges::count_if(order, [](const std::string &name) { return name.starts_with("gi."); }));
}

void moveCornellLight(GiScene &scene, const glm::vec3 &position)
{
    const rd::Light *current = scene.lights->light(0);
    REQUIRE(current != nullptr);
    rd::Light light = *current;
    light.position = position;
    REQUIRE(scene.lights->setLight(0, light).has_value());
    REQUIRE(scene.lights->upload().has_value());
}

std::vector<std::uint8_t> readImage(GiScene &scene, TextureHandle image)
{
    TextureCopy c;
    c.size = {kSize, kSize, 1};
    auto raw = scene.gpu.device->readTexture(image, c);
    REQUIRE(raw.has_value());
    std::vector<std::uint8_t> bytes(raw->size());
    std::memcpy(bytes.data(), raw->data(), bytes.size());
    return bytes;
}

// Plus grand écart sur un canal de couleur (alpha ignoré).
int maxImageDifference(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b)
{
    REQUIRE(a.size() == b.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (i % 4 != 3)
        {
            largest = std::max(largest, std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
        }
    }
    return largest;
}

} // namespace

TEST_SUITE("renderer/gi/gpu")
{
    TEST_CASE("GI captures: each face records only the draws it can see, and the volume is the same to the byte")
    {
        FOR_EACH_BACKEND(backend)
        {
            enum class Bounds
            {
                kOwn,     // ceux de `create`
                kUnknown, // des sommets réécrits (les mêmes) rendent la boîte du maillage inconnue, aucun dessin n'est écarté
                kGiven,   // G1480 : réécrits, puis bornés par celui qui les écrit (skinning)
            };
            // `merged` : dessins des captures lus en table, sans rien relier (G1481).
            const auto capture = [&](Bounds bounds, bool merged = true) -> std::pair<std::vector<std::byte>, rd::GiStats>
            {
                GiScene scene(backend);
                REQUIRE(scene.gpu.device);
                scene.renderer->setDrawMerging(merged);
                buildCornell(scene);
                const rd::MeshData block = box({0, 0, 0}, {0.15f, 0.2f, 0.1f}, {0.2f, 0.4f, 0.9f}, "cornell.block");
                for (const glm::vec3 &at : {glm::vec3(-1.2f, 0.3f, -1.1f), glm::vec3(1.3f, 0.4f, 0.9f), glm::vec3(0.1f, 2.2f, -1.4f)})
                {
                    rd::Mesh &mesh = scene.add(block);
                    mesh.setPosition(at);
                    CHECK(mesh.staticVertices());
                    if (bounds != Bounds::kOwn)
                    {
                        REQUIRE(mesh.updateVertices(block.vertices).has_value());
                        CHECK_FALSE(mesh.staticVertices());
                        CHECK_FALSE(mesh.vertexBounds().valid());
                    }
                    if (bounds == Bounds::kGiven)
                    {
                        mesh.setDeformedBounds({glm::vec3(-0.15f, -0.2f, -0.1f), glm::vec3(0.15f, 0.2f, 0.1f)});
                    }
                }
                rd::GiFeature &gi = scene.addGi(fastSettings());
                REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());
                scene.render(3);
                auto data = gi.readVolumeData();
                INFO((data ? std::string() : data.error().message));
                REQUIRE(data.has_value());
                scene.gpu.expectNoValidationErrors();
                return {rd::encodeIrradianceVolume(*data), gi.stats()};
            };
            const auto [culled, few] = capture(Bounds::kOwn);
            const auto [whole, more] = capture(Bounds::kUnknown);
            const auto [given, asFew] = capture(Bounds::kGiven);
            const auto [oneByOne, sameFew] = capture(Bounds::kOwn, false);
            CHECK((given == culled));
            CHECK(asFew.drawsRecorded == few.drawsRecorded);
            CHECK((oneByOne == culled));
            CHECK(sameFew.drawsRecorded == few.drawsRecorded);
            CHECK(few.drawsReplayed == 9);
            CHECK(more.drawsReplayed == 9);
            CHECK(few.probesCaptured == more.probesCaptured);
            REQUIRE(few.probesCaptured > 0);
            const std::uint32_t faces = 6 * few.probesCaptured;
            INFO("draws recorded: ", few.drawsRecorded, " culled, ", more.drawsRecorded, " with unknown bounds, ", 9 * faces, " in all");
            CHECK(few.drawsRecorded > 0);
            CHECK(few.drawsRecorded < more.drawsRecorded); // les trois blocs, écartés seulement quand leur boîte est connue
            CHECK(more.drawsRecorded >= 3 * faces);
            CHECK(more.drawsRecorded < 9 * faces); // les murs derrière la face
            CHECK((culled == whole));

            // Sommets écrits par un compute (skinning) : la boîte de `create` ne les borne pas.
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            rd::MeshData skinned = box({0, 0, 0}, glm::vec3(0.1f), glm::vec3(1.0f), "skinned");
            skinned.extraVertexUsage = BufferUsage::kStorage;
            auto mesh = rd::Mesh::create(*gpu.device, skinned);
            REQUIRE(mesh.has_value());
            CHECK_FALSE(mesh->staticVertices());
        }
    }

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

    TEST_CASE("G1312 half-resolution GI: off, no pass nor texture; on, the same picture as every pixel computed (at most 8/255, less than "
              "0.5 % of the pixels more than 2/255 apart), its two "
              "passes after the depth prepass and before the scene, the prepass forced; off again, the picture of before")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            // Un objet au milieu : ses bords (deux surfaces voisines à l'écran) refont le calcul entier.
            scene.add(box({0.4f, 0.4f, 0.1f}, {0.35f, 0.4f, 0.35f}, glm::vec3(0.7f), "half.box"));
            rd::GiFeature &gi = scene.addGi(fastSettings());
            REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());
            // 256 pixels : deux voisins de demi-résolution y sont à quelques centimètres, comme à l'écran (à 64, ils voient des lumières
            // différentes).
            constexpr Extent2D kLarge{256, 256};
            scene.renderer->setOutputResolution(kLarge.width, kLarge.height);
            const auto picture = [&](int frames)
            {
                const TextureHandle image = scene.render(frames, kLarge);
                TextureCopy c;
                c.size = {kLarge.width, kLarge.height, 1};
                auto raw = scene.gpu.device->readTexture(image, c);
                REQUIRE(raw.has_value());
                std::vector<std::uint8_t> bytes(raw->size());
                std::memcpy(bytes.data(), raw->data(), bytes.size());
                return bytes;
            };
            for (int frame = 0; frame < 400 && (frame == 0 || gi.stats().updating); ++frame)
            {
                scene.render(1, kLarge);
            }
            REQUIRE_FALSE(gi.stats().updating);
            const std::vector<std::uint8_t> whole = picture(1);
            CHECK(scene.renderer->halfLightingTiles() == 0);
            CHECK(scene.renderer->halfLighting().texture().isNull());
            const auto passes = [&] { return scene.renderer->renderGraph().executionOrder(); };
            CHECK(std::ranges::count(passes(), "half.guide") == 0);
            CHECK_FALSE(scene.renderer->depthPrepass());

            const std::uint64_t wakeups = gi.stats().wakeups;
            rd::GiSettings settings = gi.settings();
            settings.halfResolution = true;
            REQUIRE(gi.setSettings(settings).has_value());
            CHECK(scene.renderer->halfLightingTiles() == rd::halfTileBit(rd::kHalfGiTile));
            const std::vector<std::uint8_t> half = picture(2);
            CHECK(gi.stats().wakeups == wakeups); // les sondes ne changent pas : rien à recapturer
            CHECK(scene.renderer->halfLighting().tileCount() == 2);
            CHECK(scene.renderer->halfLighting().tileSize().width == kLarge.width / 2);
            const std::vector<std::string> order = passes();
            const auto rank = [&order](const char *name) { return std::ranges::find(order, name) - order.begin(); };
            REQUIRE(rank("scene") < static_cast<std::ptrdiff_t>(order.size()));
            CHECK(rank("depth-prepass") < rank("half.guide"));
            CHECK(rank("half.guide") < rank("scene"));
            CHECK(rank("gi.half") < rank("scene"));
            CHECK(rank("depth-prepass") < rank("gi.half"));
            // Quelques pixels, là où la lumière tourne vite (coins de la boîte, sondes cachées par un mur) ; rien ailleurs.
            CHECK(maxImageDifference(whole, half) <= 8);
            std::size_t visible = 0;
            for (std::size_t p = 0; p < whole.size(); p += 4)
            {
                visible += std::abs(int{whole[p]} - int{half[p]}) > 2 || std::abs(int{whole[p + 1]} - int{half[p + 1]}) > 2 ||
                                   std::abs(int{whole[p + 2]} - int{half[p + 2]}) > 2
                               ? 1u
                               : 0u;
            }
            INFO("pixels more than 2/255 apart: ", visible, " of ", whole.size() / 4);
            CHECK(visible < whole.size() / 4 / 200); // moins de 0,5 %
            CHECK(half != std::vector<std::uint8_t>(half.size(), 0));

            // Éteint de nouveau : l'image d'avant, à l'octet.
            settings.halfResolution = false;
            REQUIRE(gi.setSettings(settings).has_value());
            CHECK(picture(2) == whole);
            CHECK(std::ranges::count(passes(), "half.guide") == 0);

            // Désactivé avec le réglage allumé : plus aucune tuile.
            settings.halfResolution = true;
            REQUIRE(gi.setSettings(settings).has_value());
            gi.setEnabled(false);
            CHECK(scene.renderer->halfLightingTiles() == 0);
            scene.render(1, kLarge);
            CHECK(std::ranges::count(passes(), "half.guide") == 0);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1380 half-resolution area lights: off by default; on, a fourth tile and the pass 'area.half' between the guide and the "
              "scene, almost the same picture as every pixel computed; off again, the picture of before; also without a plugin that asks "
              "for the half resolution; nothing without an area light that has no shadow")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            // Pas de lumière ponctuelle : seules les lampes de surface, et leur rebond, éclairent la pièce.
            buildCornellRoom(scene);
            scene.add(box({0.4f, 0.4f, 0.1f}, {0.35f, 0.4f, 0.35f}, glm::vec3(0.7f), "half.box"));
            // Un panneau sous le plafond, tourné vers le sol, et un disque devant le mur du fond, tourné vers la caméra : le sol au
            // pied du disque est l'endroit où leur lumière tourne le plus vite.
            scene.lights->addLight(rd::rectLight({.position = {-0.6f, 2.9f, 0.0f},
                                                  .direction = {0, -1, 0},
                                                  .width = 1.6f,
                                                  .height = 1.0f,
                                                  .color = {1.0f, 0.8f, 0.5f},
                                                  .intensity = 6.0f,
                                                  .range = 8.0f}));
            scene.lights->addLight(rd::diskLight(
                {.position = {0.9f, 0.6f, -1.9f}, .direction = {0, 0, 1}, .radius = 0.3f, .color = {0.4f, 0.6f, 1.0f}, .intensity = 3.0f}));
            REQUIRE(scene.lights->upload().has_value());
            rd::GiSettings settings = fastSettings();
            settings.halfResolution = true;
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());
            constexpr Extent2D kLarge{256, 256};
            scene.renderer->setOutputResolution(kLarge.width, kLarge.height);
            const auto picture = [&](int frames)
            {
                const TextureHandle image = scene.render(frames, kLarge);
                TextureCopy c;
                c.size = {kLarge.width, kLarge.height, 1};
                auto raw = scene.gpu.device->readTexture(image, c);
                REQUIRE(raw.has_value());
                std::vector<std::uint8_t> bytes(raw->size());
                std::memcpy(bytes.data(), raw->data(), bytes.size());
                return bytes;
            };
            for (int frame = 0; frame < 400 && (frame == 0 || gi.stats().updating); ++frame)
            {
                scene.render(1, kLarge);
            }
            REQUIRE_FALSE(gi.stats().updating);
            const auto passes = [&] { return scene.renderer->renderGraph().executionOrder(); };

            // Éteint par défaut : la tuile de l'éclairage global seulement, les lampes de surface calculées à chaque pixel.
            CHECK_FALSE(scene.renderer->halfAreaLights());
            scene.renderer->setHalfAreaMinimum({.alone = 1, .shared = 1}); // dès la première lumière (G1422)
            const std::vector<std::uint8_t> whole = picture(2);
            CHECK(scene.renderer->halfLightingTiles() == rd::halfTileBit(rd::kHalfGiTile));
            CHECK(scene.renderer->halfLighting().tileCount() == 2);
            CHECK(std::ranges::count(passes(), "area.half") == 0);

            scene.renderer->setHalfAreaLights(true);
            CHECK(scene.renderer->halfLightingTiles() == (rd::halfTileBit(rd::kHalfGiTile) | rd::halfTileBit(rd::kHalfAreaTile)));
            const std::vector<std::uint8_t> half = picture(2);
            CHECK(scene.renderer->halfLighting().tileCount() == 4);
            const std::vector<std::string> order = passes();
            const auto rank = [&order](const char *name) { return std::ranges::find(order, name) - order.begin(); };
            REQUIRE(rank("scene") < static_cast<std::ptrdiff_t>(order.size()));
            CHECK(rank("half.guide") < rank("area.half"));
            CHECK(rank("area.half") < rank("scene"));
            // L'agrandissement change à peine l'image.
            std::size_t visible = 0;
            for (std::size_t p = 0; p < whole.size(); p += 4)
            {
                visible += std::abs(int{whole[p]} - int{half[p]}) > 2 || std::abs(int{whole[p + 1]} - int{half[p + 1]}) > 2 ||
                                   std::abs(int{whole[p + 2]} - int{half[p + 2]}) > 2
                               ? 1u
                               : 0u;
            }
            // Le sol sous le panneau est éclairé dans les deux images : la tuile porte bien la lumière.
            const auto under = scene.pixelOf({-0.6f, 0.0f, 0.3f}); // sur la grille de 64 pixels
            const std::size_t lit =
                (static_cast<std::size_t>(under.second) * 4 * kLarge.width + static_cast<std::size_t>(under.first) * 4) * 4;
            REQUIRE(lit + 4 <= whole.size());
            CHECK(int{whole[lit]} > 40);
            CHECK(int{half[lit]} > 40);
            const int largest = maxImageDifference(whole, half);
            INFO("largest difference: ", largest, ", pixels more than 2/255 apart: ", visible, " of ", whole.size() / 4);
            CHECK(largest <= 8);
            CHECK(visible < whole.size() / 4 / 200); // moins de 0,5 %
            // Et la tuile est bien lue : un agrandissement ne redonne pas, à l'octet, l'image calculée pixel par pixel.
            CHECK(half != whole);

            // Éteint de nouveau : l'image d'avant, à l'octet.
            scene.renderer->setHalfAreaLights(false);
            CHECK(picture(2) == whole);
            CHECK(std::ranges::count(passes(), "area.half") == 0);

            // Sans plugin qui demande la demi-résolution : la tuile seule, avec la pré-passe et son repère. Éclairage global éteint : les
            // changements de lumière qui suivent ne réveillent pas les sondes.
            gi.setEnabled(false);
            const std::vector<std::uint8_t> plain = picture(2);
            CHECK(scene.renderer->halfLightingTiles() == 0);
            scene.renderer->setHalfAreaLights(true);
            CHECK(scene.renderer->halfLightingTiles() == rd::halfTileBit(rd::kHalfAreaTile));
            const std::vector<std::uint8_t> alone = picture(2);
            CHECK(maxImageDifference(plain, alone) <= 8);
            CHECK(alone != plain);
            CHECK(std::ranges::count(passes(), "area.half") == 1);

            // Toutes ombrées, ou aucune : rien à y mettre. Sans ombres dessinées, une lumière qui en demande une y va quand même.
            for (std::size_t i = 0; i < scene.lights->lights().size(); ++i)
            {
                rd::Light light = *scene.lights->light(i);
                light.shadowMode = rd::ShadowMode::kDynamic;
                REQUIRE(scene.lights->setLight(i, light).has_value());
            }
            REQUIRE(scene.lights->upload().has_value());
            scene.render(1, kLarge);
            CHECK(scene.renderer->halfLightingTiles() == rd::halfTileBit(rd::kHalfAreaTile)); // gardée un moment : une lampe peut clignoter
            scene.render(static_cast<int>(rd::SceneRenderer::kHalfAreaKeptFrames), kLarge);
            CHECK(scene.renderer->halfLightingTiles() == 0);
            CHECK(picture(2) == plain); // pas de plugin d'ombres ici : même lumière, calculée à chaque pixel
            CHECK(std::ranges::count(passes(), "area.half") == 0);
            CHECK(std::ranges::count(passes(), "half.guide") == 0);
            scene.lights->setRealtimeShadows(false);
            REQUIRE(scene.lights->upload().has_value());
            CHECK(scene.renderer->halfLightingTiles() == rd::halfTileBit(rd::kHalfAreaTile));
            CHECK(picture(2) == alone);

            // Image où la tuile expire : les normales de la pré-passe partent, et l'albédo, qui les suit, est écrit à sa nouvelle place
            // (revue de #200).
            REQUIRE(scene.renderer->declareAov(rd::Aov::kAlbedo).has_value());
            scene.render(2, kLarge);
            scene.lights->setRealtimeShadows(true);
            REQUIRE(scene.lights->upload().has_value());
            for (std::uint32_t frame = 0; frame <= rd::SceneRenderer::kHalfAreaKeptFrames && scene.renderer->halfLightingTiles() != 0;
                 ++frame)
            {
                scene.render(1, kLarge);
            }
            REQUIRE(scene.renderer->halfLightingTiles() == 0);
            TextureCopy c;
            c.size = {kLarge.width, kLarge.height, 1};
            auto albedo =
                scene.gpu.device->readTexture(scene.renderer->sceneTarget().color(*scene.renderer->aovLayout().index(rd::Aov::kAlbedo)), c);
            REQUIRE(albedo.has_value());
            CHECK(std::to_integer<int>((*albedo)[lit]) > 40);
            scene.renderer->releaseAov(rd::Aov::kAlbedo);

            while (!scene.lights->lights().empty())
            {
                scene.lights->removeLight(std::size_t{0});
            }
            REQUIRE(scene.lights->upload().has_value());
            scene.render(static_cast<int>(rd::SceneRenderer::kHalfAreaKeptFrames), kLarge);
            CHECK(scene.renderer->halfLightingTiles() == 0);
            scene.lights->addLight(rd::diskLight({.position = {0, 1, 0}, .radius = 0.3f, .intensity = 0.0f})); // éteinte : rien à y mettre
            REQUIRE(scene.lights->upload().has_value());
            CHECK(scene.renderer->halfLightingTiles() == 0);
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
            const std::uint64_t reflectionsBefore = gi.stats().reflectionUpdates;
            const auto room = scene.at(scene.render(2), center);
            INFO("with the probe: ", room[0], " ", room[1], " ", room[2]);
            // M10 L6b (kOnChange, défaut) : capturée une fois, puis plus rien tant que rien ne change.
            CHECK(gi.stats().reflectionUpdates == reflectionsBefore + 1);
            CHECK(gi.stats().reflectionsCaptured == 0);
            CHECK_FALSE(gi.stats().updating);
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

    // ── M10 L6b : mise à jour hybride, priorité caméra ───────────────────────────────────────────────────────────────────

    TEST_CASE("GI M10-L6b on change: a still scene captures nothing once converged; a moving light wakes the captures and the image "
              "converges to the image of the continuous mode")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            rd::GiSettings settings = fastSettings();
            settings.probesPerFrame = 16;
            REQUIRE(settings.updateMode == rd::GiUpdateMode::kOnChange); // défaut
            REQUIRE(settings.prioritizeCamera);
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());
            REQUIRE(gi.volume()->probeCount() == 27);
            REQUIRE(gi.addReflectionProbe({.position = {0.0f, 1.5f, 0.0f}, .boxMin = {-2.0f, 0.0f, -2.0f}, .boxMax = {2.0f, 3.0f, 2.0f}})
                        .has_value());

            // Phase ouverte par la grille, puis sommeil : plus aucune capture, plus aucune passe « gi.* » dans le graphe.
            const int first = renderUntilAsleep(scene, gi);
            // Copie : INFO est évalué à la demande (jusqu'au MESSAGE de la fin du cas), après `scene.removeGi()` qui détruit `gi`.
            const std::uint32_t passes = gi.stats().convergencePasses;
            INFO("first phase: ", first, " frames, ", passes, " passes per probe");
            CHECK(passes == 9);          // déduit de l'hystérésis 0,5 : une capture de fondu, huit prises telles quelles (G1330)
            CHECK(first >= 8 * 27 / 16); // grille neuve : rien à fondre
            const std::uint64_t updates = gi.stats().probeUpdates;
            const std::uint64_t reflections = gi.stats().reflectionUpdates;
            TextureHandle still{};
            for (int i = 0; i < 5; ++i)
            {
                still = scene.render();
                CHECK(gi.stats().probesCaptured == 0);
                CHECK(gi.stats().reflectionsCaptured == 0);
                CHECK_FALSE(gi.stats().updating);
                CHECK(giPasses(scene) == 0);
            }
            CHECK(gi.stats().probeUpdates == updates);
            CHECK(gi.stats().reflectionUpdates == reflections);

            // La lumière bouge : les captures reprennent dès l'image suivante, puis se rendorment.
            const std::uint64_t wakeups = gi.stats().wakeups;
            moveCornellLight(scene, {-1.2f, 2.4f, 0.6f});
            scene.render();
            CHECK(gi.stats().probesCaptured == 16);
            CHECK(gi.stats().wakeups == wakeups + 1);
            const int second = renderUntilAsleep(scene, gi);
            INFO("second phase: ", second, " frames");
            const std::vector<std::uint8_t> onChange = readImage(scene, scene.render());
            CHECK(gi.stats().probesCaptured == 0);
            CHECK(maxImageDifference(onChange, readImage(scene, still)) > 8); // la lumière a bien changé l'image

            // Référence : mode continu, tour à tour (L6), longtemps (100 images, 50 passages par sonde).
            scene.removeGi();
            rd::GiSettings continuous = settings;
            continuous.updateMode = rd::GiUpdateMode::kContinuous;
            continuous.prioritizeCamera = false;
            rd::GiFeature &reference = scene.addGi(continuous);
            REQUIRE(reference.setVolume(kSmallCornellVolume).has_value());
            REQUIRE(
                reference.addReflectionProbe({.position = {0.0f, 1.5f, 0.0f}, .boxMin = {-2.0f, 0.0f, -2.0f}, .boxMax = {2.0f, 3.0f, 2.0f}})
                    .has_value());
            const std::vector<std::uint8_t> continuousImage = readImage(scene, scene.render(100));
            CHECK(reference.stats().probesCaptured == 16);
            CHECK(reference.stats().updating);
            const int largest = maxImageDifference(onChange, continuousImage);
            MESSAGE(std::string(tests::backendName(backend)), " GI on change: first phase ", first, " frames, after the light moved ",
                    second, " frames, then asleep; largest difference with the continuous mode (whole image): ", largest, "/255");
            CHECK(largest <= 3);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("GI G1330 convergence: with the default hysteresis a new grid rests after 8 captures per probe and a moved light after 14; "
              "both pictures are those of a grid captured 40 times without memory; the reflection probe follows the change at once, then "
              "one frame in eight; the borders of the visibility tiles copy their neighbours")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            rd::GiSettings settings = fastSettings();
            settings.probesPerFrame = 27; // la grille entière à chaque image : une image par capture
            settings.hysteresis = rd::GiSettings{}.hysteresis;
            const rd::ReflectionProbeDesc probe{
                .position = {0.0f, 1.5f, 0.0f}, .boxMin = {-2.0f, 0.0f, -2.0f}, .boxMax = {2.0f, 3.0f, 2.0f}};
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());
            REQUIRE(gi.addReflectionProbe(probe).has_value());
            const std::uint64_t start = gi.stats().probeUpdates;
            renderUntilAsleep(scene, gi);
            CHECK(gi.stats().convergencePasses == 14);
            CHECK(gi.stats().probeUpdates - start == 8 * 27);
            const std::vector<std::uint8_t> first = readImage(scene, scene.render());

            moveCornellLight(scene, {-1.2f, 2.4f, 0.6f});
            const std::uint64_t updates = gi.stats().probeUpdates;
            const std::uint64_t reflections = gi.stats().reflectionUpdates;
            scene.render();
            CHECK(gi.stats().reflectionsCaptured == 1); // l'image du changement
            renderUntilAsleep(scene, gi);
            CHECK(gi.stats().probeUpdates - updates == 14 * 27);
            CHECK(gi.stats().reflectionUpdates - reflections == 3); // le changement, huit images plus tard, la grille au repos
            const std::vector<std::uint8_t> moved = readImage(scene, scene.render());

            // Bordures de l'atlas de visibilité, écrites par la projection.
            auto raw = scene.gpu.device->readTexture(gi.visibilityTexture());
            REQUIRE(raw.has_value());
            std::vector<std::uint16_t> texels(raw->size() / sizeof(std::uint16_t));
            std::memcpy(texels.data(), raw->data(), texels.size() * sizeof(std::uint16_t));
            const std::uint32_t width = rd::giVisibilityAtlasSize(27).x;
            int wrong = 0;
            for (std::uint32_t p = 0; p < 27; ++p)
            {
                for (std::uint32_t y = 0; y < rd::kGiVisibilityTile; ++y)
                {
                    for (std::uint32_t x = 0; x < rd::kGiVisibilityTile; ++x)
                    {
                        const glm::uvec2 source = rd::visibilityBorderSource({x, y}) + 1u;
                        const std::size_t at = (std::size_t{y} * width + p * rd::kGiVisibilityTile + x) * 4;
                        const std::size_t from = (std::size_t{source.y} * width + p * rd::kGiVisibilityTile + source.x) * 4;
                        wrong += texels[at] != texels[from] || texels[at + 1] != texels[from + 1] || texels[at] == 0 ? 1 : 0;
                    }
                }
            }
            CHECK(wrong == 0);

            // Référence : 40 captures sans mémoire de chaque sonde (0,75 d'albédo : 1e-5 du changement).
            scene.removeGi();
            rd::GiSettings exact = settings;
            exact.hysteresis = 0.0f;
            exact.updateMode = rd::GiUpdateMode::kContinuous;
            rd::GiFeature &reference = scene.addGi(exact);
            REQUIRE(reference.setVolume(kSmallCornellVolume).has_value());
            REQUIRE(reference.addReflectionProbe(probe).has_value());
            const int movedError = maxImageDifference(moved, readImage(scene, scene.render(40)));
            moveCornellLight(scene, {0.0f, 2.6f, 0.0f});
            const int firstError = maxImageDifference(first, readImage(scene, scene.render(40)));
            MESSAGE(std::string(tests::backendName(backend)),
                    " GI convergence: largest difference with 40 captures without memory: new grid ", firstError, "/255, moved light ",
                    movedError, "/255");
            CHECK(firstError <= 2);
            CHECK(movedError <= 2);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("GI M10-L6b camera priority: the first probes captured are the nearest the camera; along a camera path no probe goes "
              "more than maxProbeAge frames without a capture")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            rd::GiSettings settings = fastSettings();
            settings.updateMode = rd::GiUpdateMode::kContinuous;
            settings.probesPerFrame = 8;
            settings.maxProbeAge = 20; // 125 sondes / 8 = 16 images par tour : 20 tient
            rd::GiFeature &gi = scene.addGi(settings);
            // Revue de la PR #94 : un âge maximum au-delà de kMaxProbeAgeLimit est refusé, les réglages d'avant restent.
            rd::GiSettings huge = settings;
            huge.maxProbeAge = rd::kMaxProbeAgeLimit + 1;
            auto refused = gi.setSettings(huge);
            REQUIRE_FALSE(refused.has_value());
            CHECK((refused.error().code == core::ErrorCode::kInvalidArgument));
            CHECK(gi.settings().maxProbeAge == 20);
            huge.maxProbeAge = 0;
            CHECK_FALSE(gi.setSettings(huge).has_value());
            REQUIRE(gi.setVolume(kCornellVolume).has_value());
            const rd::IrradianceVolumeLayout &layout = *gi.volume();
            const std::uint32_t count = layout.probeCount();

            // Première image : les 8 sondes de meilleur score (âges égaux : les plus proches, devant la caméra d'abord).
            scene.render();
            const glm::vec3 eye = scene.camera.position();
            const glm::vec3 forward = -glm::normalize(glm::vec3(glm::inverse(scene.camera.viewMatrix())[2]));
            std::vector<std::uint32_t> order(count);
            std::vector<float> distance(count);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                order[i] = i;
                const glm::vec3 toProbe = layout.probePosition(i) - eye;
                distance[i] = glm::length(toProbe) / layout.minCellSize() * (glm::dot(toProbe, forward) < 0.0f ? 2.0f : 1.0f);
            }
            std::ranges::stable_sort(order, [&](std::uint32_t a, std::uint32_t b) { return distance[a] < distance[b]; });
            std::vector<std::uint32_t> captured;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                if (gi.scheduler().age(i) == 0)
                {
                    captured.push_back(i);
                }
            }
            CHECK(gi.stats().probesCaptured == 8);
            REQUIRE(captured.size() == 8);
            // Les sondes prises sont aussi proches que les 8 plus proches (à l'arrondi près : égalités possibles).
            float farthestTaken = 0.0f;
            for (const std::uint32_t i : captured)
            {
                farthestTaken = std::max(farthestTaken, distance[i]);
            }
            INFO("farthest captured ", farthestTaken, " cells, 8th nearest ", distance[order[7]], ", 9th ", distance[order[8]]);
            CHECK(farthestTaken <= distance[order[7]] + 1e-3f);

            // Trajet de caméra : l'âge maximum tient pour toutes les sondes, à chaque image.
            for (int frame = 0; frame < 80; ++frame)
            {
                const float angle = 0.05f * static_cast<float>(frame);
                scene.camera.setPosition({1.5f * std::cos(angle), 1.8f, 1.5f * std::sin(angle)});
                scene.camera.lookAt({0.0f, 0.8f, 0.0f});
                scene.render();
                CHECK(gi.stats().maxProbeAge == 20);
                CHECK(gi.stats().largestProbeGap <= 20);
                CHECK(gi.stats().probesCaptured == 8);
            }
            std::uint32_t oldest = 0;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                oldest = std::max(oldest, gi.scheduler().age(i));
            }
            CHECK(oldest < 20);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    // Revue de la PR #94 : un appelant qui réapplique ses réglages à chaque image ne doit pas empêcher les sondes de se rendormir.
    TEST_CASE("GI M10-L6b on change (revue de la PR #94): shadow and IBL settings reapplied unchanged every frame leave the probes "
              "asleep; a different value wakes them")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            rd::ShadowSettings shadowSettings;
            shadowSettings.atlasSize = 500; // borné à 512 par setSettings : la comparaison porte sur les réglages retenus
            auto shadowFeature = rd::ShadowFeature::create(scene.device(), *scene.library, *scene.pipelines, shaderDir(), shadowSettings);
            INFO((shadowFeature ? std::string() : shadowFeature.error().message));
            REQUIRE(shadowFeature.has_value());
            auto addedShadows = scene.renderer->addFeature(std::move(*shadowFeature));
            REQUIRE(addedShadows.has_value());
            auto *shadows = static_cast<rd::ShadowFeature *>(*addedShadows);
            shadows->setLights(&*scene.lights);
            rd::IblSettings iblSettings;
            iblSettings.cubeSize = 16;
            iblSettings.mipLevels = 3;
            iblSettings.samples = 16;
            iblSettings.brdfLutSize = 32;
            auto iblFeature = rd::IblFeature::create(scene.device(), *scene.library, *scene.pipelines, shaderDir(), iblSettings);
            REQUIRE(iblFeature.has_value());
            REQUIRE((*iblFeature)->setEnvironment(rd::uniformEquirect({0.1f, 0.1f, 0.2f}, 32, 16)).has_value());
            auto addedIbl = scene.renderer->addFeature(std::move(*iblFeature));
            REQUIRE(addedIbl.has_value());
            auto *ibl = static_cast<rd::IblFeature *>(*addedIbl);
            rd::GiSettings settings = fastSettings();
            settings.probesPerFrame = 16;
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());

            // Réglages réappliqués tels quels avant chaque image (lumière 0 : ses réglages par défaut, écrits explicitement).
            rd::ProbeSet probes;
            REQUIRE(probes.add({.position = {0.0f, 1.0f, 0.0f}, .radius = 2.0f, .irradiance = rd::ShIrradiance::uniform(glm::vec3(0.2f))})
                        .has_value());
            rd::LightShadowParams lightParams;
            float diffuse = 1.0f;
            rd::GiSettings giSettings = gi.settings();
            const auto reapply = [&]
            {
                REQUIRE(gi.setSettings(giSettings).has_value()); // GiFeature::setSettings aussi (revue de la PR #94)
                REQUIRE(shadows->setSettings(shadowSettings).has_value());
                shadows->setLightParams(0, lightParams);
                ibl->setIntensity(diffuse, 1.0f);
                ibl->setProbes(probes);
            };
            const auto renderUntilAsleepReapplying = [&]
            {
                int frames = 0;
                do
                {
                    reapply();
                    scene.render();
                    ++frames;
                } while (gi.stats().updating && frames < 400);
                REQUIRE_FALSE(gi.stats().updating);
                return frames;
            };
            const int first = renderUntilAsleepReapplying();
            INFO("asleep after ", first, " frames");
            const std::uint64_t shadowRevision = shadows->lightingRevision();
            const std::uint64_t iblRevision = ibl->lightingRevision();
            const std::uint64_t wakeups = gi.stats().wakeups;
            const std::uint64_t updates = gi.stats().probeUpdates;
            for (int i = 0; i < 10; ++i)
            {
                reapply();
                scene.render();
                CHECK(gi.stats().probesCaptured == 0);
                CHECK_FALSE(gi.stats().updating);
                CHECK(giPasses(scene) == 0);
            }
            CHECK(shadows->lightingRevision() == shadowRevision);
            CHECK(ibl->lightingRevision() == iblRevision);
            CHECK(gi.stats().wakeups == wakeups);
            CHECK(gi.stats().probeUpdates == updates);

            // Budget et ordonnancement de la GI changés : pas de réveil (l'image convergée ne change pas).
            giSettings.probesPerFrame = 8;
            giSettings.maxProbeAge = 240;
            reapply();
            scene.render();
            CHECK(gi.stats().wakeups == wakeups);
            CHECK(gi.stats().probesCaptured == 0);
            giSettings.probesPerFrame = 16;

            // Une valeur différente réveille les sondes dès l'image suivante : intensité de l'IBL, puis réglages des ombres.
            diffuse = 0.5f;
            reapply();
            CHECK(ibl->lightingRevision() == iblRevision + 1);
            scene.render();
            CHECK(gi.stats().wakeups == wakeups + 1);
            CHECK(gi.stats().probesCaptured == 16);
            renderUntilAsleepReapplying();
            shadowSettings.pcfRadius = 2;
            reapply();
            CHECK(shadows->lightingRevision() == shadowRevision + 1);
            scene.render();
            CHECK(gi.stats().wakeups == wakeups + 2);
            CHECK(gi.stats().probesCaptured == 16);
            renderUntilAsleepReapplying();
            giSettings.hysteresis = 0.8f; // un réglage de la GI qui change l'image convergée : réveil
            reapply();
            scene.render();
            CHECK(gi.stats().wakeups == wakeups + 3);
            CHECK(gi.stats().probesCaptured == 16);

            // Les deux autres setters : même valeur, révision inchangée ; valeur différente (un seul flottant), révision avancée.
            const std::uint64_t shadowBefore = shadows->lightingRevision();
            const std::uint64_t iblBefore = ibl->lightingRevision();
            lightParams.sourceRadius = 0.25f;
            shadows->setLightParams(0, lightParams);
            CHECK(shadows->lightingRevision() == shadowBefore + 1);
            shadows->setLightParams(0, lightParams);
            CHECK(shadows->lightingRevision() == shadowBefore + 1);
            rd::ProbeSet moved;
            REQUIRE(moved.add({.position = {0.0f, 1.25f, 0.0f}, .radius = 2.0f, .irradiance = rd::ShIrradiance::uniform(glm::vec3(0.2f))})
                        .has_value());
            ibl->setProbes(moved);
            CHECK(ibl->lightingRevision() == iblBefore + 1);
            ibl->setProbes(moved);
            CHECK(ibl->lightingRevision() == iblBefore + 1);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    // Revue de la PR #94 : les sondes ne dépendent pas de la caméra principale (G996) ; la déplacer ne doit pas les réveiller.
    TEST_CASE("GI M10-L6b on change (revue de la PR #94): in a still scene the camera moves and turns for 40 frames and no probe is "
              "captured")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            rd::ShadowSettings shadowSettings;
            shadowSettings.atlasSize = 512;
            auto shadowFeature = rd::ShadowFeature::create(scene.device(), *scene.library, *scene.pipelines, shaderDir(), shadowSettings);
            REQUIRE(shadowFeature.has_value());
            auto addedShadows = scene.renderer->addFeature(std::move(*shadowFeature));
            REQUIRE(addedShadows.has_value());
            static_cast<rd::ShadowFeature *>(*addedShadows)->setLights(&*scene.lights);
            rd::GiSettings settings = fastSettings();
            settings.probesPerFrame = 16;
            REQUIRE(settings.prioritizeCamera); // la priorité caméra ne choisit que l'ordre dans une phase, pas son ouverture
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());
            REQUIRE(gi.addReflectionProbe({.position = {0.0f, 1.5f, 0.0f}, .boxMin = {-2.0f, 0.0f, -2.0f}, .boxMax = {2.0f, 3.0f, 2.0f}})
                        .has_value());
            renderUntilAsleep(scene, gi);
            const std::uint64_t wakeups = gi.stats().wakeups;
            const std::uint64_t updates = gi.stats().probeUpdates;
            const std::uint64_t reflections = gi.stats().reflectionUpdates;
            const glm::vec3 start = scene.camera.position();
            for (int frame = 0; frame < 40; ++frame)
            {
                const float t = 0.1f * static_cast<float>(frame);
                scene.camera.setPosition(start + glm::vec3(0.8f * std::sin(t), -0.6f * std::sin(0.5f * t), -1.5f * t / 4.0f));
                scene.camera.lookAt({1.5f * std::cos(1.3f * t), 0.5f + 0.4f * std::sin(t), -1.5f * std::sin(1.3f * t)});
                scene.render();
                CHECK(gi.stats().probesCaptured == 0);
                CHECK(gi.stats().reflectionsCaptured == 0);
                CHECK_FALSE(gi.stats().updating);
                CHECK(giPasses(scene) == 0);
            }
            CHECK(gi.stats().wakeups == wakeups);
            CHECK(gi.stats().probeUpdates == updates);
            CHECK(gi.stats().reflectionUpdates == reflections);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    // Revue revuo de la PR #94 : même chose avec le rendu relatif à la caméra (REN-02), où la tranche du modèle de chaque dessin
    // (bloc ModelBlock) porte une translation relative à la caméra ; le résumé des dessins captés ne doit lire que le repère monde.
    // La lueur, elle, voyage dans le mot d'information du bloc : la changer réveille les sondes.
    TEST_CASE("GI M10-L6b on change (revue revuo de la PR #94): with camera-relative rendering the camera moves far and turns for 40 "
              "frames and no probe wakes up; a glow change still wakes them")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            scene.renderer->setCameraRelative(true);
            REQUIRE(scene.renderer->cameraRelative());
            rd::ShadowSettings shadowSettings;
            shadowSettings.atlasSize = 512;
            auto shadowFeature = rd::ShadowFeature::create(scene.device(), *scene.library, *scene.pipelines, shaderDir(), shadowSettings);
            REQUIRE(shadowFeature.has_value());
            auto addedShadows = scene.renderer->addFeature(std::move(*shadowFeature));
            REQUIRE(addedShadows.has_value());
            static_cast<rd::ShadowFeature *>(*addedShadows)->setLights(&*scene.lights);
            rd::GiSettings settings = fastSettings();
            settings.probesPerFrame = 16;
            REQUIRE(settings.updateMode == rd::GiUpdateMode::kOnChange);
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kSmallCornellVolume).has_value());
            REQUIRE(gi.addReflectionProbe({.position = {0.0f, 1.5f, 0.0f}, .boxMin = {-2.0f, 0.0f, -2.0f}, .boxMax = {2.0f, 3.0f, 2.0f}})
                        .has_value());
            renderUntilAsleep(scene, gi);
            const std::uint64_t wakeups = gi.stats().wakeups;
            const std::uint64_t updates = gi.stats().probeUpdates;
            const std::uint64_t reflections = gi.stats().reflectionUpdates;
            const glm::vec3 start = scene.camera.position();
            for (int frame = 0; frame < 40; ++frame)
            {
                // Jusqu'à une trentaine de mètres de la pièce : chaque image a une autre origine relative.
                const float t = 0.1f * static_cast<float>(frame);
                scene.camera.setPosition(start + glm::vec3(8.0f * std::sin(t), 3.0f * std::sin(0.5f * t), 30.0f * t / 4.0f));
                scene.camera.lookAt({1.5f * std::cos(1.3f * t), 0.5f + 0.4f * std::sin(t), -1.5f * std::sin(1.3f * t)});
                scene.render();
                CHECK(gi.stats().probesCaptured == 0);
                CHECK(gi.stats().reflectionsCaptured == 0);
                CHECK_FALSE(gi.stats().updating);
                CHECK(giPasses(scene) == 0);
            }
            CHECK(gi.stats().wakeups == wakeups);
            CHECK(gi.stats().probeUpdates == updates);
            CHECK(gi.stats().reflectionUpdates == reflections);

            // La lueur (info.z, info.w du bloc, lue par gi_capture.vert) change ce que voient les captures : réveil à l'image suivante.
            scene.meshes[4]->setGlow({1.0f, 0.5f, 0.2f, 2.0f}); // cornell.back
            scene.render();
            CHECK(gi.stats().wakeups == wakeups + 1);
            CHECK(gi.stats().probesCaptured == 16);
            CHECK(gi.stats().updating);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("GI M10-L6b GPU cost: per-frame time of the captures in a still scene (asleep) and during the phase after a change")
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
            rd::GiSettings settings;        // budget par défaut (8 sondes de 6 × 16²), kOnChange
            settings.convergencePasses = 8; // phase courte pour la mesure (125 sondes : 16 images par passage)
            rd::GiFeature &gi = scene.addGi(settings);
            REQUIRE(gi.setVolume(kCornellVolume).has_value());
            REQUIRE(gi.addReflectionProbe({.position = {0.0f, 1.5f, 0.0f}, .boxMin = {-2.0f, 0.0f, -2.0f}, .boxMax = {2.0f, 3.0f, 2.0f}})
                        .has_value());
            rd::ProfilerGpuTimerFactory timers(*scene.gpu.device);
            GpuTimerFactoryGuard guard;
            core::Profiler::SetGpuTimerFactory(&timers);
            const std::string prefix = scene.renderer->renderGraph().profilePrefix();
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {kSize, kSize}, "gi.cost");
            const auto frame = [&]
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
            };
            const auto ms = [&](const char *pass)
            { return std::chrono::duration<double, std::milli>(core::Profiler::GetLastTime(prefix + pass)).count(); };
            // Phase : moyenne des passes de l'éclairage global sur les images qui en ont.
            const auto phase = [&](int &frames)
            {
                double total = 0.0;
                int measured = 0;
                frames = 0;
                do
                {
                    frame();
                    ++frames;
                    if (gi.stats().probesCaptured > 0 || gi.stats().reflectionsCaptured > 0)
                    {
                        const double t = ms("gi.capture") + ms("gi.project") + ms("gi.reflection.capture") + ms("gi.reflection.filter");
                        if (t > 0.0)
                        {
                            total += t;
                            ++measured;
                        }
                    }
                } while (gi.stats().updating && frames < 1000);
                return measured > 0 ? total / measured : 0.0;
            };
            int firstFrames = 0;
            const double first = phase(firstFrames);
            REQUIRE_FALSE(gi.stats().updating);
            // Immobile : aucune passe de l'éclairage global (coût de capture nul), mesuré sur 30 images.
            int still = 0;
            for (int i = 0; i < 30; ++i)
            {
                frame();
                still += static_cast<int>(giPasses(scene));
            }
            CHECK(still == 0);
            moveCornellLight(scene, {0.8f, 2.4f, -0.5f});
            int secondFrames = 0;
            const double second = phase(secondFrames);
            MESSAGE(std::string(tests::backendName(backend)), " GI on change, budget ", settings.probesPerFrame, " probes x 6 x ",
                    settings.captureResolution, "^2, ", gi.stats().convergencePasses, " passes: first phase ", firstFrames, " frames at ",
                    first,
                    " ms/frame (captures + projection + reflection), still scene 0 GI passes over 30 frames (0 ms), after the "
                    "light moved ",
                    secondFrames, " frames at ", second, " ms/frame (scene ", ms("scene"), " ms)");
            CHECK(firstFrames >= 8 * 125 / 8);
            CHECK(secondFrames >= 8 * 125 / 8);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}

// ── M10 L7 (REN-16) : éclairage précalculé ─────────────────────────────────────────────────────────────────────────────
namespace
{

// Rend la lumière de la boîte de Cornell Static (rôle Mixed : rebonds cuits, direct en temps réel) ou Baked (tout cuit).
void setCornellLight(GiScene &scene, rd::LightMobility mobility, rd::ShadowMode mode)
{
    const rd::Light *current = scene.lights->light(0);
    REQUIRE(current != nullptr);
    rd::Light light = *current;
    light.mobility = mobility;
    light.shadowMode = mode;
    REQUIRE(scene.lights->setLight(0, light).has_value());
    REQUIRE(scene.lights->upload().has_value());
}

struct BakeRun
{
    rd::BakedLighting data;
    int frames = 0;
    std::uint32_t planned = 0;
    double milliseconds = 0.0;
};

// Cuisson de la grille (et des sondes de reflet) posée dans `scene.gi`, image par image jusqu'à la fin.
BakeRun bake(GiScene &scene, const rd::GiBakeSettings &settings)
{
    REQUIRE(scene.gi != nullptr);
    BakeRun run;
    const auto started = std::chrono::steady_clock::now();
    auto baking = rd::GiBake::begin(*scene.gi, *scene.lights, settings);
    INFO((baking ? std::string() : baking.error().message));
    REQUIRE(baking.has_value());
    CHECK((scene.lights->bakedLighting() == rd::BakedLightingState::kBaking));
    run.planned = baking->plannedFrames();
    while (!baking->update() && run.frames < 400)
    {
        scene.render();
        ++run.frames;
    }
    REQUIRE(baking->done());
    auto data = baking->finish();
    INFO((data ? std::string() : data.error().message));
    REQUIRE(data.has_value());
    run.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    run.data = std::move(*data);
    CHECK((scene.lights->bakedLighting() == rd::BakedLightingState::kNone)); // état d'avant rendu
    CHECK(scene.gi->settings().dynamicUpdates);                              // réglages d'avant rendus
    return run;
}

// Plus grand écart entre deux grilles (harmoniques et moments).
float largestVolumeDifference(const rd::IrradianceVolumeData &a, const rd::IrradianceVolumeData &b)
{
    REQUIRE(a.irradiance.size() == b.irradiance.size());
    REQUIRE(a.visibility.size() == b.visibility.size());
    float largest = 0.0f;
    for (std::size_t p = 0; p < a.irradiance.size(); ++p)
    {
        for (std::size_t k = 0; k < 9; ++k)
        {
            const glm::vec3 d = glm::abs(a.irradiance[p].coefficients[k] - b.irradiance[p].coefficients[k]);
            largest = std::max({largest, d.x, d.y, d.z});
        }
        largest = std::max(largest, std::abs(a.state[p] - b.state[p]));
    }
    for (std::size_t t = 0; t < a.visibility.size(); ++t)
    {
        const glm::vec2 d = glm::abs(a.visibility[t] - b.visibility[t]);
        largest = std::max({largest, d.x, d.y});
    }
    return largest;
}

rd::GiSettings frozenSettings()
{
    rd::GiSettings s = fastSettings();
    s.dynamicUpdates = false;
    return s;
}

} // namespace

TEST_SUITE("renderer/baked-lighting/gpu")
{
    TEST_CASE("Baked lighting: baked, saved and reloaded without any capture, the volume gives the image of the converged dynamic "
              "volume; two bakes of the same scene give the same data")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            setCornellLight(scene, rd::LightMobility::kStatic, rd::ShadowMode::kNone); // Mixed : rebonds cuits
            const std::array<std::pair<int, int>, 4> points = {scene.pixelOf({-1.6f, 0.0f, 0.0f}), scene.pixelOf({1.6f, 0.0f, 0.0f}),
                                                               scene.pixelOf({0.0f, 0.0f, 0.5f}), scene.pixelOf({0.0f, 1.5f, -2.0f})};

            const auto plainRed = scene.at(scene.render(), points[0]); // sans éclairage global
            // Référence : la grille dynamique convergée (même résolution de capture que la cuisson).
            rd::GiSettings dynamic = fastSettings();
            rd::GiFeature &live = scene.addGi(dynamic);
            REQUIRE(live.setVolume(kCornellVolume).has_value());
            const TextureHandle reference = scene.render(30);
            std::array<std::array<int, 3>, 4> expected{};
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                expected[i] = scene.at(reference, points[i]);
            }
            scene.removeGi();

            rd::GiFeature &gi = scene.addGi(fastSettings());
            REQUIRE(gi.setVolume(kCornellVolume).has_value());
            const BakeRun first = bake(scene, {.bounces = 8, .captureResolution = 16});
            MESSAGE(std::string(tests::backendName(backend)),
                    " bake of the Cornell box (125 probes, 8 bounces, 6 x 16^2 per probe, "
                    "6 draws): ",
                    first.frames, " frames, ", first.milliseconds, " ms (shared GPU: indicative)");
            CHECK(first.frames == static_cast<int>(first.planned));
            REQUIRE(first.data.volume.has_value());
            CHECK(first.data.reflections.empty());
            CHECK(std::ranges::count(first.data.volume->state, rd::kProbeValid) > 0);

            // Fichier : écrit, relu, mêmes octets.
            const fs::path file =
                fs::temp_directory_path() / ("orosmo_l7_cornell_" + std::string(tests::backendName(backend)) + ".oglight");
            REQUIRE(rd::saveBakedLighting(file, first.data).has_value());
            auto loaded = rd::loadBakedLighting(file);
            INFO((loaded ? std::string() : loaded.error().message));
            REQUIRE(loaded.has_value());
            CHECK(rd::encodeBakedLighting(*loaded) == rd::encodeBakedLighting(first.data));
            std::error_code ec;
            fs::remove(file, ec);

            // Rechargée sans capture : l'image de la grille dynamique convergée.
            scene.removeGi();
            rd::GiFeature &frozen = scene.addGi(frozenSettings());
            auto applied = rd::applyBakedLighting(frozen, &*scene.lights, *loaded);
            REQUIRE(applied.has_value());
            CHECK((scene.lights->bakedLighting() == rd::BakedLightingState::kLoaded));
            REQUIRE(scene.lights->upload().has_value());
            const TextureHandle reloaded = scene.render();
            CHECK(frozen.stats().probesCaptured == 0);
            CHECK_FALSE(frozen.wantsSceneGeometry());
            int largestPixel = 0;
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                const auto got = scene.at(reloaded, points[i]);
                INFO("point ", i, ": dynamic ", expected[i][0], " ", expected[i][1], " ", expected[i][2], ", baked ", got[0], " ", got[1],
                     " ", got[2]);
                CHECK(diff(got, expected[i]) <= 6);
                largestPixel = std::max(largestPixel, diff(got, expected[i]));
            }
            CHECK(scene.at(reloaded, points[0])[0] > plainRed[0] + 8); // le rebond du mur rouge est bien dans les données cuites
            MESSAGE(std::string(tests::backendName(backend)), " baked and reloaded vs converged dynamic volume: largest difference ",
                    largestPixel, " / 255 on the points checked");

            // Déterminisme : une seconde cuisson (plugin neuf) donne les mêmes données.
            scene.lights->setBakedLighting(rd::BakedLightingState::kNone);
            scene.removeGi();
            rd::GiFeature &again = scene.addGi(fastSettings());
            REQUIRE(again.setVolume(kCornellVolume).has_value());
            const BakeRun second = bake(scene, {.bounces = 8, .captureResolution = 16});
            REQUIRE(second.data.volume.has_value());
            const float largest = largestVolumeDifference(*first.data.volume, *second.data.volume);
            const bool identical = rd::encodeBakedLighting(first.data) == rd::encodeBakedLighting(second.data);
            MESSAGE(std::string(tests::backendName(backend)), " two bakes: largest difference ", largest,
                    identical ? " (identical bytes)" : " (not bit for bit)", "; second bake ", second.milliseconds,
                    " ms (pipelines already made)");
            CHECK(largest <= 1e-4f);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("Baked light: once the baked lighting is loaded it neither lights nor casts a shadow in real time (an empty light in the "
              "buffer, no shadow view); its direct light comes from the volume; without baked data it falls back to real time")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            rd::ShadowSettings shadowSettings;
            shadowSettings.atlasSize = 512;
            auto shadowFeature = rd::ShadowFeature::create(scene.device(), *scene.library, *scene.pipelines, shaderDir(), shadowSettings);
            INFO((shadowFeature ? std::string() : shadowFeature.error().message));
            REQUIRE(shadowFeature.has_value());
            auto added = scene.renderer->addFeature(std::move(*shadowFeature));
            REQUIRE(added.has_value());
            auto *shadows = static_cast<rd::ShadowFeature *>(*added);
            shadows->setLights(&*scene.lights);
            setCornellLight(scene, rd::LightMobility::kStatic, rd::ShadowMode::kBaked);
            const auto floor = scene.pixelOf({0.0f, 0.0f, 0.5f});
            const auto wall = scene.pixelOf({0.0f, 1.5f, -2.0f});

            // Sans données cuites : repli en temps réel (lumière et ombre), statut kBakedFallback.
            const TextureHandle realtime = scene.render(2);
            const auto realtimeFloor = scene.at(realtime, floor);
            const auto realtimeWall = scene.at(realtime, wall);
            CHECK((shadows->lightStatus(0) == rd::ShadowStatus::kBakedFallback));
            CHECK(shadows->stats().views == 6); // ponctuelle : six faces
            CHECK(realtimeFloor[0] > 40);

            rd::GiFeature &gi = scene.addGi(fastSettings());
            REQUIRE(gi.setVolume(kCornellVolume).has_value());
            const BakeRun run = bake(scene, {.bounces = 4, .captureResolution = 16});
            scene.removeGi();
            rd::GiFeature &frozen = scene.addGi(frozenSettings());
            REQUIRE(rd::applyBakedLighting(frozen, &*scene.lights, run.data).has_value());
            REQUIRE(scene.lights->upload().has_value());
            const TextureHandle baked = scene.render(2);
            const auto bakedFloor = scene.at(baked, floor);
            const auto bakedWall = scene.at(baked, wall);
            MESSAGE(std::string(tests::backendName(backend)), " Baked light, floor: real time ", realtimeFloor[0], " ", realtimeFloor[1],
                    " ", realtimeFloor[2], ", baked ", bakedFloor[0], " ", bakedFloor[1], " ", bakedFloor[2], "; back wall: real time ",
                    realtimeWall[0], ", baked ", bakedWall[0]);
            // Plus de temps réel : statut kBaked, aucune vue d'ombre, une lumière vide dans le tampon.
            CHECK((shadows->lightStatus(0) == rd::ShadowStatus::kBaked));
            CHECK(shadows->stats().views == 0);
            auto gpuLight = scene.lights->buffer().read(rd::kLightArrayOffset, sizeof(rd::GpuLight));
            REQUIRE(gpuLight.has_value());
            std::int32_t type = -1;
            std::memcpy(&type, gpuLight->data(), sizeof type);
            CHECK(type == 0);
            // Son direct vient de la grille (basse fréquence) : du même ordre que le temps réel.
            CHECK(bakedFloor[0] > realtimeFloor[0] / 2);
            CHECK(bakedFloor[0] < realtimeFloor[0] * 2 + 20);
            CHECK(bakedWall[0] > realtimeWall[0] / 2);

            // Grille éteinte : la lumière Baked n'apporte plus rien du tout (ambiante nulle) : aucun apport en temps réel.
            frozen.setEnabled(false);
            const auto dark = scene.at(scene.render(), floor);
            CHECK(*std::ranges::max_element(dark) <= 2);
            frozen.setEnabled(true);

            // Données retirées (état kNone) : la lumière éclaire de nouveau en temps réel.
            scene.removeGi();
            scene.lights->setBakedLighting(rd::BakedLightingState::kNone);
            REQUIRE(scene.lights->upload().has_value());
            const auto back = scene.at(scene.render(2), floor);
            CHECK(diff(back, realtimeFloor) <= 2);
            CHECK((shadows->lightStatus(0) == rd::ShadowStatus::kBakedFallback));
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("Baked lighting without compute: on a device that reports no compute shaders, dynamic GI and baking are refused, but a "
              "baked volume loads and gives the same image")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::BakedLighting data;
            std::array<std::pair<int, int>, 3> points{};
            std::array<std::array<int, 3>, 3> expected{};
            {
                GiScene scene(backend);
                REQUIRE(scene.gpu.device);
                buildCornell(scene);
                setCornellLight(scene, rd::LightMobility::kStatic, rd::ShadowMode::kNone);
                points = {scene.pixelOf({-1.6f, 0.0f, 0.0f}), scene.pixelOf({1.6f, 0.0f, 0.0f}), scene.pixelOf({0.0f, 1.5f, -2.0f})};
                rd::GiFeature &gi = scene.addGi(fastSettings());
                REQUIRE(gi.setVolume(kCornellVolume).has_value());
                data = bake(scene, {.bounces = 4, .captureResolution = 16}).data;
                scene.removeGi();
                rd::GiFeature &frozen = scene.addGi(frozenSettings());
                REQUIRE(rd::applyBakedLighting(frozen, &*scene.lights, data).has_value());
                REQUIRE(scene.lights->upload().has_value());
                const TextureHandle image = scene.render();
                for (std::size_t i = 0; i < points.size(); ++i)
                {
                    expected[i] = scene.at(image, points[i]);
                }
                CHECK(scene.gpu.device->validationErrorCount() == 0);
            }
            GiScene scene(backend, true);
            REQUIRE(scene.gpu.device);
            REQUIRE_FALSE(scene.device().capabilities().compute);
            buildCornell(scene);
            setCornellLight(scene, rd::LightMobility::kStatic, rd::ShadowMode::kNone);
            auto refused = rd::GiFeature::create(scene.device(), *scene.library, *scene.pipelines, shaderDir(), fastSettings());
            REQUIRE_FALSE(refused.has_value());
            CHECK((refused.error().code == ErrorCode::kUnsupported));
            rd::GiFeature &gi = scene.addGi(frozenSettings());
            CHECK_FALSE(gi.canCapture());
            CHECK((gi.setSettings(fastSettings()).error().code == ErrorCode::kUnsupported));
            REQUIRE(gi.setVolume(kCornellVolume).has_value());
            auto baking = rd::GiBake::begin(gi, *scene.lights);
            REQUIRE_FALSE(baking.has_value());
            CHECK((baking.error().code == ErrorCode::kUnsupported));
            gi.clearVolume();
            REQUIRE(rd::applyBakedLighting(gi, &*scene.lights, data).has_value());
            REQUIRE(scene.lights->upload().has_value());
            const TextureHandle image = scene.render();
            CHECK(gi.stats().probesCaptured == 0);
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                const auto got = scene.at(image, points[i]);
                INFO("point ", i, ": with compute ", expected[i][0], " ", expected[i][1], " ", expected[i][2], ", without ", got[0], " ",
                     got[1], " ", got[2]);
                CHECK(diff(got, expected[i]) <= 2);
            }
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}

// ── M10 bis L12 : éclairage global à plusieurs grilles (REN-15, REN-16) ──────────────────────────────────────────────────
namespace
{

// Grille dont toutes les sondes sont valides, d'irradiance uniforme `color`, rien ne cache rien.
rd::IrradianceVolumeData uniformVolume(const rd::IrradianceVolumeDesc &desc, const glm::vec3 &color)
{
    auto layout = rd::IrradianceVolumeLayout::create(desc);
    REQUIRE(layout.has_value());
    rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(*layout);
    for (std::uint32_t p = 0; p < layout->probeCount(); ++p)
    {
        data.irradiance[p] = rd::ShIrradiance::uniform(color);
        data.state[p] = rd::kProbeValid;
    }
    for (glm::vec2 &m : data.visibility)
    {
        m = glm::vec2(1000.0f, 1000.0f * 1000.0f);
    }
    return data;
}

// Sol blanc vu de dessus, sans lumière ni ambiante : seule la lumière des grilles l'éclaire.
void buildFloor(GiScene &scene)
{
    scene.add(box({0.0f, -0.1f, 0.0f}, {2.5f, 0.1f, 2.5f}, glm::vec3(0.75f), "l12.floor"));
    scene.camera.setPosition({0.0f, 2.4f, 0.001f});
    scene.camera.lookAt({0.0f, 0.0f, 0.0f});
}

constexpr rd::IrradianceVolumeDesc kCoarse{.boxMin = {-2.0f, -0.5f, -2.0f}, .boxMax = {2.0f, 1.0f, 2.0f}, .spacing = 1.0f};
constexpr rd::IrradianceVolumeDesc kFine{.boxMin = {-0.6f, -0.3f, -0.6f}, .boxMax = {0.6f, 0.3f, 0.6f}, .spacing = 0.3f};
// Loin de tout (aucun pixel) et plus fin : premier dans l'ordre de lecture, poids nul partout.
constexpr rd::IrradianceVolumeDesc kFar{.boxMin = {40.0f, 0.0f, 40.0f}, .boxMax = {42.0f, 1.0f, 42.0f}, .spacing = 0.25f};

} // namespace

TEST_SUITE("renderer/gi/gpu")
{
    TEST_CASE("M10bis-L12 several volumes (loaded data, no capture): one volume gives the same image byte for byte through every "
              "API (setVolumeData, setVolumesData, addVolumeData, with a far finer volume); two overlapping volumes: the finer wins "
              "inside its box, the coarser outside, blended over half a cell; equal spacings: the first added wins")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildFloor(scene);
            const rd::IrradianceVolumeData coarse = uniformVolume(kCoarse, {0.1f, 0.8f, 0.1f});
            const rd::IrradianceVolumeData fine = uniformVolume(kFine, {0.9f, 0.1f, 0.1f});
            const rd::IrradianceVolumeData blue = uniformVolume(kFine, {0.1f, 0.1f, 0.9f});
            const rd::IrradianceVolumeData far = uniformVolume(kFar, {1.0f, 1.0f, 1.0f});

            // Une grille, par l'API de L6.
            rd::GiFeature &gi = scene.addGi(frozenSettings());
            REQUIRE(gi.setVolumeData(coarse).has_value());
            CHECK(gi.volumeCount() == 1);
            const std::vector<std::uint8_t> single = readImage(scene, scene.render());
            CHECK(gi.stats().grids == 1);
            CHECK(gi.stats().probesCaptured == 0);
            // Par setVolumesData, par addVolumeData, puis avec une grille de plus, loin : la même image, octet pour octet.
            REQUIRE(gi.setVolumesData(std::span(&coarse, 1)).has_value());
            CHECK(maxImageDifference(readImage(scene, scene.render()), single) == 0);
            gi.clearVolume();
            CHECK(gi.volumeCount() == 0);
            auto first = gi.addVolumeData(coarse);
            REQUIRE(first.has_value());
            CHECK(maxImageDifference(readImage(scene, scene.render()), single) == 0);
            auto farId = gi.addVolumeData(far);
            REQUIRE(farId.has_value());
            const std::vector<std::uint8_t> withFar = readImage(scene, scene.render());
            CHECK(gi.stats().grids == 2);
            CHECK(gi.readOrder().front() == 1); // la grille lointaine, plus fine, est lue d'abord (poids nul ici)
            CHECK(maxImageDifference(withFar, single) == 0);
            gi.removeVolume(*farId);
            CHECK(gi.volumeIds() == std::vector<rd::GiFeature::VolumeId>{*first});

            // Deux grilles qui se chevauchent : le centre (dans la fine) rouge, le bord (hors de la fine) vert.
            auto fineId = gi.addVolumeData(fine);
            REQUIRE(fineId.has_value());
            const TextureHandle both = scene.render();
            const auto center = scene.at(both, scene.pixelOf({0.0f, 0.0f, 0.0f}));
            const auto outer = scene.at(both, scene.pixelOf({1.4f, 0.0f, 0.0f}));
            const auto border = scene.at(both, scene.pixelOf({0.675f, 0.0f, 0.0f})); // un quart de cellule fine hors de sa boîte
            const auto plain = scene.at(scene.render(), scene.pixelOf({1.4f, 0.0f, 0.0f}));
            INFO("center ", center[0], " ", center[1], " ", center[2], ", border ", border[0], " ", border[1], " ", border[2], ", outer ",
                 outer[0], " ", outer[1], " ", outer[2]);
            CHECK(center[0] > center[1] + 60); // la fine l'emporte
            CHECK(outer[1] > outer[0] + 60);   // la grossière dehors
            CHECK(diff(outer, plain) == 0);
            CHECK(border[0] > outer[0] + 20); // fondu : entre les deux
            CHECK(border[1] > center[1] + 20);
            CHECK(border[0] < center[0] - 10);
            CHECK(border[1] < outer[1] - 10);
            // Dans la grille grossière, hors de la fine : la même image qu'avec la grossière seule.
            CHECK(diff(outer, scene.at(scene.render(), scene.pixelOf({1.4f, 0.0f, 0.0f}))) == 0);
            {
                const auto alone = single;
                const std::vector<std::uint8_t> now = readImage(scene, scene.render());
                const auto [ox, oy] = scene.pixelOf({1.4f, 0.0f, 0.0f});
                const std::size_t at = (static_cast<std::size_t>(oy) * kSize + static_cast<std::size_t>(ox)) * 4;
                CHECK(now[at] == alone[at]);
                CHECK(now[at + 1] == alone[at + 1]);
            }

            // Même espacement : la première ajoutée l'emporte (rouge), puis, la rouge retirée, la bleue.
            auto blueId = gi.addVolumeData(blue);
            REQUIRE(blueId.has_value());
            CHECK(diff(scene.at(scene.render(), scene.pixelOf({0.0f, 0.0f, 0.0f})), center) == 0);
            gi.removeVolume(*fineId);
            const auto blueCenter = scene.at(scene.render(), scene.pixelOf({0.0f, 0.0f, 0.0f}));
            CHECK(blueCenter[2] > blueCenter[0] + 60);
            // Huit volumes au plus.
            for (int i = 0; gi.volumeCount() < rd::kMaxGiVolumes; ++i)
            {
                REQUIRE(gi.addVolumeData(uniformVolume({.boxMin = glm::vec3(100.0f + 3.0f * static_cast<float>(i)),
                                                        .boxMax = glm::vec3(101.0f + 3.0f * static_cast<float>(i)),
                                                        .spacing = 1.0f},
                                                       glm::vec3(1.0f)))
                            .has_value());
            }
            auto ninth = gi.addVolumeData(far);
            REQUIRE_FALSE(ninth.has_value());
            CHECK((ninth.error().code == core::ErrorCode::kOutOfRange));
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10bis-L12 dynamic: two volumes share one capture budget and both converge; a cascade around the camera converges, "
              "then a step of one cell captures only the slice that came in; cascades off once the volumes are no longer captured "
              "(baked data), unless keepWithBakedData")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            rd::GiSettings settings = fastSettings();
            settings.probesPerFrame = 16;
            settings.convergencePasses = 3; // peu d'images (rendu logiciel de la CI) : le cas vérifie le partage, pas la convergence
            rd::GiFeature &gi = scene.addGi(settings);
            auto big = gi.addVolume(kSmallCornellVolume); // 27 sondes
            REQUIRE(big.has_value());
            auto small = gi.addVolume({.boxMin = {-1.5f, 0.2f, -1.5f}, .boxMax = {-0.5f, 1.2f, -0.5f}, .spacing = 0.5f}); // 27 sondes
            REQUIRE(small.has_value());
            CHECK(gi.volumeProbeCount() == 54);
            CHECK(gi.scheduler().probeCount() == 54);
            int frames = 0;
            std::uint64_t captured = 0;
            do
            {
                scene.render();
                CHECK(gi.stats().probesCaptured <= 16); // un seul budget pour les deux grilles
                captured += gi.stats().probesCaptured;
                ++frames;
            } while (gi.stats().updating && frames < 100);
            INFO("two volumes still update after ", frames, " frames (54 probes, 16 per frame, 3 passes: 11 expected)");
            REQUIRE_FALSE(gi.stats().updating);
            const std::uint32_t passes = gi.stats().convergencePasses;
            CHECK(passes == 3);
            CHECK(captured >= std::uint64_t{54} * passes);
            for (const rd::GiFeature::VolumeId id : {*big, *small})
            {
                auto data = gi.readVolumeData(id);
                REQUIRE(data.has_value());
                CHECK(std::ranges::count(data->state, rd::kProbeEmpty) == 0); // chaque sonde des deux grilles capturée
            }
            CHECK(gi.stats().grids == 2);

            // Une cascade de 4 × 4 × 4 sondes à 0,5 m : premier placement, convergée comme une grille neuve.
            REQUIRE(gi.setCascades({.count = 1, .spacing = 0.5f, .scale = 2.0f, .probesPerAxis = 4}).has_value());
            CHECK(gi.cascadesActive());
            CHECK(gi.scheduler().probeCount() == 118);
            renderUntilAsleep(scene, gi);
            CHECK(gi.stats().grids == 3);
            REQUIRE(gi.cascade(0) != nullptr);
            CHECK(gi.cascade(0)->placed());
            // Les volumes gardent leurs données (rien recapturé à zéro) : leurs sondes sont toujours valides.
            {
                auto data = gi.readVolumeData(*big);
                REQUIRE(data.has_value());
                CHECK(std::ranges::count(data->state, rd::kProbeEmpty) == 0);
            }
            const std::uint64_t before = gi.stats().probeUpdates;
            const glm::ivec3 origin = gi.cascade(0)->origin();
            // Un pas d'une cellule de la cascade en x : une tranche de 16 sondes entre, elle seule est capturée (2 passages).
            scene.camera.setPosition({0.5f, 2.2f, 1.8f});
            scene.camera.lookAt({0.5f, 0.0f, -0.2f});
            scene.render();
            CHECK(gi.stats().probesScrolled == 16);
            CHECK(gi.cascade(0)->origin() == origin + glm::ivec3(1, 0, 0));
            CHECK(gi.stats().pendingProbes == 16);
            const int after = renderUntilAsleep(scene, gi);
            CHECK(after == 1); // 16 sondes, budget 16, 2 passages : cette image et la précédente
            CHECK(gi.stats().probeUpdates - before == 32);
            CHECK(gi.stats().scrolledProbeTotal == 64 + 16);

            // Revue de la PR #148 : plugin éteint, le défilement attend (rien de vidé ni déplacé) ; rallumé, la tranche entrée
            // depuis est reprise.
            gi.setEnabled(false);
            const glm::ivec3 kept = gi.cascade(0)->origin();
            scene.camera.setPosition({1.0f, 2.2f, 1.8f});
            scene.camera.lookAt({1.0f, 0.0f, -0.2f});
            scene.render();
            CHECK(gi.stats().probesScrolled == 0);
            CHECK(gi.cascade(0)->origin() == kept);
            gi.setEnabled(true);
            scene.render();
            CHECK(gi.stats().probesScrolled == 16);
            CHECK(gi.cascade(0)->origin() == kept + glm::ivec3(1, 0, 0));
            renderUntilAsleep(scene, gi);

            // Données cuites (plus de capture des grilles) : cascades coupées (A139 Q16), sauf keepWithBakedData.
            rd::GiSettings frozen = gi.settings();
            frozen.dynamicUpdates = false;
            REQUIRE(gi.setSettings(frozen).has_value());
            CHECK_FALSE(gi.cascadesActive());
            scene.render();
            CHECK(gi.stats().grids == 2);
            CHECK(gi.scheduler().probeCount() == 0);
            CHECK_FALSE(gi.wantsSceneGeometry());
            rd::GiCascadeSettings keep = gi.cascades();
            keep.keepWithBakedData = true;
            REQUIRE(gi.setCascades(keep).has_value());
            CHECK(gi.cascadesActive());
            CHECK(gi.scheduler().probeCount() == 64); // seules les cascades sont capturées
            scene.render();
            CHECK(gi.stats().grids == 3);
            CHECK(gi.stats().probesScrolled == 64); // reprise complète (données d'avant la coupure)
            renderUntilAsleep(scene, gi);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10bis-L12 limits (review of PR #148): cascades that are off are not stored and do not count against the 32768 "
              "probes of baked data; a refused baked file keeps the mode before; a grid that starts mid-row of the atlas with full rows "
              "reads back exactly")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            auto layout = rd::IrradianceVolumeLayout::create({.boxMin = glm::vec3(-3.1f), .boxMax = glm::vec3(3.1f), .spacing = 0.2f});
            REQUIRE(layout.has_value());
            REQUIRE(layout->probeCount() == rd::kMaxIrradianceProbes);
            rd::BakedLighting full;
            full.volume = rd::IrradianceVolumeData::empty(*layout);
            const rd::GiCascadeSettings four{.count = 4, .spacing = 0.5f, .scale = 2.0f, .probesPerAxis = 8}; // 2048 sondes

            // Cascades gardées avec les données cuites : 32768 + 2048 sondes, refusé ; captures, cascades et volumes d'avant gardés.
            {
                rd::GiFeature &gi = scene.addGi(fastSettings());
                rd::GiCascadeSettings keep = four;
                keep.keepWithBakedData = true;
                REQUIRE(gi.setCascades(keep).has_value());
                REQUIRE(gi.addVolume(kSmallCornellVolume).has_value());
                auto refused = rd::applyBakedLighting(gi, nullptr, full);
                REQUIRE_FALSE(refused.has_value());
                CHECK((refused.error().code == core::ErrorCode::kOutOfRange));
                CHECK(gi.settings().dynamicUpdates); // le mode d'avant
                CHECK(gi.cascadesActive());
                CHECK(gi.volumeProbeCount() == 27);
                scene.render();
                CHECK(gi.stats().grids == 5);
                scene.removeGi();
            }
            // Cascades coupées par les données cuites : pas rangées, le fichier de 32768 sondes est lu.
            {
                rd::GiFeature &gi = scene.addGi(fastSettings());
                REQUIRE(gi.setCascades(four).has_value());
                REQUIRE(gi.cascade(3) != nullptr);
                auto loaded = rd::applyBakedLighting(gi, nullptr, full);
                INFO((loaded ? std::string() : loaded.error().message));
                REQUIRE(loaded.has_value());
                CHECK(gi.volumeProbeCount() == rd::kMaxIrradianceProbes);
                CHECK_FALSE(gi.cascadesActive());
                CHECK(gi.cascade(0) == nullptr); // pas rangées
                CHECK(gi.cascades().count == 4); // réglage gardé
                // Les garder maintenant dépasserait la limite : refusé, réglage d'avant gardé.
                rd::GiCascadeSettings keep = four;
                keep.keepWithBakedData = true;
                auto more = gi.setCascades(keep);
                REQUIRE_FALSE(more.has_value());
                CHECK((more.error().code == core::ErrorCode::kOutOfRange));
                CHECK_FALSE(gi.cascades().keepWithBakedData);
                scene.render();
                CHECK(gi.stats().grids == 1);
                // Captures rallumées sans le volume : les cascades sont rangées de nouveau.
                gi.clearVolume();
                rd::GiSettings dynamic = gi.settings();
                dynamic.dynamicUpdates = true;
                REQUIRE(gi.setSettings(dynamic).has_value());
                CHECK(gi.cascadesActive());
                REQUIRE(gi.cascade(3) != nullptr);
                scene.render();
                CHECK(gi.stats().grids == 4);
                scene.removeGi();
            }
            // Atlas : 27 sondes, puis une grille de 150 (fin de la ligne 0, ligne 1 complète, début de la ligne 2), relue exactement.
            {
                rd::GiFeature &gi = scene.addGi(frozenSettings());
                REQUIRE(gi.addVolume(kSmallCornellVolume).has_value());
                auto wide = rd::IrradianceVolumeLayout::create({.boxMin = glm::vec3(-2.0f), .boxMax = {2.0f, 2.0f, 3.0f}, .spacing = 1.0f});
                REQUIRE(wide.has_value());
                REQUIRE(wide->probeCount() == 150);
                rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(*wide);
                for (std::uint32_t p = 0; p < 150; ++p)
                {
                    data.irradiance[p] = rd::ShIrradiance::uniform(glm::vec3(static_cast<float>(p) / 150.0f, 0.5f, 0.25f));
                    data.state[p] = rd::kProbeValid;
                    for (std::uint32_t i = 0; i < rd::kGiVisibilityTexels * rd::kGiVisibilityTexels; ++i)
                    {
                        data.visibility[std::size_t{p} * rd::kGiVisibilityTexels * rd::kGiVisibilityTexels + i] =
                            glm::vec2(static_cast<float>(p), static_cast<float>(i)); // entiers : exacts en demi-précision
                    }
                }
                auto id = gi.addVolumeData(data);
                REQUIRE(id.has_value());
                auto back = gi.readVolumeData(*id);
                REQUIRE(back.has_value());
                CHECK(back->visibility == data.visibility);
                CHECK(back->state == data.state);
                CHECK(largestVolumeDifference(*back, data) == 0.0f);
                scene.removeGi();
            }
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}

TEST_SUITE("renderer/baked-lighting/gpu")
{
    TEST_CASE("M10bis-L12 bake of two volumes: both baked together (the same data at two bakes), written as one OGBL v2 file with "
              "two OGIV, read back without any capture (the same image as the data applied, cascades off); a one-volume file is "
              "still read")
    {
        FOR_EACH_BACKEND(backend)
        {
            GiScene scene(backend);
            REQUIRE(scene.gpu.device);
            buildCornell(scene);
            setCornellLight(scene, rd::LightMobility::kStatic, rd::ShadowMode::kNone);
            const rd::IrradianceVolumeDesc corner{.boxMin = {-1.8f, 0.2f, -1.8f}, .boxMax = {-0.6f, 1.4f, -0.6f}, .spacing = 0.6f};
            const auto bakeTwice = [&]()
            {
                rd::GiFeature &gi = scene.addGi(fastSettings());
                REQUIRE(gi.addVolume(kSmallCornellVolume).has_value());
                REQUIRE(gi.addVolume(corner).has_value());
                REQUIRE(gi.setCascades({.count = 1, .probesPerAxis = 4}).has_value()); // coupées pendant la cuisson
                BakeRun run = bake(scene, {.bounces = 4, .captureResolution = 16});
                CHECK(gi.cascades().count == 1); // rendues après
                CHECK(run.frames == static_cast<int>(run.planned));
                scene.removeGi();
                return run;
            };
            const BakeRun first = bakeTwice();
            REQUIRE(first.data.volume.has_value());
            REQUIRE(first.data.additionalVolumes.size() == 1);
            CHECK(first.data.volume->layout.probeCount() == 27);
            CHECK(first.data.additionalVolumes[0].layout.probeCount() == 27);
            CHECK(std::ranges::count(first.data.additionalVolumes[0].state, rd::kProbeEmpty) == 0);
            const BakeRun second = bakeTwice();
            REQUIRE(second.data.additionalVolumes.size() == 1);
            const float largest = std::max(largestVolumeDifference(*first.data.volume, *second.data.volume),
                                           largestVolumeDifference(first.data.additionalVolumes[0], second.data.additionalVolumes[0]));
            const bool identical = rd::encodeBakedLighting(first.data) == rd::encodeBakedLighting(second.data);
            MESSAGE(std::string(tests::backendName(backend)), " two bakes of two volumes: largest difference ", largest,
                    identical ? " (identical bytes)" : " (not bit for bit)");
            CHECK(largest <= 1e-4f);

            // Fichier : deux OGIV, relu tel quel.
            const fs::path file =
                fs::temp_directory_path() / ("orosmo_l12_two_volumes_" + std::string(tests::backendName(backend)) + ".oglight");
            REQUIRE(rd::saveBakedLighting(file, first.data).has_value());
            auto loaded = rd::loadBakedLighting(file);
            REQUIRE(loaded.has_value());
            CHECK(rd::encodeBakedLighting(*loaded) == rd::encodeBakedLighting(first.data));
            std::error_code ec;
            fs::remove(file, ec);

            // Relu sans capture (même avec des cascades demandées : coupées) : l'image des données appliquées.
            rd::GiFeature &frozen = scene.addGi(frozenSettings());
            REQUIRE(frozen.setCascades({.count = 2, .probesPerAxis = 4}).has_value());
            auto applied = rd::applyBakedLighting(frozen, &*scene.lights, *loaded);
            REQUIRE(applied.has_value());
            REQUIRE(scene.lights->upload().has_value());
            CHECK(frozen.volumeCount() == 2);
            CHECK_FALSE(frozen.cascadesActive());
            const std::vector<std::uint8_t> reloaded = readImage(scene, scene.render(3));
            CHECK(frozen.stats().probeUpdates == 0);
            CHECK(frozen.stats().grids == 2);
            CHECK_FALSE(frozen.wantsSceneGeometry());
            REQUIRE(frozen.setVolumesData(first.data.volumes()).has_value());
            CHECK(maxImageDifference(readImage(scene, scene.render()), reloaded) == 0);
            // Lu sur le GPU : les mêmes grilles.
            const std::vector<rd::GiFeature::VolumeId> ids = frozen.volumeIds();
            REQUIRE(ids.size() == 2);
            auto back = frozen.readVolumeData(ids[1]);
            REQUIRE(back.has_value());
            CHECK(largestVolumeDifference(*back, first.data.additionalVolumes[0]) <= 1e-3f);

            // Un fichier à un seul volume (comme avant L12) : toujours lu, une grille.
            rd::BakedLighting one = first.data;
            one.additionalVolumes.clear();
            auto oneBack = rd::decodeBakedLighting(rd::encodeBakedLighting(one));
            REQUIRE(oneBack.has_value());
            scene.lights->setBakedLighting(rd::BakedLightingState::kNone);
            scene.removeGi();
            rd::GiFeature &single = scene.addGi(frozenSettings());
            REQUIRE(rd::applyBakedLighting(single, &*scene.lights, *oneBack).has_value());
            CHECK(single.volumeCount() == 1);
            scene.render();
            CHECK(single.stats().grids == 1);
            CHECK(scene.gpu.device->validationErrorCount() == 0);
        }
    }
}
