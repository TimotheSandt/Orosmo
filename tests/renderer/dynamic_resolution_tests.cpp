// REN-20b (M10 bis L4, noyau) : contrôleur de résolution dynamique (`DynamicResolution`).
// Suite CPU « renderer/dynamic-resolution » (temps simulés, sans GPU) : convergence vers le budget, aucune oscillation avec un bruit
// fixé par graine (et même suite d'échelles pour la même graine), bornes et pas respectés, hystérésis et refroidissement, réglages
// invalides refusés (std::expected), temps invalides rejetés.
// Suite GPU « renderer/dynamic-resolution/gpu », sur chaque backend, validation à 0 :
//   - échelle 0,5 : la scène est rendue à demi-taille (identique au rendu direct à cette taille), puis remise à la taille de sortie
//     par la mise à l'échelle bilinéaire (comparée à une référence CPU) ;
//   - échelle 1 : image identique à l'octet près à celle d'un renderer sans contrôleur, aussi après un passage à 0,5 ;
//   - les minuteries GPU pilotent l'échelle ; à échelle stable, ni la cible de scène ni le graphe ne sont refaits ;
//   - coût (minuteries GPU) à 960 × 540, images avant/après pour le journal (OROSMO_TEST_DUMP=<dossier>).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/dynamic_resolution.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

// ── Modèle de coût simulé : temps(s) = fixe + parPixel · s² (le coût d'une scène suit surtout le nombre de pixels) ──────────
struct Load
{
    double fixedMs = 4.0;
    double pixelMs = 20.0;
    double at(double scale) const { return fixedMs + pixelMs * scale * scale; }
};

// Bruit uniforme dans [-1, 1] tiré d'un mt19937 (suite fixée par la norme) converti à la main : uniform_real_distribution varie
// d'une bibliothèque standard à l'autre.
struct Noise
{
    std::mt19937 engine;
    explicit Noise(std::uint32_t seed) : engine(seed) {}
    double next() { return static_cast<double>(engine()) / 4294967295.0 * 2.0 - 1.0; }
};

// Joue `frames` images : chaque temps est celui du modèle à l'échelle courante, multiplié par (1 + amplitude · bruit).
std::vector<float> simulate(rd::DynamicResolution &dyn, const Load &load, int frames, double amplitude = 0.0, std::uint32_t seed = 1)
{
    Noise noise(seed);
    std::vector<float> scales;
    scales.reserve(static_cast<std::size_t>(frames));
    for (int i = 0; i < frames; ++i)
    {
        const double t = load.at(dyn.scale()) * (1.0 + amplitude * noise.next());
        scales.push_back(dyn.update(t));
    }
    return scales;
}

rd::DynamicResolution make(const rd::DynamicResolutionSettings &settings = {})
{
    auto dyn = rd::DynamicResolution::create(settings);
    INFO((dyn ? std::string() : dyn.error().message));
    REQUIRE(dyn.has_value());
    return std::move(*dyn);
}

// Plus grande échelle de la grille dont le coût tient dans le budget (minScale si aucune).
float bestScale(const rd::DynamicResolution &dyn, const Load &load)
{
    for (std::uint32_t k = 0; k < dyn.levelCount(); ++k)
    {
        if (load.at(dyn.scaleOfLevel(k)) <= dyn.settings().targetFrameTimeMs)
        {
            return dyn.scaleOfLevel(k);
        }
    }
    return dyn.settings().minScale;
}

bool onGrid(const rd::DynamicResolution &dyn, float scale)
{
    for (std::uint32_t k = 0; k < dyn.levelCount(); ++k)
    {
        if (dyn.scaleOfLevel(k) == scale)
        {
            return true;
        }
    }
    return false;
}

// ── GPU ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────

void addQuad(rd::MeshData &d, float x0, float y0, float x1, float y1, float z, const glm::vec3 (&colors)[4])
{
    const auto base = static_cast<std::uint32_t>(d.vertices.size() / 9);
    const float xs[4] = {x0, x1, x1, x0};
    const float ys[4] = {y0, y0, y1, y1};
    for (int i = 0; i < 4; ++i)
    {
        d.vertices.insert(d.vertices.end(), {xs[i], ys[i], z, 0.0f, 0.0f, 1.0f, colors[i].r, colors[i].g, colors[i].b});
    }
    d.indices.insert(d.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

// Damier vertical de `cell` de côté, dans le plan z.
rd::MeshData checker(float x0, float y0, float x1, float y1, float z, float cell, const glm::vec3 &a, const glm::vec3 &b)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "dynres.checker";
    int row = 0;
    for (float y = y0; y < y1; y += cell, ++row)
    {
        int column = 0;
        for (float x = x0; x < x1; x += cell, ++column)
        {
            const glm::vec3 &c = ((row + column) & 1) != 0 ? a : b;
            addQuad(d, x, y, std::min(x + cell, x1), std::min(y + cell, y1), z, {c, c, c, c});
        }
    }
    return d;
}

// Dégradé horizontal du noir au blanc.
rd::MeshData gradient(float x0, float y0, float x1, float y1, float z)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "dynres.gradient";
    const glm::vec3 black(0.0f);
    const glm::vec3 white(1.0f);
    addQuad(d, x0, y0, x1, y1, z, {black, white, white, black});
    return d;
}

// Damier horizontal (sol, normale +Y) en y = 0.
rd::MeshData floorChecker(float x0, float x1, float z0, float z1, float cell, const glm::vec3 &a, const glm::vec3 &b)
{
    rd::MeshData d;
    d.attributeSizes = {3, 3, 3};
    d.name = "dynres.floor";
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

// Boîte de demi-côtés `half` centrée en `center`, une couleur.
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

// SceneRenderer seul (aucun plugin), sortie RGBA8, lumière ambiante 1 (couleur affichée = couleur des sommets) ou soleil.
struct DynScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::unique_ptr<rd::LightManager> lights;
    std::shared_ptr<rd::ShaderProgram> program;
    rd::PostEffects post;
    rd::Camera camera;
    Extent2D size;
    TextureHandle out;

    DynScene(Backend backend, Extent2D extent, bool lit = false, bool postChain = false) : gpu(backend, extent), size(extent)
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
        out = gpu.target(Format::kRGBA8Unorm, size, "dynres.output");
        camera.setAspect(size.width, size.height);
    }
    ~DynScene()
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

    // Une image ; `dyn` (facultatif) encadre l'image comme le ferait une application.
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
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0.05f, 0.05f, 0.08f, 1}}).has_value());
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

    rd::Image image(TextureHandle texture)
    {
        auto img = rd::readImage(*gpu.device, texture);
        REQUIRE(img.has_value());
        return std::move(*img);
    }
    rd::Image image() { return image(out); }
};

// Agrandissement bilinéaire de référence (centres de texels, bords bornés), comme l'échantillonneur linéaire de la copie.
rd::Image bilinearUpscale(const rd::Image &src, std::uint32_t width, std::uint32_t height)
{
    rd::Image dst;
    dst.width = width;
    dst.height = height;
    dst.rgba.resize(static_cast<std::size_t>(width) * height * 4);
    const auto texel = [&](int x, int y, int c)
    {
        x = std::clamp(x, 0, static_cast<int>(src.width) - 1);
        y = std::clamp(y, 0, static_cast<int>(src.height) - 1);
        return static_cast<double>(
            src.rgba[(static_cast<std::size_t>(y) * src.width + static_cast<std::size_t>(x)) * 4 + static_cast<std::size_t>(c)]);
    };
    for (std::uint32_t y = 0; y < height; ++y)
    {
        for (std::uint32_t x = 0; x < width; ++x)
        {
            const double u = (x + 0.5) / width * src.width - 0.5;
            const double v = (y + 0.5) / height * src.height - 0.5;
            const int x0 = static_cast<int>(std::floor(u));
            const int y0 = static_cast<int>(std::floor(v));
            const double fx = u - x0;
            const double fy = v - y0;
            for (int c = 0; c < 4; ++c)
            {
                const double top = texel(x0, y0, c) * (1 - fx) + texel(x0 + 1, y0, c) * fx;
                const double bottom = texel(x0, y0 + 1, c) * (1 - fx) + texel(x0 + 1, y0 + 1, c) * fx;
                dst.rgba[(static_cast<std::size_t>(y) * width + x) * 4 + static_cast<std::size_t>(c)] =
                    static_cast<std::uint8_t>(std::lround(top * (1 - fy) + bottom * fy));
            }
        }
    }
    return dst;
}

int largestDifference(const rd::Image &a, const rd::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
    {
        largest = std::max(largest, std::abs(int(a.rgba[i]) - int(b.rgba[i])));
    }
    return largest;
}

void dump(const rd::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
    {
        (void)rd::savePng(image, fs::path(folder) / (name + ".png"));
    }
}

double milliseconds(std::chrono::nanoseconds t) { return std::chrono::duration<double, std::milli>(t).count(); }

} // namespace

TEST_SUITE("renderer/dynamic-resolution")
{
    TEST_CASE("REN-20b: invalid settings are refused with std::expected and leave the controller unchanged")
    {
        using S = rd::DynamicResolutionSettings;
        const std::vector<std::pair<const char *, S>> bad = {
            {"budget 0", {.targetFrameTimeMs = 0.0f}},
            {"budget < 0", {.targetFrameTimeMs = -1.0f}},
            {"budget NaN", {.targetFrameTimeMs = std::numeric_limits<float>::quiet_NaN()}},
            {"budget inf", {.targetFrameTimeMs = std::numeric_limits<float>::infinity()}},
            {"minScale 0", {.minScale = 0.0f}},
            {"maxScale > 1", {.maxScale = 1.5f}},
            {"min > max", {.minScale = 0.8f, .maxScale = 0.6f}},
            {"step too small", {.scaleStep = 0.001f}},
            {"step > 1", {.scaleStep = 2.0f}},
            {"step NaN", {.scaleStep = std::numeric_limits<float>::quiet_NaN()}},
            {"history 0", {.historyFrames = 0}},
            {"history too long", {.historyFrames = 1000}},
            {"headroom < 0", {.headroom = -0.1f}},
            {"headroom > 0.5", {.headroom = 0.9f}},
            {"cooldown too long", {.cooldownFrames = 100000}},
            {"no step down", {.maxStepsDown = 0}},
            {"no step up", {.maxStepsUp = 0}},
        };
        for (const auto &[what, settings] : bad)
        {
            INFO(what);
            auto created = rd::DynamicResolution::create(settings);
            REQUIRE_FALSE(created.has_value());
            CHECK((created.error().code == core::ErrorCode::kInvalidArgument));
        }
        rd::DynamicResolution dyn = make({.minScale = 0.6f, .maxScale = 0.9f});
        CHECK_FALSE(dyn.enabled()); // désactivé par défaut
        CHECK(dyn.scale() == 0.9f);
        auto refused = dyn.setSettings({.minScale = 0.0f});
        REQUIRE_FALSE(refused.has_value());
        CHECK((refused.error().code == core::ErrorCode::kInvalidArgument));
        CHECK(dyn.settings().minScale == 0.6f);
        CHECK(dyn.settings().maxScale == 0.9f);

        // Temps invalides : rejetés, aucune décision.
        for (const double t : {0.0, -3.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
        {
            CHECK(dyn.update(t) == 0.9f);
        }
        CHECK(dyn.stats().rejectedSamples == 4);
        CHECK(dyn.stats().samples == 0);
    }

    TEST_CASE("REN-20b: the scale grid starts at maxScale, steps by scaleStep and ends exactly at minScale")
    {
        rd::DynamicResolution dyn = make();
        REQUIRE(dyn.levelCount() == 11); // 1, 0.95, ..., 0.5
        CHECK(dyn.scaleOfLevel(0) == 1.0f);
        CHECK(dyn.scaleOfLevel(10) == 0.5f);
        CHECK(dyn.scaleOfLevel(99) == 0.5f);
        for (std::uint32_t k = 1; k < dyn.levelCount(); ++k)
        {
            CHECK(dyn.scaleOfLevel(k) < dyn.scaleOfLevel(k - 1));
            CHECK(dyn.scaleOfLevel(k - 1) - dyn.scaleOfLevel(k) <= 0.05f + 1e-6f);
        }
        // Pas qui ne divise pas l'écart : le dernier niveau est ramené à minScale.
        rd::DynamicResolution coarse = make({.minScale = 0.5f, .maxScale = 1.0f, .scaleStep = 0.3f});
        REQUIRE(coarse.levelCount() == 3);
        CHECK(coarse.scaleOfLevel(1) == doctest::Approx(0.7f));
        CHECK(coarse.scaleOfLevel(2) == 0.5f);
        // Échelle fixe.
        rd::DynamicResolution fixed = make({.minScale = 0.5f, .maxScale = 0.5f});
        CHECK(fixed.levelCount() == 1);
        CHECK(fixed.scale() == 0.5f);
        // Nouveaux réglages : l'échelle courante est gardée au niveau égal ou juste en dessous.
        (void)simulate(dyn, {.fixedMs = 0.0, .pixelMs = 30.0}, 200);
        const float before = dyn.scale();
        REQUIRE(before < 1.0f);
        REQUIRE(dyn.setSettings({.minScale = 0.4f, .maxScale = 1.0f, .scaleStep = 0.1f}).has_value());
        CHECK(dyn.scale() <= before);
        CHECK(dyn.scale() > before - 0.1f - 1e-6f);
        dyn.reset();
        CHECK(dyn.level() == 0);
        CHECK(dyn.scale() == 1.0f);
    }

    TEST_CASE("REN-20b: simulated frame times converge to the budget (largest grid scale that fits) and stay there")
    {
        const std::vector<Load> loads = {{4.0, 20.0}, {2.0, 30.0}, {1.0, 12.0}, {3.0, 50.0}, {0.5, 16.0}, {6.0, 40.0}};
        for (const Load &load : loads)
        {
            INFO("load ", load.fixedMs, " + ", load.pixelMs, " s^2");
            rd::DynamicResolution dyn = make();
            const std::vector<float> scales = simulate(dyn, load, 400);
            const float best = bestScale(dyn, load);
            const double budget = dyn.settings().targetFrameTimeMs;
            // Convergé en moins de 60 images, puis plus aucun changement.
            int lastChange = 0;
            for (int i = 1; i < static_cast<int>(scales.size()); ++i)
            {
                if (scales[static_cast<std::size_t>(i)] != scales[static_cast<std::size_t>(i - 1)])
                {
                    lastChange = i;
                }
            }
            CHECK(lastChange < 60);
            const float final = scales.back();
            INFO("final ", final, " best ", best);
            if (load.at(dyn.settings().minScale) > budget)
            {
                CHECK(final == dyn.settings().minScale); // même la plus petite échelle dépasse : on y reste
                continue;
            }
            CHECK(load.at(final) <= budget);                         // tient dans le budget
            CHECK(final >= best - dyn.settings().scaleStep - 1e-6f); // à un pas au plus de la meilleure échelle
        }
        // Charge légère : on reste à maxScale ; très lourde : minScale, jamais en dessous.
        rd::DynamicResolution light = make();
        for (const float s : simulate(light, {1.0, 5.0}, 300))
        {
            CHECK(s == 1.0f);
        }
        rd::DynamicResolution heavy = make();
        const auto heavyScales = simulate(heavy, {10.0, 200.0}, 300);
        CHECK(heavyScales.back() == 0.5f);
        CHECK(*std::min_element(heavyScales.begin(), heavyScales.end()) == 0.5f);
        // Toutes les échelles rendues sont sur la grille et dans [minScale, maxScale].
        rd::DynamicResolution noisy = make({.minScale = 0.35f, .maxScale = 0.9f, .scaleStep = 0.1f});
        for (const float scale : simulate(noisy, {2.0, 60.0}, 500, 0.3, 99))
        {
            CHECK(onGrid(noisy, scale));
            CHECK(scale >= 0.35f);
            CHECK(scale <= 0.9f);
        }
    }

    TEST_CASE("REN-20b: with seeded noise the scale does not oscillate, and the same seed gives the same scales")
    {
        for (const std::uint32_t seed : {1u, 7u, 42u, 1234u})
        {
            INFO("seed ", seed);
            rd::DynamicResolution dyn = make();
            const Load load{4.0, 20.0};
            const std::vector<float> scales = simulate(dyn, load, 3000, 0.10, seed);
            // Après convergence : ni aller-retour A → B → A, ni plus de deux changements.
            int changes = 0;
            int flips = 0;
            float previous = scales[100];
            float beforePrevious = previous;
            for (std::size_t i = 101; i < scales.size(); ++i)
            {
                if (scales[i] != previous)
                {
                    ++changes;
                    if (scales[i] == beforePrevious)
                    {
                        ++flips;
                    }
                    beforePrevious = previous;
                    previous = scales[i];
                }
            }
            CHECK(changes <= 2);
            CHECK(flips == 0);
            CHECK(load.at(scales.back()) <= dyn.settings().targetFrameTimeMs);

            // Déterminisme (règle 9) : même graine, même suite.
            rd::DynamicResolution again = make();
            CHECK(simulate(again, load, 3000, 0.10, seed) == scales);
        }
    }

    TEST_CASE("REN-20b: bounded steps, hysteresis band and cooldown")
    {
        rd::DynamicResolution dyn = make({.historyFrames = 4, .cooldownFrames = 5, .maxStepsDown = 3, .maxStepsUp = 1});
        // Pic soudain très au-dessus du budget : au plus 3 niveaux à la fois, jamais plus en une décision.
        float previous = dyn.scale();
        for (int i = 0; i < 200; ++i)
        {
            const float s = dyn.update(200.0);
            CHECK(previous - s <= 3 * 0.05f + 1e-5f);
            previous = s;
        }
        CHECK(dyn.scale() == 0.5f);
        CHECK(dyn.stats().decreases == 4); // 10 niveaux : 3 + 3 + 3 + 1
        // Remontée : un niveau à la fois.
        for (int i = 0; i < 400; ++i)
        {
            const float s = dyn.update(1.0);
            CHECK(s - previous <= 0.05f + 1e-5f);
            previous = s;
        }
        CHECK(dyn.scale() == 1.0f);
        CHECK(dyn.stats().increases == 10);

        // Refroidissement : après un changement, cinq temps ignorés, puis quatre pour remplir la moyenne avant toute décision.
        rd::DynamicResolution cool = make({.historyFrames = 4, .cooldownFrames = 5});
        int frame = 0;
        while (cool.update(40.0) == 1.0f)
        {
            ++frame;
        }
        CHECK(frame == 3); // quatrième temps : la moyenne est pleine, décision
        const float first = cool.scale();
        for (int i = 0; i < 5 + 3; ++i)
        {
            CHECK(cool.update(40.0) == first);
        }
        CHECK(cool.stats().ignoredSamples == 5);
        CHECK(cool.update(40.0) < first); // la moyenne (nouvelle échelle) est pleine : nouvelle décision

        // Hystérésis : une moyenne entre budget · (1 − headroom) et le budget ne change rien, dans un sens comme dans l'autre.
        rd::DynamicResolution band = make({.historyFrames = 4});
        const double budget = band.settings().targetFrameTimeMs;
        for (int i = 0; i < 100; ++i)
        {
            band.update(budget * 0.95);
        }
        CHECK(band.scale() == 1.0f);
        (void)band.update(1000.0);
        for (int i = 0; i < 100 && band.scale() == 1.0f; ++i)
        {
            band.update(1000.0);
        }
        const float lowered = band.scale();
        REQUIRE(lowered < 1.0f);
        for (int i = 0; i < 100; ++i)
        {
            band.update(budget * 0.91);
        }
        CHECK(band.scale() == lowered);
    }
}

TEST_SUITE("renderer/dynamic-resolution/gpu")
{
    TEST_CASE("REN-20b: at scale 0.5 the scene is rendered at half size, then bilinearly upscaled to the output size")
    {
        FOR_EACH_BACKEND(backend)
        {
            // Référence : la même scène rendue directement à 32 × 32.
            rd::Image half;
            {
                DynScene small(backend, {32, 32});
                REQUIRE(small.gpu.device);
                rd::Mesh far = small.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
                rd::Mesh near = small.mesh(gradient(-0.6f, -0.3f, 0.2f, 0.4f, -1.5f));
                small.frame({&far, &near});
                half = small.image();
                small.gpu.expectNoValidationErrors();
            }
            DynScene s(backend, {64, 64});
            REQUIRE(s.gpu.device);
            rd::Mesh far = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
            rd::Mesh near = s.mesh(gradient(-0.6f, -0.3f, 0.2f, 0.4f, -1.5f));
            rd::DynamicResolution dyn = make({.minScale = 0.5f, .maxScale = 0.5f});
            dyn.setEnabled(true);
            s.frame({&far, &near}, &dyn);
            CHECK(s.renderer->renderScale() == 0.5f);
            CHECK(s.renderer->frameWidth() == 32);
            CHECK(s.renderer->frameHeight() == 32);
            CHECK(s.renderer->sceneTarget().width() == 32);
            const auto order = s.renderer->renderGraph().executionOrder();
            CHECK(std::find(order.begin(), order.end(), "upscale") != order.end());
            // La scène à demi-taille est celle du rendu direct à 32 × 32, à l'octet près.
            const rd::Image scene = s.image(s.renderer->sceneTarget().color(0));
            REQUIRE(scene.width == 32);
            CHECK(scene.rgba == half.rgba);
            // La sortie (64 × 64) est son agrandissement bilinéaire.
            const rd::Image output = s.image();
            REQUIRE(output.width == 64);
            const rd::Image expected = bilinearUpscale(half, 64, 64);
            const int diff = largestDifference(output, expected);
            INFO("largest difference to the CPU bilinear upscale: ", diff);
            CHECK(diff <= 2);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20b: at scale 1 the image is identical to the byte, also after a detour through scale 0.5; disabled, nothing changes")
    {
        FOR_EACH_BACKEND(backend)
        {
            const Extent2D size{96, 64};
            rd::Image reference;
            {
                DynScene plain(backend, size);
                REQUIRE(plain.gpu.device);
                rd::Mesh far = plain.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
                rd::Mesh near = plain.mesh(gradient(-0.6f, -0.3f, 0.2f, 0.4f, -1.5f));
                plain.frame({&far, &near});
                plain.frame({&far, &near});
                reference = plain.image();
                plain.gpu.expectNoValidationErrors();
            }
            DynScene s(backend, size);
            REQUIRE(s.gpu.device);
            rd::Mesh far = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
            rd::Mesh near = s.mesh(gradient(-0.6f, -0.3f, 0.2f, 0.4f, -1.5f));
            // Budget large : les mesures réelles (même sur un rastériseur logiciel) restent dessous, l'échelle reste 1.
            rd::DynamicResolution dyn = make({.targetFrameTimeMs = 1000.0f});
            if (s.gpu.device->capabilities().timestampQueries)
            {
                REQUIRE(dyn.attachGpuTimer(*s.gpu.device).has_value());
            }
            // Désactivé (défaut) : rien ne change.
            s.frame({&far, &near}, &dyn);
            CHECK(s.image().rgba == reference.rgba);
            CHECK(dyn.stats().samples == 0);
            dyn.setEnabled(true);
            s.frame({&far, &near}, &dyn);
            s.frame({&far, &near}, &dyn);
            CHECK(dyn.scale() == 1.0f);
            CHECK(s.renderer->frameWidth() == 96);
            CHECK_FALSE(s.renderer->upscalingEnabled());
            CHECK(s.image().rgba == reference.rgba);
            // Surcharge simulée : le contrôleur descend à 0,5, l'image change ; puis remonte à 1, l'image redevient la référence.
            for (int i = 0; i < 200 && dyn.scale() > 0.5f; ++i)
            {
                dyn.update(1.0e6);
            }
            REQUIRE(dyn.scale() == 0.5f);
            s.frame({&far, &near}, &dyn);
            CHECK(s.renderer->frameWidth() == 48);
            CHECK(s.image().rgba != reference.rgba);
            dyn.reset();
            s.frame({&far, &near}, &dyn);
            CHECK(s.renderer->frameWidth() == 96);
            CHECK(s.image().rgba == reference.rgba);
            // Désactivé après avoir piloté : le renderer retrouve son échelle d'avant.
            for (int i = 0; i < 200 && dyn.scale() > 0.5f; ++i)
            {
                dyn.update(1.0e6);
            }
            s.frame({&far, &near}, &dyn);
            CHECK(s.renderer->renderScale() == 0.5f);
            dyn.setEnabled(false);
            s.frame({&far, &near}, &dyn);
            CHECK(s.renderer->renderScale() == 1.0f);
            CHECK_FALSE(s.renderer->upscalingEnabled());
            CHECK(s.image().rgba == reference.rgba);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20b: GPU timers drive the scale; at a stable scale neither the scene target nor the graph is rebuilt")
    {
        FOR_EACH_BACKEND(backend)
        {
            DynScene s(backend, {128, 96});
            REQUIRE(s.gpu.device);
            rd::Mesh far = s.mesh(checker(-4, -3, 4, 3, -12.0f, 0.4f, {0.9f, 0.2f, 0.1f}, {0.1f, 0.3f, 0.8f}));
            // Budget impossible : chaque mesure le dépasse, l'échelle descend jusqu'à minScale.
            rd::DynamicResolution dyn = make({.targetFrameTimeMs = 1e-6f, .historyFrames = 2, .cooldownFrames = 0});
            if (!s.gpu.device->capabilities().timestampQueries)
            {
                auto refused = dyn.attachGpuTimer(*s.gpu.device);
                REQUIRE_FALSE(refused.has_value());
                CHECK((refused.error().code == core::ErrorCode::kUnsupported));
                MESSAGE(tests::backendName(backend), ": no timestamp queries, attachGpuTimer refused (kUnsupported)");
                continue;
            }
            REQUIRE(dyn.attachGpuTimer(*s.gpu.device).has_value());
            dyn.setEnabled(true);
            for (int i = 0; i < 80 && dyn.scale() > 0.5f; ++i)
            {
                s.frame({&far}, &dyn);
                s.gpu.device->waitIdle();
            }
            CHECK(dyn.stats().samples > 0);
            CHECK(dyn.stats().decreases > 0);
            CHECK(dyn.stats().averageMs > 0.0);
            REQUIRE(dyn.scale() == 0.5f);
            s.frame({&far}, &dyn); // l'échelle 0,5 est posée par ce beginFrame
            CHECK(s.renderer->frameWidth() == 64);
            // Échelle stable : mêmes attachements, graphe gardé.
            const TextureHandle color = s.renderer->sceneTarget().color(0);
            const std::uint64_t builds = s.renderer->graphBuildCount();
            for (int i = 0; i < 6; ++i)
            {
                s.frame({&far}, &dyn);
                s.gpu.device->waitIdle();
                CHECK(s.renderer->sceneTarget().color(0) == color);
                CHECK(s.renderer->graphReused());
            }
            CHECK(s.renderer->graphBuildCount() == builds);
            CHECK(dyn.scale() == 0.5f);
            s.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-20b GPU cost: frame at scale 1, 0.75 and 0.5 at 960x540, upscale pass, scale change (images for the devlog)")
    {
        FOR_EACH_BACKEND(backend)
        {
            constexpr std::uint32_t kW = 960;
            constexpr std::uint32_t kH = 540;
            DynScene s(backend, {kW, kH}, true, true);
            REQUIRE(s.gpu.device);
            s.camera.setPosition({0.0f, 1.5f, 0.0f});
            s.camera.lookAt({0.0f, 0.6f, -6.0f});
            rd::Mesh floor = s.mesh(floorChecker(-8.0f, 8.0f, -60.0f, -0.5f, 0.25f, {0.75f, 0.72f, 0.66f}, {0.32f, 0.3f, 0.28f}));
            rd::Mesh pole = s.mesh(box({-0.45f, 1.2f, -2.6f}, glm::vec3(0.1f, 1.2f, 0.1f), {0.85f, 0.2f, 0.15f}, "dynres.pole"));
            rd::Mesh focus = s.mesh(box({0.35f, 0.45f, -5.5f}, glm::vec3(0.45f), {0.95f, 0.75f, 0.2f}, "dynres.focus"));
            rd::Mesh farBox = s.mesh(box({1.6f, 0.8f, -14.0f}, glm::vec3(0.8f), {0.2f, 0.45f, 0.9f}, "dynres.far"));
            rd::Mesh farther = s.mesh(box({-2.5f, 1.5f, -30.0f}, glm::vec3(1.5f), {0.3f, 0.8f, 0.4f}, "dynres.farther"));
            // Bloom et tonemapping (scène HDR) : les post-traitements travaillent aussi à la résolution de rendu.
            s.post.bloom->setEnabled(true);
            s.post.tonemap->setEnabled(true);
            const std::string name(tests::backendName(backend));
            const auto scene = [&](rd::DynamicResolution *dyn, rd::ProfilerGpuTimerFactory *timers = nullptr)
            { s.frame({&floor, &pole, &focus, &farBox, &farther}, dyn, timers); };

            // Images avant/après : même caméra, même cadrage ; seule l'échelle change.
            rd::DynamicResolution fixed = make({.minScale = 1.0f, .maxScale = 1.0f});
            fixed.setEnabled(true);
            scene(&fixed);
            dump(s.image(), "devlog_dynres_scale_100_" + name);
            for (const float scale : {0.75f, 0.5f})
            {
                REQUIRE(fixed.setSettings({.minScale = scale, .maxScale = scale}).has_value());
                scene(&fixed);
                dump(s.image(), "devlog_dynres_scale_" + std::to_string(static_cast<int>(scale * 100.0f)) + "_" + name);
            }

            if (!s.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                s.gpu.expectNoValidationErrors();
                continue;
            }
            // Temps GPU de l'image entière (minuterie du contrôleur) et de la passe « upscale » (minuteries du graphe), par échelle.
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
            for (const float scale : {1.0f, 0.75f, 0.5f})
            {
                rd::DynamicResolution measure = make({.minScale = scale, .maxScale = scale, .historyFrames = 16});
                REQUIRE(measure.attachGpuTimer(*s.gpu.device).has_value());
                measure.setEnabled(true);
                double upscaleMs = 0.0;
                double sceneMs = 0.0;
                for (int i = 0; i < 24; ++i)
                {
                    scene(&measure, &timers);
                    s.gpu.device->waitIdle();
                    core::Profiler::Process();
                    upscaleMs = milliseconds(core::Profiler::GetLastTime(prefix + "upscale"));
                    sceneMs = milliseconds(core::Profiler::GetLastTime(prefix + "scene"));
                }
                report += " | scale " + std::to_string(scale) + ": frame " + std::to_string(measure.stats().averageMs) +
                          " ms (scene pass " + std::to_string(sceneMs) + ", upscale or 1:1 copy " + std::to_string(upscaleMs) + ")";
                CHECK(measure.stats().averageMs > 0.0);
            }
            // Coût d'un changement d'échelle sur le CPU (cible de scène et graphe refaits) contre une image stable.
            rd::DynamicResolution swap = make({.minScale = 0.5f, .maxScale = 0.5f});
            swap.setEnabled(true);
            scene(&swap);
            s.gpu.device->waitIdle();
            const auto t0 = std::chrono::steady_clock::now();
            scene(&swap);
            s.gpu.device->waitIdle();
            const auto t1 = std::chrono::steady_clock::now();
            REQUIRE(swap.setSettings({.minScale = 0.75f, .maxScale = 0.75f}).has_value());
            scene(&swap);
            s.gpu.device->waitIdle();
            const auto t2 = std::chrono::steady_clock::now();
            // Contrôleur seul : un update.
            rd::DynamicResolution cpu = make();
            constexpr int kUpdates = 100000;
            Noise noise(3);
            const auto c0 = std::chrono::steady_clock::now();
            float sink = 0.0f;
            for (int i = 0; i < kUpdates; ++i)
            {
                sink += cpu.update(16.0 + noise.next());
            }
            const auto c1 = std::chrono::steady_clock::now();
            CHECK(sink > 0.0f);
            MESSAGE(name, " 960x540 (shared GPU, indicative)", report, " | CPU frame stable ",
                    std::chrono::duration<double, std::milli>(t1 - t0).count(), " ms, with a scale change ",
                    std::chrono::duration<double, std::milli>(t2 - t1).count(), " ms | update() ",
                    std::chrono::duration<double, std::nano>(c1 - c0).count() / kUpdates, " ns");
            s.gpu.expectNoValidationErrors();
        }
    }
}
