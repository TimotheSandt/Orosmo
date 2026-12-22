// M10 bis L10 (G169, G170 ; REN-21, REN-41, REN-35) : un objet instancié est dessiné comme un maillage identique. Suite GPU
// « renderer/instances-aov/gpu » (exclue de la CI TSan, */gpu), sur chaque backend (Vulkan, OpenGL), validation à 0 :
//   - mêmes couleur et AOV (mouvement, normales, matériau, identifiant, profondeur linéaire, émission, albédo) qu'un maillage dessiné
//     par SceneRenderer::drawMesh, par le culling CPU (ObjectSet + InstanceRenderer) et par le chemin piloté par GPU ;
//   - vecteur de mouvement d'une instance qui bouge = valeur attendue (rendu absolu et relatif à la caméra qui bouge aussi) ;
//   - GI par sondes (grille figée) et forward+ (budget par cluster) appliqués aux instances comme aux maillages ;
//   - modes d'affichage de debug (albédo, surdessin, filaire, normales, mouvement, UV2) identiques ;
//   - coût GPU indicatif de la passe de scène avec et sans AOV pour N instances.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/aov.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/debug_view.hpp>
#include <orosmo/renderer/forward_plus.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/gpu_driven.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/instance_batch.hpp>
#include <orosmo/renderer/instance_renderer.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/object_set.hpp>
#include <orosmo/renderer/probe_volume.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;
namespace rhi = orosmo::rhi;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

constexpr std::uint32_t kSize = 16;

enum class Path
{
    kMesh,        // SceneRenderer::drawMesh
    kInstanceCpu, // ObjectSet::prepare + InstanceRenderer::draw
    kInstanceGpu, // GpuDrivenFeature::draw
};

// Retire le fournisseur de minuteries GPU du Profiler global à la sortie, même sur un REQUIRE qui échoue (comme gi_tests.cpp).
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

std::string pathName(Path path)
{
    switch (path)
    {
        case Path::kMesh:
            return "mesh";
        case Path::kInstanceCpu:
            return "instances (CPU culling)";
        case Path::kInstanceGpu:
            return "instances (GPU-driven)";
    }
    return "?";
}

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

// Pavé coloré (faces vers l'extérieur), disposition kColored : position, normale, couleur.
rd::MeshData box(const glm::vec3 &half, const glm::vec3 &color)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "instances-aov.box";
    const glm::vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int a = 0; a < 3; ++a)
    {
        for (const float sign : {-1.0f, 1.0f})
        {
            const glm::vec3 n = axes[a] * sign;
            const glm::vec3 u = axes[(a + 1) % 3];
            const glm::vec3 v = axes[(a + 2) % 3] * sign;
            const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
            for (const glm::vec2 c : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)})
            {
                const glm::vec3 p = (n + u * c.x + v * c.y) * half;
                d.vertices.insert(d.vertices.end(), {p.x, p.y, p.z, n.x, n.y, n.z, color.r, color.g, color.b});
            }
            d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    return d;
}

// Transformation de l'objet : translation, petite rotation (les normales comptent) et échelle non uniforme.
glm::mat4 placed(const glm::vec3 &at)
{
    glm::mat4 m = glm::translate(glm::mat4(1.0f), at);
    m = glm::rotate(m, 0.6f, glm::normalize(glm::vec3(0.3f, 1.0f, 0.2f)));
    return glm::scale(m, glm::vec3(1.0f, 1.3f, 0.8f));
}

// Toutes les attachements de la cible de scène (couleur puis AOV), lus après une image.
struct Captured
{
    std::vector<rhi::Format> formats;
    std::vector<std::vector<std::byte>> pixels;
};

struct Fixture
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::unique_ptr<rd::InstanceRenderer> instances;
    std::optional<rd::LightManager> lights;
    std::optional<rd::Mesh> mesh;
    rd::ObjectSet objects;
    rd::ObjectId object;
    rd::InstanceBatchBuilder batches;
    rd::GpuDrivenFeature *gpuDriven = nullptr;
    rd::Camera camera;
    TextureHandle out;
    Path path;

    Fixture(Backend backend, Path p, std::uint32_t side = kSize) : gpu(backend, {side, side}), path(p)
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
        renderer->setOutputResolution(static_cast<int>(side), static_cast<int>(side));
        auto inst = rd::InstanceRenderer::create(*gpu.device, *library, *pipelines, shaderDir());
        INFO((inst ? std::string() : inst.error().message));
        REQUIRE(inst.has_value());
        instances = std::move(*inst);
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights.emplace(std::move(*l));
        lights->setAmbientLight({1.0f, 1.0f, 1.0f}, 0.25f);
        lights->addLight(rd::directionalLight({0.4f, 0.8f, 0.6f}, {1.0f, 0.95f, 0.9f}, 0.7f));
        REQUIRE(lights->upload().has_value());
        renderer->setLights(&*lights);
        auto m = rd::Mesh::create(*gpu.device, box({1.5f, 1.5f, 1.5f}, {0.8f, 0.6f, 0.4f}));
        REQUIRE(m.has_value());
        mesh.emplace(std::move(*m));
        mesh->setObjectId(5);
        auto meshId = instances->addMesh(*mesh);
        REQUIRE(meshId.has_value());
        const std::uint32_t material = instances->addMaterial({});
        rd::ObjectDesc desc;
        desc.lodMeshes = {*meshId};
        desc.material = material;
        desc.localBounds = {{-1.5f, -1.5f, -1.5f}, {1.5f, 1.5f, 1.5f}};
        desc.objectId = 5;
        auto added = objects.add(desc);
        REQUIRE(added.has_value());
        object = *added;
        // Orthographique de hauteur 8 : une unité = 2 pixels ; la caméra regarde -Z.
        camera.setAspect(side, side);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(100.0f);
        camera.setOrthographic(8.0f);
        out = gpu.target(Format::kRGBA8Unorm, {side, side}, "instances-aov.out");
        if (path == Path::kInstanceGpu && rd::GpuDrivenFeature::supportedBy(gpu.device->capabilities()))
        {
            auto enabled = rd::enableGpuDriven(*renderer, *gpu.device, *library, *pipelines, shaderDir(), *instances);
            INFO((enabled ? std::string() : enabled.error().message));
            REQUIRE(enabled.has_value());
            gpuDriven = *enabled;
            gpuDriven->setOcclusion(false);
        }
    }
    // Chemin piloté par GPU demandé mais non pris en charge par le périphérique (règle 11) : le cas est sauté (et le dit).
    bool skipped() const
    {
        const bool skip = path == Path::kInstanceGpu && gpuDriven == nullptr;
        if (skip)
        {
            MESSAGE("GPU-driven path unsupported by this device: skipped");
        }
        return skip;
    }

    ~Fixture()
    {
        if (renderer)
        {
            rd::disableGpuDriven(*renderer);
        }
        instances.reset();
        renderer.reset();
    }

    void declare(rd::AovSet aovs)
    {
        for (const rd::Aov aov : aovs.list())
        {
            auto declared = renderer->declareAov(aov);
            INFO((declared ? std::string() : declared.error().message));
            REQUIRE(declared.has_value());
        }
    }

    // Une image : l'objet à `model`, la caméra à `eye`, par le chemin de la fixture.
    void frame(const glm::mat4 &model, const glm::vec3 &eye = {0.0f, 0.0f, 0.0f})
    {
        camera.setPosition(eye);
        REQUIRE(objects.setTransform(object, model).has_value());
        mesh->setModelMatrix(model);
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                const rd::CullView view =
                    rd::CullView::fromMatrices(camera.viewMatrix(), camera.projectionMatrix(), static_cast<float>(kSize), true);
                if (path == Path::kMesh)
                {
                    auto drawn = renderer->drawMesh(*mesh);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                }
                else if (path == Path::kInstanceCpu)
                {
                    rd::VisibilityOptions options;
                    options.motionFrame = renderer->motionHistory().frame;
                    (void)objects.prepare(view, batches, options);
                    REQUIRE(batches.size() == 1);
                    auto drawn = instances->draw(*renderer, batches);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                    // Fil de fer : un second passage des arêtes, compté comme le premier (InstanceDrawStats).
                    CHECK(drawn->instances == (renderer->debugView() == rd::DebugView::kWireframe ? 2u : 1u));
                }
                else
                {
                    rd::GpuDrivenView gpuView;
                    gpuView.cull = view;
                    gpuView.viewProjection = camera.projectionMatrix() * camera.viewMatrix();
                    auto drawn = gpuDriven->draw(*renderer, objects, gpuView);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                }
                auto ended = renderer->endFrame({out, Format::kRGBA8Unorm, {kSize, kSize}});
                INFO((ended ? std::string() : ended.error().message));
                REQUIRE(ended.has_value());
            });
    }

    Captured capture() const
    {
        Captured c;
        const rd::RenderTarget &target = renderer->sceneTarget();
        const auto &formats = target.info().colorFormats;
        for (std::uint32_t i = 0; i < target.colorCount(); ++i)
        {
            TextureCopy copy;
            copy.size = {kSize, kSize, 1};
            auto pixels = gpu.device->readTexture(target.color(i), copy);
            REQUIRE(pixels.has_value());
            c.formats.push_back(formats.at(i));
            c.pixels.push_back(std::move(*pixels));
        }
        return c;
    }

    std::uint32_t attachment(rd::Aov aov) const { return *rd::AovLayout(renderer->activeAovs()).index(aov); }
};

// Composantes d'un pixel, décodées en flottants (identifiants : valeur entière exacte en flottant).
std::vector<float> decode(rhi::Format format, const std::vector<std::byte> &pixels, std::size_t pixel)
{
    std::vector<float> out;
    const auto u8 = [&](std::size_t at) { return static_cast<float>(static_cast<std::uint8_t>(pixels[at])) / 255.0f; };
    const auto f16 = [&](std::size_t at)
    {
        std::uint16_t h = 0;
        std::memcpy(&h, pixels.data() + at, 2);
        return halfToFloat(h);
    };
    switch (format)
    {
        case Format::kRGBA8Unorm:
            for (int c = 0; c < 4; ++c)
                out.push_back(u8(pixel * 4 + c));
            break;
        case Format::kRG8Unorm:
            for (int c = 0; c < 2; ++c)
                out.push_back(u8(pixel * 2 + c));
            break;
        case Format::kRG16Float:
            for (int c = 0; c < 2; ++c)
                out.push_back(f16(pixel * 4 + c * 2));
            break;
        case Format::kRGBA16Float:
            for (int c = 0; c < 4; ++c)
                out.push_back(f16(pixel * 8 + c * 2));
            break;
        case Format::kR32Float:
        {
            float f = 0.0f;
            std::memcpy(&f, pixels.data() + pixel * 4, 4);
            out.push_back(f);
            break;
        }
        case Format::kR32Uint:
        {
            std::uint32_t u = 0;
            std::memcpy(&u, pixels.data() + pixel * 4, 4);
            out.push_back(static_cast<float>(u));
            break;
        }
        default:
            FAIL("format not decoded by the test");
    }
    return out;
}

// Plus grand écart entre deux captures, attachement par attachement ; `tolerance` : écart permis (8 bits : 2 / 255).
void requireSame(const Captured &a, const Captured &b, const std::string &what, float tolerance = 2.5f / 255.0f)
{
    REQUIRE(a.pixels.size() == b.pixels.size());
    for (std::size_t i = 0; i < a.pixels.size(); ++i)
    {
        REQUIRE(static_cast<int>(a.formats[i]) == static_cast<int>(b.formats[i]));
        float largest = 0.0f;
        std::size_t worst = 0;
        for (std::size_t p = 0; p < std::size_t{kSize} * kSize; ++p)
        {
            const auto x = decode(a.formats[i], a.pixels[i], p);
            const auto y = decode(b.formats[i], b.pixels[i], p);
            for (std::size_t c = 0; c < x.size(); ++c)
            {
                const float scale = std::max(1.0f, std::abs(x[c])); // profondeur linéaire : écart relatif
                const float d = std::abs(x[c] - y[c]) / scale;
                if (d > largest)
                {
                    largest = d;
                    worst = p;
                }
            }
        }
        INFO(what << ": attachment " << i << " (format " << static_cast<int>(a.formats[i]) << "), largest difference " << largest
                  << " at pixel (" << worst % kSize << ", " << worst / kSize << ")");
        CHECK(largest <= tolerance);
    }
}

float motionX(const Fixture &f, const Captured &c, std::uint32_t x, std::uint32_t y)
{
    const std::uint32_t index = f.attachment(rd::Aov::kMotion);
    return decode(c.formats[index], c.pixels[index], std::size_t{y} * kSize + x)[0];
}

const rd::AovSet kAllAovs{rd::Aov::kMotion,      rd::Aov::kNormals,  rd::Aov::kMaterial, rd::Aov::kObjectId,
                          rd::Aov::kLinearDepth, rd::Aov::kEmission, rd::Aov::kAlbedo};

// Deux images (l'objet bouge de `move`, la caméra de `cameraMove`) par le chemin donné ; rend la seconde.
std::optional<Captured> renderMoving(Backend backend, Path path, bool relative, const glm::vec3 &move, const glm::vec3 &cameraMove,
                                     float *motion)
{
    Fixture f(backend, path);
    REQUIRE(f.gpu.device);
    if (f.skipped())
    {
        return std::nullopt;
    }
    if (f.gpu.device->capabilities().maxColorAttachments < kAllAovs.count() + 1)
    {
        MESSAGE("fewer than " << kAllAovs.count() + 1 << " color attachments: not checked");
        return std::nullopt;
    }
    f.declare(kAllAovs);
    f.renderer->setCameraRelative(relative);
    const glm::vec3 start{0.0f, 0.0f, -5.0f};
    f.frame(placed(start), {0.0f, 0.0f, 0.0f});
    f.frame(placed(start + move), cameraMove);
    Captured c = f.capture();
    if (motion != nullptr)
    {
        *motion = motionX(f, c, kSize / 2, kSize / 2);
    }
    // Identifiant écrit au centre (objet présent) et 0 dans un coin vide.
    const std::uint32_t id = f.attachment(rd::Aov::kObjectId);
    CHECK(decode(c.formats[id], c.pixels[id], (kSize / 2) * kSize + kSize / 2)[0] == 5.0f);
    CHECK(decode(c.formats[id], c.pixels[id], 0)[0] == 0.0f);
    f.gpu.expectNoValidationErrors();
    return c;
}

} // namespace

TEST_SUITE("renderer/instances-aov/gpu")
{
    TEST_CASE("M10bis-L10 an instance and an identical mesh give the same image and the same AOVs (CPU culling and GPU-driven); "
              "the motion vector of a moving instance is the expected value")
    {
        FOR_EACH_BACKEND(backend)
        {
            struct Variant
            {
                const char *name;
                bool relative;
                glm::vec3 cameraMove;
                float expected; // mouvement x au centre : (déplacement de l'objet - de la caméra) × 0,25 NDC par unité / 2
            };
            for (const Variant v : {Variant{"absolute, still camera", false, {0.0f, 0.0f, 0.0f}, 0.125f},
                                    Variant{"camera-relative, moving camera", true, {0.5f, 0.0f, 0.0f}, 0.0625f}})
            {
                INFO(std::string(v.name));
                float meshMotion = 0.0f;
                const std::optional<Captured> reference =
                    renderMoving(backend, Path::kMesh, v.relative, {1.0f, 0.0f, 0.0f}, v.cameraMove, &meshMotion);
                if (!reference)
                {
                    continue;
                }
                CHECK(meshMotion == doctest::Approx(v.expected).epsilon(0.02));
                for (const Path path : {Path::kInstanceCpu, Path::kInstanceGpu})
                {
                    INFO(pathName(path));
                    float motion = 0.0f;
                    const std::optional<Captured> got = renderMoving(backend, path, v.relative, {1.0f, 0.0f, 0.0f}, v.cameraMove, &motion);
                    if (!got)
                    {
                        continue;
                    }
                    CHECK(motion == doctest::Approx(v.expected).epsilon(0.02));
                    requireSame(*reference, *got, pathName(path));
                }
            }
        }
    }

    TEST_CASE("M10bis-L10 instances read the GI probe volume and the forward+ clusters like meshes")
    {
        FOR_EACH_BACKEND(backend)
        {
            // Une image par chemin, dans une scène réglée par `setup` ; la couleur de la scène.
            const auto render = [&](Path path, const auto &setup) -> std::optional<Captured>
            {
                Fixture f(backend, path);
                REQUIRE(f.gpu.device);
                if (f.skipped() || !setup(f))
                {
                    return std::nullopt;
                }
                f.frame(placed({0.0f, 0.0f, -5.0f}));
                Captured c = f.capture();
                f.gpu.expectNoValidationErrors();
                return c;
            };
            const auto centerRed = [](const Captured &c) { return decode(c.formats[0], c.pixels[0], (kSize / 2) * kSize + kSize / 2)[0]; };

            // GI : grille figée (aucune capture) dont toutes les sondes voient un rouge uniforme ; l'ambiante est alors remplacée.
            const auto withGi = [](Fixture &f)
            {
                rd::GiSettings settings;
                settings.dynamicUpdates = false;
                auto gi = rd::GiFeature::create(*f.gpu.device, *f.library, *f.pipelines, shaderDir(), settings);
                INFO((gi ? std::string() : gi.error().message));
                REQUIRE(gi.has_value());
                auto added = f.renderer->addFeature(std::move(*gi));
                REQUIRE(added.has_value());
                auto *feature = static_cast<rd::GiFeature *>(*added);
                auto layout =
                    rd::IrradianceVolumeLayout::create({.boxMin = {-4.0f, -4.0f, -9.0f}, .boxMax = {4.0f, 4.0f, -1.0f}, .spacing = 2.0f});
                REQUIRE(layout.has_value());
                rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(*layout);
                std::ranges::fill(data.irradiance, rd::ShIrradiance::uniform({1.0f, 0.1f, 0.1f}));
                std::ranges::fill(data.state, rd::kProbeValid);
                auto set = feature->setVolumeData(data);
                INFO((set ? std::string() : set.error().message));
                REQUIRE(set.has_value());
                return true;
            };
            const auto plain = [](Fixture &) { return true; };
            std::optional<Captured> noGi = render(Path::kMesh, plain);
            std::optional<Captured> meshGi = render(Path::kMesh, withGi);
            REQUIRE(noGi.has_value());
            REQUIRE(meshGi.has_value());
            CHECK(centerRed(*meshGi) > centerRed(*noGi) + 0.1f); // la grille rouge éclaire bien le maillage
            for (const Path path : {Path::kInstanceCpu, Path::kInstanceGpu})
            {
                INFO("GI, " << pathName(path));
                if (const std::optional<Captured> got = render(path, withGi))
                {
                    requireSame(*meshGi, *got, "GI");
                }
            }

            // Forward+ avec une lumière par cluster au plus : des deux lumières qui touchent l'objet, une seule compte ; l'image
            // diffère donc du forward, et une instance qui ne lirait pas les clusters (forward) la trahirait.
            const auto addLights = [](Fixture &f)
            {
                f.lights->addLight(rd::pointLight({-1.0f, 0.5f, -2.5f}, {1.0f, 0.2f, 0.1f}, 2.0f, 12.0f, 0.1f));
                f.lights->addLight(rd::pointLight({1.0f, 0.5f, -2.5f}, {0.1f, 0.3f, 1.0f}, 2.0f, 12.0f, 0.1f));
                REQUIRE(f.lights->upload().has_value());
            };
            const auto forward = [&](Fixture &f)
            {
                addLights(f);
                return true;
            };
            const auto forwardPlus = [&](Fixture &f)
            {
                addLights(f);
                rd::ForwardPlusSettings settings;
                settings.maxLightsPerCluster = 1;
                auto fp = rd::enableForwardPlus(*f.renderer, *f.gpu.device, *f.library, *f.pipelines, shaderDir(), settings);
                if (!fp)
                {
                    MESSAGE("forward+ unsupported here: " << fp.error().message);
                    return false;
                }
                return true;
            };
            std::optional<Captured> meshForward = render(Path::kMesh, forward);
            std::optional<Captured> meshClustered = render(Path::kMesh, forwardPlus);
            REQUIRE(meshForward.has_value());
            if (!meshClustered)
            {
                continue;
            }
            float change = 0.0f;
            for (std::size_t p = 0; p < std::size_t{kSize} * kSize; ++p)
            {
                const auto a = decode(meshForward->formats[0], meshForward->pixels[0], p);
                const auto b = decode(meshClustered->formats[0], meshClustered->pixels[0], p);
                for (std::size_t c = 0; c < 3; ++c)
                    change = std::max(change, std::abs(a[c] - b[c]));
            }
            CHECK(change > 0.05f); // le budget d'une lumière par cluster se voit
            for (const Path path : {Path::kInstanceCpu, Path::kInstanceGpu})
            {
                INFO("forward+, " << pathName(path));
                if (const std::optional<Captured> got = render(path, forwardPlus))
                {
                    requireSame(*meshClustered, *got, "forward+");
                }
            }
        }
    }

    TEST_CASE("M10bis-L10 debug views (albedo, overdraw, wireframe, normals, motion, uv2) show instances like meshes")
    {
        FOR_EACH_BACKEND(backend)
        {
            for (const rd::DebugView view : {rd::DebugView::kAlbedo, rd::DebugView::kOverdraw, rd::DebugView::kWireframe,
                                             rd::DebugView::kNormals, rd::DebugView::kMotion, rd::DebugView::kLightmapUv})
            {
                INFO("view " << std::string(rd::debugViewName(view)));
                std::optional<Captured> reference;
                for (const Path path : {Path::kMesh, Path::kInstanceCpu, Path::kInstanceGpu})
                {
                    INFO(pathName(path));
                    Fixture f(backend, path);
                    REQUIRE(f.gpu.device);
                    if (f.skipped())
                    {
                        continue;
                    }
                    auto set = f.renderer->setDebugView(view);
                    INFO((set ? std::string() : set.error().message));
                    REQUIRE(set.has_value());
                    f.frame(placed({0.0f, 0.0f, -5.0f}));
                    f.frame(placed({1.0f, 0.0f, -5.0f})); // mouvement : la vue « motion » n'est pas grise
                    Captured c = f.capture();
                    c.formats.resize(1); // la couleur de la scène seulement (la vue l'a remplacée)
                    c.pixels.resize(1);
                    f.gpu.expectNoValidationErrors();
                    if (!reference)
                    {
                        reference = std::move(c);
                        // L'objet se voit : le centre n'est pas la couleur d'effacement.
                        const auto center = decode(reference->formats[0], reference->pixels[0], (kSize / 2) * kSize + kSize / 2);
                        CHECK(center[0] + center[1] + center[2] > 0.05f);
                        continue;
                    }
                    requireSame(*reference, c, "debug view");
                }
            }
        }
    }

    TEST_CASE("M10bis-L10 GPU cost of the scene pass with and without AOVs for N instances (indicative, shared GPU)")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kSide = 256;
            constexpr int kGrid = 100; // 10 000 instances
            for (const Path path : {Path::kInstanceCpu, Path::kInstanceGpu})
            {
                for (const bool withAovs : {false, true})
                {
                    Fixture f(backend, path, kSide);
                    REQUIRE(f.gpu.device);
                    if (!f.gpu.device->capabilities().timestampQueries || f.skipped())
                    {
                        continue;
                    }
                    if (withAovs)
                    {
                        f.declare({rd::Aov::kMotion, rd::Aov::kNormals, rd::Aov::kLinearDepth, rd::Aov::kObjectId});
                    }
                    REQUIRE(f.objects.remove(f.object).has_value());
                    for (int i = 0; i < kGrid * kGrid; ++i)
                    {
                        rd::ObjectDesc desc;
                        desc.lodMeshes = {0};
                        desc.localBounds = {{-1.5f, -1.5f, -1.5f}, {1.5f, 1.5f, 1.5f}};
                        desc.transform = glm::scale(glm::translate(glm::mat4(1.0f), {(i % kGrid - kGrid / 2) * 0.08f + 0.04f,
                                                                                     (i / kGrid - kGrid / 2) * 0.08f + 0.04f, -5.0f}),
                                                    glm::vec3(0.02f));
                        desc.objectId = static_cast<std::uint32_t>(i + 1);
                        REQUIRE(f.objects.add(desc).has_value());
                    }
                    f.object = {};
                    rd::ProfilerGpuTimerFactory timers(*f.gpu.device);
                    GpuTimerFactoryGuard guard; // détruit avant `timers` : le Profiler global ne garde pas de pointeur pendant
                    core::Profiler::SetGpuTimerFactory(&timers);
                    const std::string prefix = f.renderer->renderGraph().profilePrefix();
                    double total = 0.0;
                    int samples = 0;
                    for (int i = 0; i < 12; ++i)
                    {
                        f.gpu.run(
                            [&](CommandEncoder &e)
                            {
                                timers.setEncoder(&e);
                                REQUIRE(f.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                                REQUIRE(f.renderer->setCamera(f.camera).has_value());
                                const rd::CullView view = rd::CullView::fromMatrices(f.camera.viewMatrix(), f.camera.projectionMatrix(),
                                                                                     static_cast<float>(kSide), true);
                                if (path == Path::kInstanceCpu)
                                {
                                    rd::VisibilityOptions options;
                                    options.motionFrame = f.renderer->motionHistory().frame;
                                    (void)f.objects.prepare(view, f.batches, options);
                                    REQUIRE(f.instances->draw(*f.renderer, f.batches).has_value());
                                }
                                else
                                {
                                    rd::GpuDrivenView gpuView;
                                    gpuView.cull = view;
                                    gpuView.viewProjection = f.camera.projectionMatrix() * f.camera.viewMatrix();
                                    REQUIRE(f.gpuDriven->draw(*f.renderer, f.objects, gpuView).has_value());
                                }
                                REQUIRE(f.renderer->endFrame({f.out, Format::kRGBA8Unorm, {kSide, kSide}}).has_value());
                                timers.setEncoder(nullptr);
                            });
                        core::Profiler::Process();
                        const double scene =
                            std::chrono::duration<double, std::milli>(core::Profiler::GetLastTime(prefix + "scene")).count();
                        if (i >= 4 && scene > 0.0)
                        {
                            total += scene;
                            ++samples;
                        }
                    }
                    double cull = 0.0;
                    if (path == Path::kInstanceGpu)
                    {
                        cull = std::chrono::duration<double, std::milli>(core::Profiler::GetLastTime(prefix + "gpudriven.cull")).count();
                    }
                    MESSAGE(std::string(tests::backendName(backend))
                            << " " << pathName(path) << ", " << kGrid * kGrid << " instances, " << kSide << "x" << kSide
                            << std::string(withAovs ? ", AOV motion+normals+linear-depth+object-id" : ", no AOV") << ": scene pass "
                            << (samples > 0 ? std::to_string(total / samples) + " ms" : std::string("not measured"))
                            << (path == Path::kInstanceGpu ? ", cull " + std::to_string(cull) + " ms" : std::string()));
                    CHECK(f.gpu.device->validationErrorCount() == 0);
                }
            }
        }
    }
}
