// REN-20b (M10 bis L4b) : mise à l'échelle FSR1 (EASU + RCAS, port GLSL du code d'AMD), `Fsr1UpscaleMode`.
// Suite CPU « renderer/fsr1 » : constantes d'EASU (FsrEasuCon) et de RCAS (FsrRcasCon), réglages refusés.
// Suite GPU « renderer/fsr1/gpu », sur chaque backend, validation à 0 :
//   - échelles 0,5 et 0,77 : les contours d'une mire sont plus nets qu'avec la copie bilinéaire (gradient maximal et énergie des
//     gradients) ; une image plate reste plate ;
//   - échelle 1 (FSR1 actif) et mode bilinéaire (FSR1 enregistré mais inactif) : image identique à l'octet à celle d'avant ;
//   - résolution dynamique : constantes recalculées à chaque changement d'échelle, texture intermédiaire gardée ;
//   - coût (minuteries du graphe) en 1080p de sortie, images avant/après pour le journal (OROSMO_TEST_DUMP=<dossier>).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/dynamic_resolution.hpp>
#include <orosmo/renderer/fsr1.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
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

// Mire : damier vertical de `cell` de côté, dans le plan z (contours francs, horizontaux et verticaux).
rd::MeshData checker(float x0, float y0, float x1, float y1, float z, float cell, const glm::vec3 &a, const glm::vec3 &b)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "fsr1.checker";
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
    d.name = "fsr1.diamond";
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
    d.name = "fsr1.floor";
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

// SceneRenderer seul (FSR1 enregistré sur demande), sortie RGBA8, lumière ambiante 1 (couleur affichée = couleur des sommets)
// ou soleil.
struct FsrScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::unique_ptr<rd::LightManager> lights;
    std::shared_ptr<rd::ShaderProgram> program;
    rd::PostEffects post;
    rd::Fsr1UpscaleMode *fsr = nullptr;
    rd::Camera camera;
    Extent2D size;
    TextureHandle out;
    std::array<float, 4> clear{0.05f, 0.05f, 0.08f, 1.0f};

    FsrScene(Backend backend, Extent2D extent, bool withFsr, bool lit = false, bool postChain = false) : gpu(backend, extent), size(extent)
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
        if (withFsr)
        {
            auto mode = rd::enableFsr1(*renderer, *gpu.device, *library, *pipelines, shaderDir());
            INFO((mode ? std::string() : mode.error().message));
            REQUIRE(mode.has_value());
            fsr = *mode;
            CHECK(renderer->activeUpscaleMode() == "fsr1");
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
        auto p = library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", renderer->aovShaderDefines());
        REQUIRE(p.has_value());
        program = *p;
        out = gpu.target(Format::kRGBA8Unorm, size, "fsr1.output");
        camera.setAspect(size.width, size.height);
    }
    ~FsrScene()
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

// Mesures de netteté sur la luminance (Rec. 709, valeurs affichées) : gradient maximal entre voisins horizontaux ou verticaux, et
// énergie des gradients (somme des carrés) normalisée par celle de la variation totale : à contraste égal, un contour plus net
// concentre sa variation sur moins de pixels, donc a plus d'énergie par unité de variation.
struct Sharpness
{
    double maxGradient = 0.0;
    double energyPerVariation = 0.0;
};

Sharpness sharpness(const rd::Image &image)
{
    const auto luma = [&](std::uint32_t x, std::uint32_t y)
    {
        const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4;
        return 0.2126 * image.rgba[i] + 0.7152 * image.rgba[i + 1] + 0.0722 * image.rgba[i + 2];
    };
    Sharpness s;
    double energy = 0.0;
    double variation = 0.0;
    for (std::uint32_t y = 0; y + 1 < image.height; ++y)
    {
        for (std::uint32_t x = 0; x + 1 < image.width; ++x)
        {
            const double c = luma(x, y);
            for (const double g : {std::abs(luma(x + 1, y) - c), std::abs(luma(x, y + 1) - c)})
            {
                s.maxGradient = std::max(s.maxGradient, g);
                energy += g * g;
                variation += g;
            }
        }
    }
    s.energyPerVariation = variation > 0.0 ? energy / variation : 0.0;
    return s;
}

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

} // namespace

TEST_SUITE("renderer/fsr1")
{
    TEST_CASE("REN-20b FSR1: EASU constants follow FsrEasuCon, RCAS sharpness is 2^-stops, settings out of range are refused")
    {
        const rd::Fsr1EasuConstants c = rd::fsr1EasuConstants({960, 540}, {960, 540}, {1920, 1080});
        CHECK(c.con0.x == doctest::Approx(0.5));
        CHECK(c.con0.y == doctest::Approx(0.5));
        CHECK(c.con0.z == doctest::Approx(-0.25)); // 0,5 · 0,5 − 0,5 : centre du pixel de sortie 0 dans la source
        CHECK(c.con0.w == doctest::Approx(-0.25));
        CHECK(c.con1.x == doctest::Approx(1.0 / 960.0));
        CHECK(c.con1.y == doctest::Approx(1.0 / 540.0));
        CHECK(c.con1.z == doctest::Approx(1.0 / 960.0));
        CHECK(c.con1.w == doctest::Approx(-1.0 / 540.0));
        CHECK(c.con2.x == doctest::Approx(-1.0 / 960.0));
        CHECK(c.con2.y == doctest::Approx(2.0 / 540.0));
        CHECK(c.con2.z == doctest::Approx(1.0 / 960.0));
        CHECK(c.con2.w == doctest::Approx(2.0 / 540.0));
        CHECK(c.con3.x == 0.0f);
        CHECK(c.con3.y == doctest::Approx(4.0 / 540.0));
        CHECK(c.con3.z == 1920.0f);
        CHECK(c.con3.w == 1080.0f);
        // Échelle non entière (0,77 de 1920 × 1080 = 1478 × 831).
        const rd::Fsr1EasuConstants d = rd::fsr1EasuConstants({1478, 831}, {1478, 831}, {1920, 1080});
        CHECK(d.con0.x == doctest::Approx(1478.0 / 1920.0));
        CHECK(d.con0.z == doctest::Approx(0.5 * 1478.0 / 1920.0 - 0.5));
        CHECK(d.con1.y == doctest::Approx(1.0 / 831.0));

        CHECK(rd::fsr1RcasSharpness(0.0f) == 1.0f);
        CHECK(rd::fsr1RcasSharpness(1.0f) == 0.5f);
        CHECK(rd::fsr1RcasSharpness(0.2f) == doctest::Approx(std::exp2(-0.2)));

        CHECK(rd::Fsr1UpscaleMode::validate({}).has_value());
        CHECK(rd::Fsr1Settings{}.sharpness == 0.2f);
        for (const float bad : {-0.1f, 20.5f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        {
            auto refused = rd::Fsr1UpscaleMode::validate({.sharpness = bad});
            REQUIRE_FALSE(refused.has_value());
            CHECK((refused.error().code == core::ErrorCode::kInvalidArgument));
        }
    }
}

TEST_SUITE("renderer/fsr1/gpu")
{
    TEST_CASE("REN-20b FSR1: at scale 0.5 and 0.77 the edges of a test chart are sharper than bilinear; a flat image stays flat")
    {
        FOR_EACH_BACKEND(backend)
        {
            FsrScene s(backend, {128, 96}, true);
            REQUIRE(s.gpu.device);
            rd::Mesh chart = s.mesh(checker(-4, -3, 4, 3, -12.0f, 1.0f, {0.92f, 0.9f, 0.85f}, {0.08f, 0.1f, 0.12f}));
            rd::Mesh tilted = s.mesh(diamond(0.0f, 0.0f, 0.5f, -3.0f, {0.9f, 0.25f, 0.1f}));
            const std::string name(tests::backendName(backend));
            for (const float scale : {0.5f, 0.77f})
            {
                rd::DynamicResolution dyn = fixedScale(scale);
                REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
                s.frame({&chart, &tilted}, &dyn);
                CHECK(s.renderer->frameWidth() == static_cast<int>(128.0f * scale));
                const rd::Image bilinear = s.image();
                REQUIRE(s.renderer->setActiveUpscaleMode("fsr1"));
                s.frame({&chart, &tilted}, &dyn);
                const rd::Image fsr = s.image();
                const Sharpness b = sharpness(bilinear);
                const Sharpness f = sharpness(fsr);
                INFO(name, " scale ", scale, ": max gradient bilinear ", b.maxGradient, ", fsr1 ", f.maxGradient,
                     " | gradient energy per variation bilinear ", b.energyPerVariation, ", fsr1 ", f.energyPerVariation);
                CHECK(f.maxGradient > b.maxGradient);
                CHECK(f.energyPerVariation > b.energyPerVariation * 1.05);
                MESSAGE(name, " scale ", scale, ": max gradient bilinear ", b.maxGradient, " -> fsr1 ", f.maxGradient,
                        " ; gradient energy per variation ", b.energyPerVariation, " -> ", f.energyPerVariation);
                dump(bilinear, "fsr1_chart_bilinear_" + std::to_string(static_cast<int>(scale * 100.0f)) + "_" + name);
                dump(fsr, "fsr1_chart_fsr1_" + std::to_string(static_cast<int>(scale * 100.0f)) + "_" + name);
            }
            // Image plate (fond seul, plusieurs couleurs dont le noir et le blanc) : sortie plate, à 1 près de la couleur de fond.
            for (const std::array<float, 4> &color :
                 {std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}, std::array<float, 4>{0.5f, 0.25f, 0.75f, 1.0f},
                  std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}})
            {
                for (const float scale : {0.5f, 0.77f})
                {
                    rd::DynamicResolution dyn = fixedScale(scale);
                    s.clear = color;
                    s.frame({}, &dyn);
                    const rd::Image flat = s.image();
                    int spread = 0;
                    int offset = 0;
                    for (std::size_t i = 0; i < flat.rgba.size(); ++i)
                    {
                        const int c = static_cast<int>(i % 4);
                        spread = std::max(spread, std::abs(int(flat.rgba[i]) - int(flat.rgba[static_cast<std::size_t>(c)])));
                        if (c < 3)
                        {
                            const int expected = static_cast<int>(std::lround(color[static_cast<std::size_t>(c)] * 255.0f));
                            offset = std::max(offset, std::abs(int(flat.rgba[i]) - expected));
                        }
                    }
                    INFO(name, " flat (", color[0], ", ", color[1], ", ", color[2], ") at scale ", scale, ": spread ", spread, ", offset ",
                         offset);
                    CHECK(spread == 0);
                    CHECK(offset <= 1);
                }
            }
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20b FSR1: at scale 1, and with the bilinear mode active, the image is identical to the byte")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{96, 64};
            rd::Image reference;
            rd::Image referenceHalf;
            {
                FsrScene plain(backend, size, false);
                REQUIRE(plain.gpu.device);
                rd::Mesh chart = plain.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
                rd::Mesh tilted = plain.mesh(diamond(0.0f, 0.0f, 0.5f, -3.0f, {0.95f, 0.85f, 0.2f}));
                plain.frame({&chart, &tilted});
                reference = plain.image();
                rd::DynamicResolution half = fixedScale(0.5f);
                plain.frame({&chart, &tilted}, &half);
                referenceHalf = plain.image();
                plain.gpu.expectNoValidationErrors();
            }
            FsrScene s(backend, size, true);
            REQUIRE(s.gpu.device);
            rd::Mesh chart = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
            rd::Mesh tilted = s.mesh(diamond(0.0f, 0.0f, 0.5f, -3.0f, {0.95f, 0.85f, 0.2f}));
            // FSR1 actif, échelle 1 : la mise à l'échelle est coupée (copie 1:1), FSR1 ne s'exécute pas.
            s.frame({&chart, &tilted});
            CHECK_FALSE(s.renderer->upscalingEnabled());
            CHECK(s.fsr->constantUpdates() == 0);
            CHECK(s.image().rgba == reference.rgba);
            // Passage par 0,77 (FSR1), puis retour à 1 : de nouveau identique.
            rd::DynamicResolution dyn = fixedScale(0.77f);
            s.frame({&chart, &tilted}, &dyn);
            CHECK(s.fsr->constantUpdates() == 1);
            CHECK(s.image().rgba != reference.rgba);
            REQUIRE(dyn.setSettings({.minScale = 1.0f, .maxScale = 1.0f}).has_value());
            s.frame({&chart, &tilted}, &dyn);
            CHECK(s.image().rgba == reference.rgba);
            // FSR1 enregistré mais mode bilinéaire actif, échelle 0,5 : la sortie est celle du renderer sans FSR1.
            REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
            REQUIRE(dyn.setSettings({.minScale = 0.5f, .maxScale = 0.5f}).has_value());
            s.frame({&chart, &tilted}, &dyn);
            CHECK(s.image().rgba == referenceHalf.rgba);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20b FSR1 with dynamic resolution: EASU constants are recomputed when the scale changes, the intermediate is kept")
    {
        FOR_EACH_BACKEND(backend)
        {
            FsrScene s(backend, {160, 90}, true);
            REQUIRE(s.gpu.device);
            rd::Mesh chart = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.5f, {0.9f, 0.9f, 0.9f}, {0.1f, 0.1f, 0.1f}));
            rd::DynamicResolution dyn = fixedScale(0.5f);
            s.frame({&chart}, &dyn);
            CHECK(s.fsr->constantUpdates() == 1);
            CHECK(s.fsr->intermediateAllocations() == 1);
            CHECK(s.fsr->easuConstants().con0.x == doctest::Approx(80.0 / 160.0));
            s.frame({&chart}, &dyn); // échelle stable : rien n'est recalculé
            CHECK(s.fsr->constantUpdates() == 1);
            for (const float scale : {0.77f, 0.6f, 0.5f})
            {
                REQUIRE(dyn.setSettings({.minScale = scale, .maxScale = scale}).has_value());
                s.frame({&chart}, &dyn);
                const int width = s.renderer->frameWidth();
                const int height = s.renderer->frameHeight();
                CHECK(width == static_cast<int>(160.0f * scale));
                CHECK(s.fsr->easuConstants().con0.x == doctest::Approx(static_cast<double>(width) / 160.0));
                CHECK(s.fsr->easuConstants().con0.y == doctest::Approx(static_cast<double>(height) / 90.0));
                CHECK(s.fsr->easuConstants().con1.x == doctest::Approx(1.0 / width));
            }
            CHECK(s.fsr->constantUpdates() == 4);
            CHECK(s.fsr->intermediateAllocations() == 1); // la sortie n'a pas changé de taille
            // RCAS désactivé : EASU seul, écrit directement la sortie.
            REQUIRE(s.fsr->setSettings({.sharpen = false}).has_value());
            s.frame({&chart}, &dyn);
            const rd::Image easuOnly = s.image();
            CHECK(s.fsr->intermediate().isNull()); // sans RCAS, l'intermédiaire est libérée
            REQUIRE(s.fsr->setSettings({.sharpness = 0.0f}).has_value());
            s.frame({&chart}, &dyn);
            CHECK_FALSE(s.fsr->intermediate().isNull()); // RCAS de retour : refaite
            CHECK(s.image().rgba != easuOnly.rgba);
            CHECK_FALSE(s.fsr->setSettings({.sharpness = -1.0f}).has_value());
            CHECK(s.fsr->settings().sharpness == 0.0f);
            // Mode remplacé : texture intermédiaire libérée, refaite à la prochaine activation.
            REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
            CHECK(s.fsr->intermediate().isNull());
            REQUIRE(s.renderer->setActiveUpscaleMode("fsr1"));
            s.frame({&chart}, &dyn);
            CHECK_FALSE(s.fsr->intermediate().isNull());
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "REN-20b FSR1 GPU cost: upscale pass at 1920x1080 output, bilinear vs FSR1 at scale 0.5, 0.67 and 0.77 (images for the devlog)")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kW = 1920;
            constexpr std::uint32_t kH = 1080;
            FsrScene s(backend, {kW, kH}, true, true, true);
            REQUIRE(s.gpu.device);
            s.camera.setPosition({0.0f, 1.5f, 0.0f});
            s.camera.lookAt({0.0f, 0.6f, -6.0f});
            rd::Mesh floor = s.mesh(floorChecker(-8.0f, 8.0f, -60.0f, -0.5f, 0.25f, {0.75f, 0.72f, 0.66f}, {0.32f, 0.3f, 0.28f}));
            rd::Mesh pole = s.mesh(box({-0.45f, 1.2f, -2.6f}, glm::vec3(0.1f, 1.2f, 0.1f), {0.85f, 0.2f, 0.15f}, "fsr1.pole"));
            rd::Mesh focus = s.mesh(box({0.35f, 0.45f, -5.5f}, glm::vec3(0.45f), {0.95f, 0.75f, 0.2f}, "fsr1.focus"));
            rd::Mesh farBox = s.mesh(box({1.6f, 0.8f, -14.0f}, glm::vec3(0.8f), {0.2f, 0.45f, 0.9f}, "fsr1.far"));
            rd::Mesh chart = s.mesh(checker(2.2f, 0.2f, 3.4f, 1.4f, -5.0f, 0.15f, {0.95f, 0.95f, 0.95f}, {0.05f, 0.05f, 0.05f}));
            // Bloom et tonemapping (scène HDR) : FSR1 travaille sur l'image tonemappée.
            s.post.bloom->setEnabled(true);
            s.post.tonemap->setEnabled(true);
            const std::string name(tests::backendName(backend));
            const auto scene = [&](rd::DynamicResolution *dyn, rd::ProfilerGpuTimerFactory *timers = nullptr)
            { s.frame({&floor, &pole, &focus, &farBox, &chart}, dyn, timers); };

            // Images avant/après : même caméra, même cadrage, même échelle ; seul le mode change.
            for (const float scale : {0.5f, 0.77f})
            {
                rd::DynamicResolution fixed = fixedScale(scale);
                const std::string tag = std::to_string(static_cast<int>(scale * 100.0f)) + "_" + name;
                REQUIRE(s.renderer->setActiveUpscaleMode("bilinear-blit"));
                scene(&fixed);
                dump(s.image(), "devlog_fsr1_bilinear_" + tag);
                REQUIRE(s.renderer->setActiveUpscaleMode("fsr1"));
                scene(&fixed);
                dump(s.image(), "devlog_fsr1_fsr1_" + tag);
            }
            {
                rd::DynamicResolution native = fixedScale(1.0f);
                scene(&native);
                dump(s.image(), "devlog_fsr1_native_" + name);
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
            for (const float scale : {0.5f, 0.67f, 0.77f})
            {
                rd::DynamicResolution fixed = fixedScale(scale);
                report += " | scale " + std::to_string(scale) + ":";
                struct Variant
                {
                    const char *label;
                    const char *mode;
                    bool sharpen;
                };
                for (const Variant v :
                     {Variant{"bilinear", "bilinear-blit", true}, Variant{"easu", "fsr1", false}, Variant{"easu+rcas", "fsr1", true}})
                {
                    REQUIRE(s.renderer->setActiveUpscaleMode(v.mode));
                    REQUIRE(s.fsr->setSettings({.sharpen = v.sharpen}).has_value());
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
            REQUIRE(s.fsr->setSettings({}).has_value());
            MESSAGE(name, " upscale pass to 1920x1080 (shared GPU, indicative, mean of 8 frames)", report);
            s.gpu.expectNoValidationErrors();
        }
    }
}
