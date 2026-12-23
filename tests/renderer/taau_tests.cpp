// REN-20c (M10 bis L13) : TAAU maison (temporal anti-aliasing upsampling), `TaauUpscaleMode`.
// Suite CPU « renderer/taau » : longueur de la suite de jitter selon l'échelle, décalage de l'échantillon, poids, réglages refusés.
// Suite GPU « renderer/taau/gpu », sur chaque backend, validation à 0 :
//   - suite de jitter du renderer quand le TAAU s'exécute (longueur, période, amplitude), exécution à l'échelle 1 ; règle 2 ;
//   - historique gardé quand l'échelle change (G1052), refait quand la sortie change, ignoré sur demande ;
//   - convergence : scène fixe à 50 % accumulée, comparée à une référence suréchantillonnée 4 × 4 : plus proche que le bilinéaire ;
//     Vulkan et OpenGL proches ;
//   - rejet : changement brusque de couleur (écrêtage), désocclusion derrière un objet en mouvement (mouvement) ;
//   - coût (minuteries du graphe) en 1080p de sortie, images avant/après pour le journal (OROSMO_TEST_DUMP=<dossier>).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/dynamic_resolution.hpp>
#include <orosmo/renderer/fsr1.hpp>
#include <orosmo/renderer/fullscreen_blit.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/taau.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

void addQuad(rd::MeshData &d, float x0, float y0, float x1, float y1, float z, const glm::vec3 &color)
{
    const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
    const float xs[4] = {x0, x1, x1, x0};
    const float ys[4] = {y0, y0, y1, y1};
    for (int i = 0; i < 4; ++i)
    {
        d.vertices.insert(d.vertices.end(), {xs[i], ys[i], z, 0.0f, 0.0f, 1.0f, color.r, color.g, color.b});
    }
    d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

rd::MeshData quad(float x0, float y0, float x1, float y1, float z, const glm::vec3 &color)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "taau.quad";
    addQuad(d, x0, y0, x1, y1, z, color);
    return d;
}

// Mire : damier vertical de `cell` de côté, dans le plan z.
rd::MeshData checker(float x0, float y0, float x1, float y1, float z, float cell, const glm::vec3 &a, const glm::vec3 &b)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "taau.checker";
    int row = 0;
    for (float y = y0; y < y1; y += cell, ++row)
    {
        int column = 0;
        for (float x = x0; x < x1; x += cell, ++column)
        {
            addQuad(d, x, y, std::min(x + cell, x1), std::min(y + cell, y1), z, ((row + column) & 1) != 0 ? a : b);
        }
    }
    return d;
}

// Carré incliné (contours obliques), une couleur.
rd::MeshData diamond(float cx, float cy, float r, float z, const glm::vec3 &color)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "taau.diamond";
    const float xs[4] = {cx, cx + r, cx, cx - r};
    const float ys[4] = {cy - r, cy, cy + r, cy};
    for (int i = 0; i < 4; ++i)
    {
        d.vertices.insert(d.vertices.end(), {xs[i], ys[i], z, 0.0f, 0.0f, 1.0f, color.r, color.g, color.b});
    }
    d.indices.insert(d.indices.end(), {0u, 1u, 2u, 0u, 2u, 3u});
    return d;
}

// Damier horizontal (sol, normale +Y) en y = 0.
rd::MeshData floorChecker(float x0, float x1, float z0, float z1, float cell, const glm::vec3 &a, const glm::vec3 &b)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "taau.floor";
    int row = 0;
    for (float z = z0; z < z1; z += cell, ++row)
    {
        int column = 0;
        for (float x = x0; x < x1; x += cell, ++column)
        {
            const glm::vec3 &c = ((row + column) & 1) != 0 ? a : b;
            const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
            const float xs[4] = {x, x, x + cell, x + cell};
            const float zs[4] = {z, z + cell, z + cell, z};
            for (int i = 0; i < 4; ++i)
            {
                d.vertices.insert(d.vertices.end(), {xs[i], 0.0f, zs[i], 0.0f, 1.0f, 0.0f, c.r, c.g, c.b});
            }
            d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
    }
    return d;
}

rd::MeshData box(const glm::vec3 &center, const glm::vec3 &half, const glm::vec3 &color, const char *name)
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
            const glm::vec3 v = axes[(a + 2) % 3] * sign;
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

struct Modes
{
    bool taau = false;
    bool fsr1 = false;
};

// SceneRenderer seul (TAAU et FSR1 enregistrés sur demande, le dernier enregistré actif), sortie RGBA8, lumière ambiante 1
// (couleur affichée = couleur des sommets) ou soleil.
struct TaauScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::unique_ptr<rd::LightManager> lights;
    std::shared_ptr<rd::ShaderProgram> program;
    rd::PostEffects post;
    rd::Fsr1UpscaleMode *fsr = nullptr;
    rd::TaauUpscaleMode *taau = nullptr;
    rd::Camera camera;
    Extent2D size;
    TextureHandle out;
    std::array<float, 4> clear{0.05f, 0.05f, 0.08f, 1.0f};

    TaauScene(Backend backend, Extent2D extent, Modes modes, bool lit = false, bool postChain = false) : gpu(backend, extent), size(extent)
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
        renderer->setOutputResolution(static_cast<int>(size.width), static_cast<int>(size.height));
        if (postChain)
        {
            auto p = rd::addPostEffects(*renderer, *gpu.device, *library, *pipelines, shaderDir());
            REQUIRE(p.has_value());
            post = *p;
        }
        if (modes.fsr1)
        {
            auto mode = rd::enableFsr1(*renderer, *gpu.device, *library, *pipelines, shaderDir());
            REQUIRE(mode.has_value());
            fsr = *mode;
        }
        if (modes.taau)
        {
            auto mode = rd::enableTaau(*renderer, *gpu.device, *library, *pipelines, shaderDir());
            INFO((mode ? std::string() : mode.error().message));
            REQUIRE(mode.has_value());
            taau = *mode;
            CHECK(renderer->activeUpscaleMode() == "taau");
            CHECK(renderer->motionVectorsEnabled());
            CHECK(renderer->depthAsTextureEnabled());
        }
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights = std::make_unique<rd::LightManager>(std::move(*l));
        if (lit)
        {
            lights->setAmbientLight({0.55f, 0.6f, 0.7f}, 0.45f);
            lights->addLight(rd::directionalLight(glm::normalize(glm::vec3(0.4f, 1.0f, 0.6f)), {1.0f, 0.95f, 0.85f}, 0.9f));
        }
        else
        {
            lights->setAmbientLight({1, 1, 1}, 1.0f);
        }
        REQUIRE(lights->upload().has_value());
        renderer->setLights(lights.get());
        // Programme compilé APRÈS enableTaau : il écrit l'AOV de mouvement.
        auto p = library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", renderer->aovShaderDefines());
        REQUIRE(p.has_value());
        program = *p;
        out = gpu.target(Format::kRGBA8Unorm, size, "taau.output");
        camera.setAspect(size.width, size.height);
    }
    ~TaauScene()
    {
        if (gpu.device)
        {
            gpu->destroy(out);
        }
        renderer.reset();
    }

    rd::Mesh mesh(const rd::MeshData &data)
    {
        auto m = rd::Mesh::create(*gpu.device, data);
        REQUIRE(m.has_value());
        m->setProgram(program);
        return std::move(*m);
    }

    void frame(std::initializer_list<rd::Mesh *> meshes, rd::DynamicResolution *dyn = nullptr,
               rd::ProfilerGpuTimerFactory *timers = nullptr)
    {
        REQUIRE(post.sync(*renderer).has_value());
        gpu.run(
            [&](CommandEncoder &e)
            {
                if (timers != nullptr)
                {
                    timers->setEncoder(&e);
                }
                if (dyn != nullptr)
                {
                    dyn->beginFrame(*renderer, e);
                }
                REQUIRE(renderer->beginFrame(e, {.clearColor = clear}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                for (rd::Mesh *m : meshes)
                {
                    auto drawn = renderer->drawMesh(*m, camera);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                }
                auto ended = renderer->endFrame({out, Format::kRGBA8Unorm, size});
                INFO((ended ? std::string() : ended.error().message));
                REQUIRE(ended.has_value());
                if (dyn != nullptr)
                {
                    dyn->endFrame(e);
                }
                if (timers != nullptr)
                {
                    timers->setEncoder(nullptr);
                }
            });
    }

    rd::Image image()
    {
        auto img = rd::readImage(*gpu.device, out);
        REQUIRE(img.has_value());
        return std::move(*img);
    }
};

void dump(const rd::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
    {
        (void)rd::savePng(image, fs::path(folder) / (name + ".png"));
    }
}

rd::DynamicResolution fixedScale(float scale)
{
    auto dyn = rd::DynamicResolution::create({.minScale = scale, .maxScale = scale});
    REQUIRE(dyn.has_value());
    dyn->setEnabled(true);
    return std::move(*dyn);
}

double milliseconds(std::chrono::nanoseconds t) { return std::chrono::duration<double, std::milli>(t).count(); }

// Erreur absolue moyenne sur r, g, b (0 à 255).
double meanAbsError(const rd::Image &a, const rd::Image &b)
{
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
    {
        if (i % 4 != 3)
        {
            sum += std::abs(double(a.rgba[i]) - double(b.rgba[i]));
            ++count;
        }
    }
    return sum / static_cast<double>(count);
}

// Moyenne de blocs factor × factor (référence suréchantillonnée).
rd::Image downsample(const rd::Image &big, std::uint32_t factor)
{
    rd::Image small;
    small.width = big.width / factor;
    small.height = big.height / factor;
    small.rgba.resize(static_cast<std::size_t>(small.width) * small.height * 4);
    for (std::uint32_t y = 0; y < small.height; ++y)
    {
        for (std::uint32_t x = 0; x < small.width; ++x)
        {
            for (std::uint32_t c = 0; c < 4; ++c)
            {
                double sum = 0.0;
                for (std::uint32_t dy = 0; dy < factor; ++dy)
                {
                    for (std::uint32_t dx = 0; dx < factor; ++dx)
                    {
                        sum += big.rgba[(static_cast<std::size_t>(y * factor + dy) * big.width + x * factor + dx) * 4 + c];
                    }
                }
                small.rgba[(static_cast<std::size_t>(y) * small.width + x) * 4 + c] =
                    static_cast<std::uint8_t>(std::lround(sum / double(factor * factor)));
            }
        }
    }
    return small;
}

std::array<int, 3> rgbAt(const rd::Image &image, std::uint32_t x, std::uint32_t y)
{
    const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4;
    return {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
}

} // namespace

TEST_SUITE("renderer/taau")
{
    TEST_CASE("REN-20c TAAU: jitter sequence length grows as 1/scale^2, sample offset and weight, settings out of range are refused")
    {
        // ceil(8 / s²) dans [8, 64] (Unreal : autant d'échantillons par pixel de sortie à toute échelle).
        CHECK(rd::taauJitterSequenceLength(1.0f) == 8);
        CHECK(rd::taauJitterSequenceLength(0.77f) == 14); // 8 / 0,5929 = 13,5
        CHECK(rd::taauJitterSequenceLength(0.67f) == 18); // 8 / 0,4489 = 17,8
        CHECK(rd::taauJitterSequenceLength(0.5f) == 32);
        CHECK(rd::taauJitterSequenceLength(0.25f) == 64); // 128, borné
        CHECK(rd::taauJitterSequenceLength(1.5f) == 8);   // > 1 : comme 1
        CHECK(rd::taauJitterSequenceLength(0.0f) == 8);
        CHECK(rd::taauJitterSequenceLength(std::numeric_limits<float>::quiet_NaN()) == 8);
        CHECK(rd::taauJitterSequenceLength(0.5f, 4, 16) == 16);
        CHECK(rd::taauJitterSequenceLength(0.5f, 4, 64) == 16);
        CHECK(rd::taauJitterSequenceLength(1.0f, 0, 0) == 1); // bornes dégénérées : au moins une phase

        // NDC décalé de +jitter : l'échantillon du pixel i est en i + 0,5 − jx·W/2 horizontalement et + jy·H/2 verticalement (v
        // vers le bas, A26). Jitter de Halton du renderer : (h − 0,5) · 2 / taille, donc un demi-pixel au plus.
        const glm::vec2 offset = rd::taauSampleOffset({2.0f * 0.25f / 64.0f, 2.0f * 0.1f / 48.0f}, {64.0f, 48.0f});
        CHECK(offset.x == doctest::Approx(-0.25f));
        CHECK(offset.y == doctest::Approx(0.1f));
        CHECK(rd::taauSampleWeight({0.0f, 0.0f}) == 1.0f);
        CHECK(rd::taauSampleWeight({1.0f, 0.0f}) == doctest::Approx(std::exp(-2.29f)));
        CHECK(rd::taauSampleWeight({0.5f, 0.5f}) == doctest::Approx(std::exp(-2.29f * 0.5f)));

        CHECK(rd::TaauUpscaleMode::validate({}).has_value());
        const auto refused = [](rd::TaauSettings s)
        {
            auto r = rd::TaauUpscaleMode::validate(s);
            return !r.has_value() && r.error().code == core::ErrorCode::kInvalidArgument;
        };
        CHECK(refused({.maxAccumulatedWeight = 1.0f}));
        CHECK(refused({.maxAccumulatedWeight = std::numeric_limits<float>::infinity()}));
        CHECK(refused({.clipGamma = -0.5f}));
        CHECK(refused({.motionTolerancePixels = 0.0f}));
        CHECK(refused({.sharpness = 21.0f}));
        CHECK(refused({.baseJitterPhases = 0}));
        CHECK(refused({.baseJitterPhases = 16, .maxJitterPhases = 8}));
    }
}

TEST_SUITE("renderer/taau/gpu")
{
    TEST_CASE("REN-20c TAAU: the renderer's Halton jitter follows the scale; TAAU also runs at scale 1; inactive TAAU changes nothing")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{96, 64};
            rd::Image reference;
            rd::Image referenceHalf;
            {
                TaauScene plain(backend, size, {});
                REQUIRE(plain.gpu.device);
                rd::Mesh chart = plain.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
                plain.frame({&chart});
                reference = plain.image();
                rd::DynamicResolution half = fixedScale(0.5f);
                plain.frame({&chart}, &half);
                referenceHalf = plain.image();
                plain.gpu.expectNoValidationErrors();
            }
            TaauScene s(backend, size, {.taau = true});
            REQUIRE(s.gpu.device);
            rd::Mesh chart = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
            for (const auto &[scale, length] : {std::pair{0.5f, 32u}, std::pair{0.77f, 14u}, std::pair{1.0f, 8u}})
            {
                rd::DynamicResolution dyn = fixedScale(scale);
                std::vector<glm::vec2> jitters;
                for (std::uint32_t i = 0; i < length + 1; ++i)
                {
                    s.frame({&chart}, &dyn);
                    jitters.push_back(s.renderer->cameraJitter());
                    CHECK(s.renderer->jitterSequenceLengthInUse() == length);
                    // Un demi-pixel de rendu au plus (NDC : 2 / taille par pixel).
                    CHECK(std::abs(jitters.back().x) <= 1.0f / static_cast<float>(s.renderer->frameWidth()) + 1e-6f);
                    CHECK(std::abs(jitters.back().y) <= 1.0f / static_cast<float>(s.renderer->frameHeight()) + 1e-6f);
                }
                CHECK(s.renderer->frameWidth() == static_cast<int>(static_cast<float>(size.width) * scale));
                // Toutes les phases d'une période sont distinctes ; la suivante recommence.
                std::set<std::pair<float, float>> distinct;
                for (std::uint32_t i = 0; i < length; ++i)
                {
                    distinct.insert({jitters[i].x * static_cast<float>(s.renderer->frameWidth()),
                                     jitters[i].y * static_cast<float>(s.renderer->frameHeight())});
                }
                INFO("scale ", scale);
                CHECK(distinct.size() == length);
                CHECK(jitters[length].x * static_cast<float>(s.renderer->frameWidth()) ==
                      doctest::Approx(jitters[0].x * static_cast<float>(s.renderer->frameWidth())));
            }
            // À l'échelle 1 le TAAU s'exécute encore (anticrénelage à la taille de sortie), sans agrandissement.
            const std::uint64_t before = s.taau->stats().frames;
            {
                rd::DynamicResolution native = fixedScale(1.0f);
                s.frame({&chart}, &native);
            }
            CHECK_FALSE(s.renderer->upscalingEnabled());
            CHECK(s.taau->stats().frames == before + 1);
            CHECK(s.renderer->frameWidth() == static_cast<int>(size.width));
            CHECK(s.renderer->cameraJitter() != glm::vec2(0.0f));
            // TAAU enregistré mais mode bilinéaire actif : sortie du renderer sans TAAU (règle 2), à l'échelle 1 et à 0,5 ; plus de
            // jitter (aucun mode temporel exécuté).
            REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
            CHECK(s.taau->historySize().width == 0); // arrêté : historique libéré
            {
                rd::DynamicResolution native = fixedScale(1.0f);
                s.frame({&chart}, &native);
                CHECK(s.renderer->cameraJitter() == glm::vec2(0.0f));
                CHECK(s.image().rgba == reference.rgba);
                rd::DynamicResolution half = fixedScale(0.5f);
                s.frame({&chart}, &half);
                CHECK(s.image().rgba == referenceHalf.rgba);
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20c TAAU (G1052): the history at output size is kept when the scale changes, rebuilt when the output changes, "
              "ignored on request or after a frame it did not run")
    {
        FOR_EACH_BACKEND(backend)
        {
            TaauScene s(backend, {80, 60}, {.taau = true});
            REQUIRE(s.gpu.device);
            rd::Mesh chart = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.5f, {0.9f, 0.9f, 0.9f}, {0.1f, 0.1f, 0.1f}));
            rd::DynamicResolution dyn = fixedScale(0.5f);
            const auto meanWeight = [&]()
            {
                auto info = s.taau->readHistoryInfo();
                REQUIRE(info.has_value());
                double sum = 0.0;
                for (const auto &texel : *info)
                {
                    sum += texel[0];
                }
                return sum / static_cast<double>(info->size());
            };
            for (int i = 0; i < 24; ++i)
            {
                s.frame({&chart}, &dyn);
            }
            CHECK(s.taau->stats().historyResets == 1); // la première image seulement
            CHECK(s.taau->stats().historyAllocations == 1);
            CHECK(s.taau->historySize().width == 80);
            const double settled = meanWeight();
            CHECK(settled > 4.0);
            // Résolution dynamique : 0,5 → 0,77 → 1 → 0,6. L'historique (taille de sortie) traverse chaque changement.
            std::string weights;
            for (const float scale : {0.77f, 1.0f, 0.6f})
            {
                REQUIRE(dyn.setSettings({.minScale = scale, .maxScale = scale}).has_value());
                s.frame({&chart}, &dyn);
                CHECK_FALSE(s.taau->lastFrameReset());
                const double weight = meanWeight();
                weights += " " + std::to_string(weight);
                CHECK(weight >= settled * 0.9); // poids accumulé gardé (pas reparti de ~1)
            }
            MESSAGE("mean accumulated weight after 24 frames at 0.5: ", settled, ", after the scale changes:", weights);
            CHECK(s.taau->stats().historyResets == 1);
            CHECK(s.taau->stats().historyAllocations == 1);
            CHECK(s.taau->stats().renderSizeChanges == 3);
            // Coupure de caméra annoncée : historique ignoré une image, puis repris.
            s.renderer->resetTemporalHistory();
            s.frame({&chart}, &dyn);
            CHECK(s.taau->lastFrameReset());
            CHECK(meanWeight() < 2.0);
            s.frame({&chart}, &dyn);
            CHECK_FALSE(s.taau->lastFrameReset());
            CHECK(s.taau->stats().historyResets == 2);
            // Mise à l'échelle coupée une image (échelle 0,6 gardée) : le TAAU ne tourne pas, les matrices « précédentes »
            // avancent sans lui ; à la reprise, son historique ne leur correspond plus et il est ignoré (revue CodeRabbit de #126).
            s.renderer->setUpscalingEnabled(false);
            s.frame({&chart});
            CHECK(s.taau->stats().historyResets == 2); // il n'a pas tourné
            s.renderer->setUpscalingEnabled(true);
            s.frame({&chart});
            CHECK(s.taau->lastFrameReset());
            s.frame({&chart});
            CHECK_FALSE(s.taau->lastFrameReset());
            CHECK(s.taau->stats().historyResets == 3);
            // Passe suivante en échec après le TAAU (générateur d'images) : l'encodeur abandonne aussi les commandes du TAAU, son
            // historique n'est pas écrit pour ces matrices ; l'image suivante le réinitialise (revue CodeRabbit de #126).
            struct Flaky final : rd::IFrameGenerationMode
            {
                rd::FrameGenerationModeDesc desc{.name = "taau.flaky"};
                bool fail = false;
                const rd::FrameGenerationModeDesc &description() const noexcept override { return desc; }
                bool isSupported(const orosmo::rhi::Capabilities &) const noexcept override { return true; }
                bool initialize(orosmo::rhi::Device &) override { return true; }
                void shutdown() override {}
                core::Result<> generateFrame(rd::FrameContext &, const rd::FrameGenerationInput &, rd::FrameGenerationOutput &) override
                {
                    return fail ? core::Result<>(core::makeError(core::ErrorCode::kUnknown, "flaky")) : core::Result<>{};
                }
            };
            auto generator = std::make_unique<Flaky>();
            Flaky *flaky = generator.get();
            REQUIRE(s.renderer->setFrameGenerationMode(std::move(generator)).has_value());
            s.frame({&chart});
            s.frame({&chart});
            CHECK_FALSE(s.taau->lastFrameReset());
            const auto order = s.renderer->renderGraph().executionOrder();
            CHECK(std::find(order.begin(), order.end(), "upscale") < std::find(order.begin(), order.end(), "frame-generation"));
            flaky->fail = true;
            {
                REQUIRE(s.post.sync(*s.renderer).has_value());
                auto e = s.gpu->createCommandEncoder();
                REQUIRE(s.renderer->beginFrame(*e, {.clearColor = s.clear}).has_value());
                REQUIRE(s.renderer->setCamera(s.camera).has_value());
                REQUIRE(s.renderer->drawMesh(chart, s.camera).has_value());
                CHECK_FALSE(s.renderer->endFrame({s.out, Format::kRGBA8Unorm, s.size}).has_value());
                (void)s.gpu->submit(std::move(e));
            }
            flaky->fail = false;
            const std::uint64_t resetsBefore = s.taau->stats().historyResets;
            s.frame({&chart});
            CHECK(s.taau->lastFrameReset());
            CHECK(s.taau->stats().historyResets == resetsBefore + 1);
            REQUIRE(s.renderer->setFrameGenerationMode(nullptr).has_value());
            // Sortie redimensionnée : historique refait.
            s.gpu->destroy(s.out);
            s.size = {64, 48};
            s.out = s.gpu.target(Format::kRGBA8Unorm, s.size, "taau.output");
            s.renderer->setOutputResolution(64, 48);
            s.frame({&chart}, &dyn);
            CHECK(s.taau->lastFrameReset());
            CHECK(s.taau->stats().historyAllocations == 2);
            CHECK(s.taau->historySize().width == 64);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20c TAAU converges: a still scene rendered at 50 % gets closer to a 4x4 supersampled reference than bilinear; "
              "Vulkan and OpenGL agree")
    {
        static std::map<std::string, rd::Image> taauByBackend; // sous-cas de doctest : le corps est rejoué par backend
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kW = 128;
            constexpr std::uint32_t kH = 96;
            constexpr std::uint32_t kFactor = 4;
            const std::string name(tests::backendName(backend));
            const auto scene = [](TaauScene &s, std::vector<rd::Mesh> &meshes)
            {
                meshes.push_back(s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.5f, {0.92f, 0.9f, 0.85f}, {0.08f, 0.1f, 0.12f})));
                meshes.push_back(s.mesh(diamond(0.0f, 0.0f, 0.5f, -3.0f, {0.9f, 0.25f, 0.1f})));
                meshes.push_back(s.mesh(diamond(-1.1f, 0.4f, 0.3f, -4.0f, {0.2f, 0.8f, 0.3f})));
            };
            rd::Image reference;
            rd::Image native;
            {
                TaauScene big(backend, {kW * kFactor, kH * kFactor}, {});
                REQUIRE(big.gpu.device);
                std::vector<rd::Mesh> meshes;
                scene(big, meshes);
                big.frame({&meshes[0], &meshes[1], &meshes[2]});
                reference = downsample(big.image(), kFactor);
                big.gpu.expectNoValidationErrors();
            }
            TaauScene s(backend, {kW, kH}, {.taau = true, .fsr1 = true});
            REQUIRE(s.gpu.device);
            std::vector<rd::Mesh> meshes;
            scene(s, meshes);
            const auto draw = [&](rd::DynamicResolution *dyn) { s.frame({&meshes[0], &meshes[1], &meshes[2]}, dyn); };
            rd::DynamicResolution half = fixedScale(0.5f);
            REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
            draw(&half);
            const rd::Image bilinear = s.image();
            REQUIRE(s.renderer->setActiveUpscaleMode("fsr1"));
            draw(&half);
            const rd::Image fsr = s.image();
            REQUIRE(s.renderer->setActiveUpscaleMode("taau"));
            draw(&half);
            const rd::Image taauFirst = s.image();
            for (int i = 1; i < 64; ++i)
            {
                draw(&half);
            }
            const rd::Image taau = s.image();
            CHECK(s.taau->stats().historyResets == 1);
            {
                rd::DynamicResolution full = fixedScale(1.0f);
                REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
                draw(&full);
                native = s.image();
            }
            const double eBilinear = meanAbsError(bilinear, reference);
            const double eFsr = meanAbsError(fsr, reference);
            const double eFirst = meanAbsError(taauFirst, reference);
            const double eTaau = meanAbsError(taau, reference);
            const double eNative = meanAbsError(native, reference);
            MESSAGE(name, " mean abs error vs 4x4 supersampled reference (0-255): bilinear 50% ", eBilinear, ", fsr1 50% ", eFsr,
                    ", taau 50% first frame ", eFirst, ", taau 50% after 64 frames ", eTaau, ", native 100% without AA ", eNative);
            CHECK(eTaau < eBilinear * 0.75);
            CHECK(eTaau < eFsr);
            CHECK(eTaau < eFirst);
            CHECK(eTaau < 3.5); // seuil mesuré : 2,74 (voir docs/STATUS.md, M10 bis L13)
            dump(reference, "taau_chart_reference_" + name);
            dump(bilinear, "taau_chart_bilinear_50_" + name);
            dump(fsr, "taau_chart_fsr1_50_" + name);
            dump(taauFirst, "taau_chart_taau_50_first_" + name);
            dump(taau, "taau_chart_taau_50_" + name);
            dump(native, "taau_chart_native_" + name);
            taauByBackend[name] = taau;
            if (taauByBackend.size() == 2)
            {
                const double between = meanAbsError(taauByBackend.begin()->second, std::next(taauByBackend.begin())->second);
                MESSAGE("TAAU 50% after 64 frames, mean abs difference between backends: ", between);
                CHECK(between < 1.5);
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20c TAAU refuses an encoder already in error and does not publish its history")
    {
        FOR_EACH_BACKEND(backend)
        {
            TaauScene s(backend, {32, 32}, {.taau = true});
            REQUIRE(s.gpu.device);
            rd::Mesh chart = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.5f, {0.9f, 0.9f, 0.9f}, {0.1f, 0.1f, 0.1f}));
            for (int i = 0; i < 4; ++i)
            {
                s.frame({&chart});
            }
            REQUIRE_FALSE(s.taau->lastFrameReset());
            const std::uint64_t frames = s.taau->stats().frames;
            auto blit = rd::FullscreenBlit::create(*s.gpu.device, *s.library, *s.pipelines, shaderDir());
            REQUIRE(blit.has_value());
            auto e = s.gpu->createCommandEncoder();
            e->setPipeline(PipelineHandle{}); // erreur d'usage enregistrée par l'encodeur (commande ignorée)
            REQUIRE(e->error().has_value());
            rd::FrameContext context{*s.gpu.device, *e, **blit};
            rd::UpscaleInput input;
            input.color = s.out;
            input.motionVectors = s.out;
            input.renderResolution = {32.0f, 32.0f};
            input.outputResolution = {32.0f, 32.0f};
            rd::UpscaleOutput output;
            output.output = s.out;
            CHECK_FALSE(s.taau->execute(context, input, output).has_value());
            CHECK(output.newHistoryColor.isNull());
            CHECK(s.taau->stats().frames == frames);
            CHECK_FALSE(s.gpu->submit(std::move(e)).has_value());
            // Image suivante : l'historique n'a pas été publié, il est ignoré.
            s.frame({&chart});
            CHECK(s.taau->lastFrameReset());
        }
    }

    TEST_CASE("G1431 TAAU: the resolve pass writes the output itself, same picture as going through the history and a second pass")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr Extent2D kRender{40, 40};
            constexpr Extent2D kOutput{61, 59};
            TaauScene s(backend, kOutput, {.taau = true});
            REQUIRE(s.gpu.device);
            std::vector<std::uint8_t> pixels;
            for (std::uint32_t y = 0; y < kRender.height; ++y)
            {
                for (std::uint32_t x = 0; x < kRender.width; ++x)
                {
                    const bool bright = (x / 3 + y / 5) % 2 == 0;
                    pixels.insert(pixels.end(), {static_cast<std::uint8_t>(bright ? 230 : 6 * x), static_cast<std::uint8_t>(5 * y),
                                                 static_cast<std::uint8_t>(bright ? 40 : 200), 255});
                }
            }
            TextureDesc desc;
            desc.format = Format::kRGBA8Unorm;
            desc.size = {kRender.width, kRender.height, 1};
            desc.usage = TextureUsage::kSampled | TextureUsage::kCopyDst;
            auto color = s.gpu->createTexture(desc);
            REQUIRE(color.has_value());
            REQUIRE(s.gpu->updateTexture(*color, {}, std::as_bytes(std::span(pixels))).has_value());
            const std::vector<std::uint16_t> still(std::size_t{kRender.width} * kRender.height * 2, 0); // RG16F : aucun mouvement
            desc.format = Format::kRG16Float;
            auto motion = s.gpu->createTexture(desc);
            REQUIRE(motion.has_value());
            REQUIRE(s.gpu->updateTexture(*motion, {}, std::as_bytes(std::span(still))).has_value());
            auto blit = rd::FullscreenBlit::create(*s.gpu.device, *s.library, *s.pipelines, shaderDir());
            REQUIRE(blit.has_value());
            // Netteté minimale (2^-20) : RCAS ne change rien, mais l'image passe par l'historique et une seconde passe.
            const auto run = [&](bool sharpen)
            {
                auto mode = rd::TaauUpscaleMode::create(*s.gpu.device, *s.library, *s.pipelines, shaderDir(),
                                                        {.sharpen = sharpen, .sharpness = 20.0f});
                REQUIRE(mode.has_value());
                const TextureHandle out = s.gpu.target(Format::kRGBA8Unorm, kOutput, "taau.direct");
                for (int i = 0; i < 5; ++i)
                {
                    s.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            rd::FrameContext context{*s.gpu.device, e, **blit};
                            rd::UpscaleInput input;
                            input.color = *color;
                            input.motionVectors = *motion;
                            input.renderResolution = {static_cast<float>(kRender.width), static_cast<float>(kRender.height)};
                            input.outputResolution = {static_cast<float>(kOutput.width), static_cast<float>(kOutput.height)};
                            input.jitter = {0.01f * static_cast<float>(i - 2), 0.008f * static_cast<float>(2 - i)};
                            rd::UpscaleOutput output;
                            output.output = out;
                            const auto executed = (*mode)->execute(context, input, output);
                            INFO((executed ? std::string() : executed.error().message));
                            REQUIRE(executed.has_value());
                        });
                    CHECK((*mode)->lastFrameReset() == (i == 0));
                }
                auto raw = s.gpu->readTexture(out);
                REQUIRE(raw.has_value());
                s.gpu->destroy(out);
                return *raw;
            };
            const auto direct = run(false);
            const auto twoPasses = run(true);
            REQUIRE(direct.size() == twoPasses.size());
            int worst = 0;
            int darkest = 255;
            int brightest = 0;
            for (std::size_t i = 0; i < direct.size(); ++i)
            {
                const int value = std::to_integer<int>(direct[i]);
                worst = std::max(worst, std::abs(value - std::to_integer<int>(twoPasses[i])));
                darkest = std::min(darkest, value);
                brightest = std::max(brightest, value);
            }
            CHECK(worst <= 1);
            CHECK(brightest - darkest > 150); // une vraie image

            // La même texture en entrée et en sortie (échelle 1) : jamais lue et écrite à la fois, même image qu'avec deux textures.
            const auto native = [&](bool inPlace)
            {
                desc.format = Format::kRGBA8Unorm;
                desc.usage = TextureUsage::kSampled | TextureUsage::kCopyDst | TextureUsage::kCopySrc | TextureUsage::kRenderTarget;
                auto in = s.gpu->createTexture(desc);
                auto out = s.gpu->createTexture(desc);
                REQUIRE(in.has_value());
                REQUIRE(out.has_value());
                REQUIRE(s.gpu->updateTexture(*in, {}, std::as_bytes(std::span(pixels))).has_value());
                auto mode = rd::TaauUpscaleMode::create(*s.gpu.device, *s.library, *s.pipelines, shaderDir(), {.sharpen = false});
                REQUIRE(mode.has_value());
                s.gpu.run(
                    [&](CommandEncoder &e)
                    {
                        rd::FrameContext context{*s.gpu.device, e, **blit};
                        rd::UpscaleInput input;
                        input.color = *in;
                        input.motionVectors = *motion;
                        input.renderResolution = {static_cast<float>(kRender.width), static_cast<float>(kRender.height)};
                        input.outputResolution = input.renderResolution;
                        rd::UpscaleOutput output;
                        output.output = inPlace ? *in : *out;
                        REQUIRE((*mode)->execute(context, input, output).has_value());
                    });
                auto raw = s.gpu->readTexture(inPlace ? *in : *out);
                REQUIRE(raw.has_value());
                s.gpu->destroy(*in);
                s.gpu->destroy(*out);
                return *raw;
            };
            const auto apart = native(false);
            const auto inPlace = native(true);
            REQUIRE(apart.size() == inPlace.size());
            worst = 0;
            for (std::size_t i = 0; i < apart.size(); ++i)
            {
                worst = std::max(worst, std::abs(std::to_integer<int>(apart[i]) - std::to_integer<int>(inPlace[i])));
            }
            CHECK(worst <= 1);
            s.gpu->destroy(*color);
            s.gpu->destroy(*motion);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20c TAAU rejects the history on an abrupt change (variance clipping) and behind a moving object (motion)")
    {
        FOR_EACH_BACKEND(backend)
        {
            {
                TaauScene s(backend, {32, 32}, {.taau = true});
                REQUIRE(s.gpu.device);
                rd::DynamicResolution half = fixedScale(0.5f);
                rd::Mesh red = s.mesh(quad(-10, -10, 10, 10, -1.0f, {1, 0, 0}));
                rd::Mesh green = s.mesh(quad(-10, -10, 10, 10, -1.0f, {0, 1, 0}));
                const auto accumulateRed = [&]()
                {
                    s.renderer->resetTemporalHistory();
                    for (int i = 0; i < 32; ++i)
                    {
                        s.frame({&red}, &half);
                    }
                    CHECK(rgbAt(s.image(), 16, 16)[0] == 255);
                };
                // Écrêtage (défaut) : la boîte du voisinage est verte, l'historique rouge en est ramené : vert dès la première image.
                accumulateRed();
                s.frame({&green}, &half);
                const auto clipped = rgbAt(s.image(), 16, 16);
                CHECK(clipped[0] <= 3);
                CHECK(clipped[1] >= 252);
                // Sans écrêtage ni changement de mouvement : l'historique est gardé (mélange surtout rouge).
                REQUIRE(s.taau->setSettings({.clampHistory = false}).has_value());
                accumulateRed();
                s.frame({&green}, &half);
                const auto kept = rgbAt(s.image(), 16, 16);
                MESSAGE("without clipping, after 32 red frames then green: ", kept[0], " ", kept[1]);
                CHECK(kept[0] > 128);
                // Coupure annoncée : historique ignoré, même sans écrêtage.
                accumulateRed();
                s.renderer->resetTemporalHistory();
                s.frame({&green}, &half);
                CHECK(rgbAt(s.image(), 16, 16)[0] <= 3);
                s.gpu.expectNoValidationErrors();
            }
            {
                // Désocclusion : objet blanc qui glisse devant un fond gris ; sans écrêtage, seul le rejet par le mouvement efface
                // l'objet de l'historique là où le fond réapparaît.
                constexpr std::uint32_t kSize = 64;
                TaauScene s(backend, {kSize, kSize}, {.taau = true});
                REQUIRE(s.gpu.device);
                rd::DynamicResolution half = fixedScale(0.5f);
                rd::Mesh background = s.mesh(quad(-25, -25, 25, 25, -5.0f, {0.5f, 0.5f, 0.5f}));
                rd::Mesh object = s.mesh(quad(-0.25f, -0.25f, 0.25f, 0.25f, -2.0f, {1, 1, 1}));
                constexpr int kFrames = 12;
                constexpr float kStep = 0.2f; // ≈ 4,5 pixels de sortie par image (champ de 70°, 64 pixels, 2 unités)
                const auto ghosts = [&](float tolerance)
                {
                    REQUIRE(s.taau->setSettings({.clampHistory = false, .motionTolerancePixels = tolerance}).has_value());
                    s.renderer->resetTemporalHistory();
                    for (int i = 0; i < kFrames; ++i)
                    {
                        object.setPosition({-1.0f + kStep * static_cast<float>(i), 0.0f, 0.0f});
                        s.frame({&background, &object}, &half);
                    }
                    const rd::Image image = s.image();
                    // Fond : pixels à plus de 3 pixels du dernier objet (|x − centre| > 8 + 3 en pixels) ; fantôme : > 0,6.
                    int count = 0;
                    for (std::uint32_t y = 0; y < kSize; ++y)
                    {
                        for (std::uint32_t x = 0; x < kSize; ++x)
                        {
                            const auto c = rgbAt(image, x, y);
                            if (x < kSize / 2 - 4 && c[0] > 153) // à gauche de l'objet final (il va vers la droite)
                            {
                                ++count;
                            }
                        }
                    }
                    return count;
                };
                const int rejected = ghosts(2.0f);
                const int noRejection = ghosts(1.0e6f);
                MESSAGE("ghost pixels behind the moving object: motion rejection ", rejected, ", without rejection ", noRejection);
                CHECK(noRejection > 20);
                CHECK(rejected * 4 < noRejection);
                s.gpu.expectNoValidationErrors();
            }
        }
    }

    TEST_CASE("REN-20c TAAU GPU cost: upscale pass at 1920x1080 output, bilinear vs FSR1 vs TAAU at 0.5, 0.67, 0.77 and 1 "
              "(images for the devlog)")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kW = 1920;
            constexpr std::uint32_t kH = 1080;
            TaauScene s(backend, {kW, kH}, {.taau = true, .fsr1 = true}, true, true);
            REQUIRE(s.gpu.device);
            s.camera.setPosition({0.0f, 1.5f, 0.0f});
            s.camera.lookAt({0.0f, 0.6f, -6.0f});
            rd::Mesh floor = s.mesh(floorChecker(-8.0f, 8.0f, -60.0f, -0.5f, 0.25f, {0.75f, 0.72f, 0.66f}, {0.32f, 0.3f, 0.28f}));
            rd::Mesh pole = s.mesh(box({-0.45f, 1.2f, -2.6f}, glm::vec3(0.1f, 1.2f, 0.1f), {0.85f, 0.2f, 0.15f}, "taau.pole"));
            rd::Mesh focus = s.mesh(box({0.35f, 0.45f, -5.5f}, glm::vec3(0.45f), {0.95f, 0.75f, 0.2f}, "taau.focus"));
            rd::Mesh farBox = s.mesh(box({1.6f, 0.8f, -14.0f}, glm::vec3(0.8f), {0.2f, 0.45f, 0.9f}, "taau.far"));
            rd::Mesh chart = s.mesh(checker(2.2f, 0.2f, 3.4f, 1.4f, -5.0f, 0.15f, {0.95f, 0.95f, 0.95f}, {0.05f, 0.05f, 0.05f}));
            s.post.bloom->setEnabled(true);
            s.post.tonemap->setEnabled(true);
            const std::string name(tests::backendName(backend));
            const auto scene = [&](rd::DynamicResolution *dyn, rd::ProfilerGpuTimerFactory *timers = nullptr)
            { s.frame({&floor, &pole, &focus, &farBox, &chart}, dyn, timers); };

            // Images avant/après : même caméra, même cadrage ; seul le mode (et l'échelle) change.
            {
                rd::DynamicResolution native = fixedScale(1.0f);
                REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
                scene(&native);
                dump(s.image(), "devlog_taau_native_" + name);
                REQUIRE(s.renderer->setActiveUpscaleMode("taau"));
                for (int i = 0; i < 32; ++i)
                {
                    scene(&native);
                }
                dump(s.image(), "devlog_taau_taau_100_" + name);
            }
            for (const float scale : {0.5f, 0.77f})
            {
                rd::DynamicResolution fixed = fixedScale(scale);
                const std::string tag = std::to_string(static_cast<int>(scale * 100.0f)) + "_" + name;
                REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
                scene(&fixed);
                dump(s.image(), "devlog_taau_bilinear_" + tag);
                REQUIRE(s.renderer->setActiveUpscaleMode("fsr1"));
                scene(&fixed);
                dump(s.image(), "devlog_taau_fsr1_" + tag);
                REQUIRE(s.renderer->setActiveUpscaleMode("taau"));
                for (int i = 0; i < 64; ++i)
                {
                    scene(&fixed);
                }
                dump(s.image(), "devlog_taau_taau_" + tag);
                REQUIRE(s.taau->setSettings({.sharpen = true}).has_value());
                scene(&fixed);
                dump(s.image(), "devlog_taau_taau_rcas_" + tag);
                REQUIRE(s.taau->setSettings({}).has_value());
            }

            if (!s.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                s.gpu.expectNoValidationErrors();
                continue;
            }
            rd::ProfilerGpuTimerFactory timers(*s.gpu.device);
            core::Profiler::SetGpuTimerFactory(&timers);
            struct GpuTimerReset
            {
                GpuTimerReset() = default;
                GpuTimerReset(const GpuTimerReset &) = delete;
                GpuTimerReset &operator=(const GpuTimerReset &) = delete;
                ~GpuTimerReset()
                {
                    core::Profiler::ClearGpuQueries();
                    core::Profiler::SetGpuTimerFactory(nullptr);
                }
            };
            const GpuTimerReset timersReset;
            const std::string prefix = s.renderer->renderGraph().profilePrefix();
            std::string report;
            for (const float scale : {0.5f, 0.67f, 0.77f, 1.0f})
            {
                rd::DynamicResolution fixed = fixedScale(scale);
                report += " | scale " + std::to_string(scale) + ":";
                struct Variant
                {
                    const char *label;
                    const char *mode;
                    bool sharpen;
                };
                for (const Variant v : {Variant{"bilinear", "bilinear-blit", false}, Variant{"fsr1", "fsr1", true},
                                        Variant{"taau", "taau", false}, Variant{"taau+rcas", "taau", true}})
                {
                    if (scale >= 1.0f && std::string(v.mode) != "taau")
                    {
                        continue; // à l'échelle 1, seul le TAAU s'exécute (les autres : copie 1:1)
                    }
                    REQUIRE(s.renderer->setActiveUpscaleMode(v.mode));
                    REQUIRE(s.taau->setSettings({.sharpen = v.sharpen}).has_value());
                    double total = 0.0;
                    int counted = 0;
                    for (int i = 0; i < 12; ++i)
                    {
                        scene(&fixed, &timers);
                        s.gpu.device->waitIdle();
                        core::Profiler::Process();
                        if (i >= 4)
                        {
                            total += milliseconds(core::Profiler::GetLastTime(prefix + "upscale"));
                            ++counted;
                        }
                    }
                    report += " " + std::string(v.label) + " " + std::to_string(total / counted) + " ms";
                    CHECK(total > 0.0);
                }
            }
            REQUIRE(s.taau->setSettings({}).has_value());
            MESSAGE(name, " upscale pass to 1920x1080 (indicative, mean of 8 frames)", report);
            s.gpu.expectNoValidationErrors();
        }
    }
}
