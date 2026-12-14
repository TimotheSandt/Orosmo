// --scene lighting de la démo (M10 L9) : la scène de l'éclairage avancé, jouée par l'API simple. Chaque effet éteint seul change
// l'image (même caméra, mêmes objets) ; réflexions écran et éclairage global éteints retirent leurs passes du graphe ; l'éclairage
// précalculé est cuit dans un fichier, relu, et remplace les captures des sondes. Sur chaque backend, sans erreur de validation.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include "scene/lighting_scene.hpp"
#include "launch_options.hpp"

#include <orosmo/core/profiler.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/render_graph.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <glm/glm.hpp>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
namespace rd = orosmo::renderer;

namespace
{

constexpr int kWidth = 480;
constexpr int kHeight = 270;
constexpr int kFrames = 40; // la grille de sondes a assez avancé pour que son effet se voie

app::ApplicationSettings lightingSettings(rhi::Backend backend, const orosmo::core::IClock *clock, bool bake, bool gpuTimings)
{
    app::ApplicationSettings s;
    s.title = "m10-l9 lighting scene";
    s.width = kWidth;
    s.height = kHeight;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = bake ? 0 : 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    s.bakeLighting = bake;
    s.gpuTimings = gpuTimings;
    return s;
}

// Lightmaps rapides pour les tests (la cuisson de la démo prend le préréglage Medium).
void quickLightmaps(oro::Game &game)
{
    rd::LightmapSettings &s = game.lightmapSettings();
    s.texelsPerUnit = 4.0f;
    s.directSamples = s.indirectSamples = s.environmentSamples = 16;
    s.bounces = 1;
}

struct Rendered
{
    rd::Image image;
    std::vector<std::string> passes; // passes exécutées à la dernière image
    bool gpuTimed = false;           // `Application::gpuTimingsActive()`
    bool timestamps = false;         // `Capabilities::timestampQueries` du périphérique
    std::vector<double> passMs;      // avec `gpuTimings` : dernier temps de chaque passe de `passes` (Profiler)
    glm::vec3 cameraPosition{0.0f};  // caméra de l'application à la dernière image (caméra libre de la scène : G1297)
    glm::vec3 cameraForward{0.0f};
};

bool hasPass(const Rendered &rendered, std::string_view prefix)
{
    return std::any_of(rendered.passes.begin(), rendered.passes.end(), [&](const std::string &pass) { return pass.starts_with(prefix); });
}

// La scène rendue `frames` images (horloge fixe), ou cuite jusqu'à l'écriture du fichier avec `setup.bake`.
Rendered renderLighting(rhi::Backend backend, const demo::LightingSetup &setup, int frames = kFrames, bool gpuTimings = false)
{
    orosmo::core::ManualClock clock;
    oro::Game game(lightingSettings(backend, &clock, setup.bake, gpuTimings));
    demo::prepareLightingGame(game, setup);
    // M10 bis L18 : la boule de verre de la scène est un fichier d'objet de la démo, lu tel quel (le binaire des tests est
    // compilé en release, qui lirait sinon les `.asset` de `make release`).
    game.setAssetFiles(oro::AssetFiles::Sources).setAssetDirectory(tests::repoRoot(__FILE__) / "apps" / "demo" / "assets");
    quickLightmaps(game);
    auto created = app::Application::create(game.settings());
    INFO((created ? std::string() : created.error().message));
    REQUIRE(created.has_value());
    std::unique_ptr<app::Application> application = std::move(*created);
    auto attached = game.attach(*application, demo::kLightingSceneName);
    INFO((attached ? std::string() : attached.error().message));
    REQUIRE(attached.has_value());
    Rendered rendered;
    int frame = 0;
    for (; frame < (setup.bake ? 600 : frames); ++frame)
    {
        clock.advance(std::chrono::microseconds(16667));
        auto continued = application->frame();
        INFO((continued ? std::string() : continued.error().message));
        REQUIRE(continued.has_value());
        if (!*continued)
            break;
    }
    if (setup.bake)
    {
        INFO("frames ", frame);
        CHECK(frame < 600);
        CHECK_FALSE(application->bakingLighting());
    }
    else
    {
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        rendered.image = std::move(*image);
        rendered.passes = application->scene().renderGraph().executionOrder();
        rendered.gpuTimed = application->gpuTimingsActive();
        rendered.timestamps = application->device().capabilities().timestampQueries;
        rendered.cameraPosition = application->camera().position();
        rendered.cameraForward = application->camera().forward();
        if (gpuTimings)
        {
            for (const std::string &pass : rendered.passes)
            {
                const auto last = orosmo::core::Profiler::GetLastTime(application->scene().renderGraph().profilePrefix() + pass);
                rendered.passMs.push_back(std::chrono::duration<double, std::milli>(last).count());
            }
        }
    }
    CHECK(application->device().validationErrorCount() == 0);
    CHECK(game.error().empty());
    game.detach();
    return rendered;
}

// G1295 : la scène avec ses touches 1 à 7 (`LightingSetup::liveToggles`), jouées par `Game::simulateKey` : chaque élément de
// `presses` est une suite de touches appuyées ensemble, puis relâchées, suivie de `settle` images. Chaque image doit réussir.
Rendered renderToggled(rhi::Backend backend, demo::LightingSetup setup, const std::vector<std::vector<oro::Key>> &presses, int settle = 3)
{
    orosmo::core::ManualClock clock;
    oro::Game game(lightingSettings(backend, &clock, false, false));
    setup.liveToggles = true;
    demo::prepareLightingGame(game, setup);
    game.setAssetFiles(oro::AssetFiles::Sources).setAssetDirectory(tests::repoRoot(__FILE__) / "apps" / "demo" / "assets");
    auto created = app::Application::create(game.settings());
    INFO((created ? std::string() : created.error().message));
    REQUIRE(created.has_value());
    std::unique_ptr<app::Application> application = std::move(*created);
    auto attached = game.attach(*application, demo::kLightingSceneName);
    INFO((attached ? std::string() : attached.error().message));
    REQUIRE(attached.has_value());
    int frame = 0;
    const auto step = [&]
    {
        clock.advance(std::chrono::microseconds(16667));
        auto continued = application->frame();
        INFO("frame ", frame, ": ", (continued ? std::string() : continued.error().message));
        REQUIRE(continued.has_value());
        REQUIRE(*continued);
        ++frame;
    };
    for (int i = 0; i < settle; ++i)
        step();
    for (const std::vector<oro::Key> &keys : presses)
    {
        for (const oro::Key key : keys)
            game.simulateKey(key, true);
        step();
        for (const oro::Key key : keys)
            game.simulateKey(key, false);
        for (int i = 0; i < settle; ++i)
            step();
    }
    Rendered rendered;
    auto image = application->readOutput();
    REQUIRE(image.has_value());
    rendered.image = std::move(*image);
    rendered.passes = application->scene().renderGraph().executionOrder();
    CHECK(application->device().validationErrorCount() == 0);
    CHECK(game.error().empty());
    game.detach();
    return rendered;
}

// Pixels dont un canal diffère de plus de 3.
std::size_t changedPixels(const rd::Image &a, const rd::Image &b)
{
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    std::size_t changed = 0;
    for (std::size_t i = 0; i < static_cast<std::size_t>(a.width) * a.height; ++i)
    {
        for (std::size_t k = 0; k < 3; ++k)
        {
            const int delta = int(a.rgba[i * 4 + k]) - int(b.rgba[i * 4 + k]);
            if (delta > 3 || delta < -3)
            {
                ++changed;
                break;
            }
        }
    }
    return changed;
}

} // namespace

TEST_SUITE("apps/demo-lighting")
{
    TEST_CASE("M10-L9 printPassTimes names the timer source: gpu keys for GPU timers, cpu keys for the CPU fallback")
    {
        const std::vector<demo::PassTime> passes = {{"scene", 2.0, 1.5}, {"post.ssr.trace", 0.75, 0.5}};
        std::ostringstream gpu;
        demo::printPassTimes(gpu, passes, demo::TimerSource::kGpu);
        CHECK(gpu.str() == "Perf: pass timers source=gpu\n"
                           "Perf: pass scene gpuMedianMs=2.0000 gpuLowMs=1.5000\n"
                           "Perf: pass post.ssr.trace gpuMedianMs=0.7500 gpuLowMs=0.5000\n"
                           "Perf: passes total gpuMedianMs=2.7500 gpuLowMs=2.0000\n");
        std::ostringstream cpu;
        demo::printPassTimes(cpu, passes, demo::TimerSource::kCpu);
        CHECK(cpu.str() == "Perf: pass timers source=cpu\n"
                           "Perf: pass scene cpuMedianMs=2.0000 cpuLowMs=1.5000\n"
                           "Perf: pass post.ssr.trace cpuMedianMs=0.7500 cpuLowMs=0.5000\n"
                           "Perf: passes total cpuMedianMs=2.7500 cpuLowMs=2.0000\n");
        CHECK(cpu.str().find("gpu") == std::string::npos); // rien de CPU sous une clé GPU
    }
}

TEST_SUITE("apps/demo-lighting/gpu")
{
    TEST_CASE("M10bis-G1297 lighting scene: without input the camera keeps its start view")
    {
        REQUIRE_GPU_ALLOWED();
        // La caméra libre (G1297) ne lit les entrées qu'avec une fenêtre : sans fenêtre (captures, cuisson, tests), les images
        // gardent la vue de départ posée par `placeCamera` — celles d'avant la caméra libre, à l'octet.
        const glm::vec3 kCameraPosition{0.0f, 1.9f, 4.9f};
        const glm::vec3 kCameraLookAt{0.0f, 1.0f, -0.6f};
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            const Rendered rendered = renderLighting(backend, {}, 10);
            CHECK(rendered.cameraPosition == kCameraPosition);
            CHECK(rendered.cameraForward == glm::normalize(kCameraLookAt - kCameraPosition));
        }
    }

    TEST_CASE("M10-L9 lighting scene: each effect turned off alone changes the picture; reflections and GI off leave the graph")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            const demo::LightingSetup all{};
            const Rendered reference = renderLighting(backend, all);
            CHECK(hasPass(reference, "post.ssr"));
            CHECK(hasPass(reference, "gi."));
            CHECK(hasPass(reference, "transmission.copy")); // M10 bis L18 : la boule de verre (A153 point 6)
            CHECK(hasPass(reference, "transmission"));
            // Seuils : le quart environ de ce que chaque effet change à 480 × 270 (mesuré : docs/STATUS.md, « M10 lot L9 »).
            struct Effect
            {
                const char *name;
                bool demo::LightingEffects::*member;
                std::size_t minChanged;
            };
            const Effect effects[] = {
                {"point shadows", &demo::LightingEffects::pointShadows, 450},
                {"area lights", &demo::LightingEffects::areaLights, 3000},
                {"reflections", &demo::LightingEffects::reflections, 2800},
                {"soft shadows", &demo::LightingEffects::softShadows, 230},
                {"emissive lighting", &demo::LightingEffects::emissiveLighting, 5000},
                {"global illumination", &demo::LightingEffects::globalIllumination, 9000},
                {"dedicated shadows", &demo::LightingEffects::dedicatedShadows, 20},
            };
            for (const Effect &effect : effects)
            {
                demo::LightingSetup setup;
                setup.effects.*effect.member = false;
                const Rendered without = renderLighting(backend, setup);
                const std::size_t changed = changedPixels(reference.image, without.image);
                MESSAGE(std::string(tests::backendName(backend)), " ", std::string(effect.name), " off: ", changed, " pixels changed of ", kWidth * kHeight);
                CHECK(changed >= effect.minChanged);
                if (effect.member == &demo::LightingEffects::reflections)
                    CHECK_FALSE(hasPass(without, "post.ssr"));
                if (effect.member == &demo::LightingEffects::globalIllumination)
                    CHECK_FALSE(hasPass(without, "gi."));
            }
        }
    }

    TEST_CASE("G1295 lighting scene keys: emissive lighting on then global illumination off (the author's sequence) draws every frame")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            demo::LightingSetup setup; // point shadows 1, area lights 1, reflections 0, soft shadows 1, emissive 0, GI 1, dedicated 1
            setup.effects.reflections = false;
            setup.effects.emissiveLighting = false;
            (void)renderToggled(backend, setup, {{oro::Key::Num5}, {oro::Key::Num6}, {oro::Key::Num6}, {oro::Key::Num5}});
        }
    }

    TEST_CASE("G1295 lighting scene keys: each effect turned off then on again between two frames, from the scene's default state")
    {
        REQUIRE_GPU_ALLOWED();
        constexpr oro::Key kKeys[] = {oro::Key::Num1, oro::Key::Num2, oro::Key::Num3, oro::Key::Num4,
                                      oro::Key::Num5, oro::Key::Num6, oro::Key::Num7};
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            std::vector<std::vector<oro::Key>> presses;
            for (const oro::Key key : kKeys) // chaque touche seule, deux fois (éteint, rallumé)
            {
                presses.push_back({key});
                presses.push_back({key});
            }
            for (const oro::Key key : kKeys) // puis toutes éteintes une à une, et rallumées dans l'ordre inverse
                presses.push_back({key});
            for (auto it = std::rbegin(kKeys); it != std::rend(kKeys); ++it)
                presses.push_back({*it});
            presses.push_back({oro::Key::Num5, oro::Key::Num6}); // deux effets dans la même image
            presses.push_back({oro::Key::Num6, oro::Key::Num5});
            (void)renderToggled(backend, demo::LightingSetup{}, presses, 2);
        }
    }

    TEST_CASE("G1295 lighting scene keys: global illumination turned off by its key gives the picture of a scene started without it")
    {
        // Sous OpenGL, un programme compilé pour l'éclairage global, encore utilisé après son arrêt, lirait sans erreur les tampons
        // des sondes encore liés : l'image garderait les rebonds. L'image après la touche est celle d'un départ sans éclairage global.
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            demo::LightingSetup on;
            on.effects.reflections = false; // réflexions écran : leur historique ferait différer les deux images
            const Rendered toggled = renderToggled(backend, on, {{oro::Key::Num6}}, 6); // 3 + 1 + 6 images
            demo::LightingSetup off = on;
            off.effects.globalIllumination = false; // sans touches : le plugin n'est pas créé, aucun programme ne lit les sondes
            const Rendered started = renderLighting(backend, off, 10);
            const std::size_t changed = changedPixels(toggled.image, started.image);
            MESSAGE(std::string(tests::backendName(backend)), " GI off by key vs started off: ", changed, " pixels changed of ", kWidth * kHeight);
            CHECK(changed <= 50);
        }
    }

    TEST_CASE("M10-L9 lighting scene: the baked lighting is baked to a file, read back without captures, and changes the picture")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            const tests::TempDir dir("orosmo_m10_l9");
            demo::LightingSetup bake;
            bake.bake = true;
            bake.bakedFile = dir.path / "m10-lighting.oglight";
            (void)renderLighting(backend, bake);
            REQUIRE(std::filesystem::is_regular_file(bake.bakedFile));

            demo::LightingSetup realtime; // sans éclairage global : la lumière ne rebondit pas
            realtime.effects.globalIllumination = false;
            const Rendered direct = renderLighting(backend, realtime);
            demo::LightingSetup baked = realtime;
            baked.effects.bakedLighting = true;
            baked.bakedFile = bake.bakedFile;
            const Rendered read = renderLighting(backend, baked);
            const std::size_t changed = changedPixels(direct.image, read.image);
            MESSAGE(std::string(tests::backendName(backend)), " baked lighting on: ", changed, " pixels changed of ", kWidth * kHeight);
            CHECK(changed >= 13000);
            CHECK_FALSE(hasPass(read, "gi.capture")); // lu sans capture
        }
    }

    TEST_CASE("M10-L9 ApplicationSettings::gpuTimings: every pass of the graph is timed on the GPU, and nothing is installed without it")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            const Rendered timed = renderLighting(backend, demo::LightingSetup{}, 12, true);
            CHECK(timed.gpuTimed == timed.timestamps);
            REQUIRE(timed.passMs.size() == timed.passes.size());
            REQUIRE_FALSE(timed.passes.empty());
            for (std::size_t i = 0; i < timed.passes.size(); ++i)
            {
                INFO(timed.passes[i], " ", timed.passMs[i], " ms");
                CHECK(timed.passMs[i] > 0.0);
            }
            CHECK(orosmo::core::Profiler::GetGpuTimerFactory() == nullptr); // retiré avec l'application
            const Rendered plain = renderLighting(backend, demo::LightingSetup{}, 2);
            CHECK_FALSE(plain.gpuTimed);
        }
    }

    TEST_CASE("M10-L9 ApplicationSettings::gpuTimings: a second application keeps the first one's GPU timers, and "
              "gpuTimingsActive follows Profiler::GpuTimingsEnabled")
    {
        REQUIRE_GPU_ALLOWED();
        using orosmo::core::Profiler;
        struct EnabledGuard // le commutateur global est rendu tel quel, même si un CHECK échoue
        {
            bool previous = Profiler::GpuTimingsEnabled();
            ~EnabledGuard() { Profiler::SetGpuTimingsEnabled(previous); }
        } guard;
        Profiler::SetGpuTimingsEnabled(true);
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            orosmo::core::ManualClock clock;
            REQUIRE(Profiler::GetGpuTimerFactory() == nullptr);
            auto first = app::Application::create(lightingSettings(backend, &clock, false, true));
            INFO((first ? std::string() : first.error().message));
            REQUIRE(first.has_value());
            const bool timestamps = (*first)->device().capabilities().timestampQueries;
            CHECK((*first)->gpuTimingsActive() == timestamps);
            const orosmo::core::IGpuTimerFactory *installed = Profiler::GetGpuTimerFactory();
            CHECK((installed != nullptr) == timestamps);

            // La seconde ne remplace pas le fournisseur de la première : pas de minuteries GPU pour elle.
            auto second = app::Application::create(lightingSettings(backend, &clock, false, true));
            INFO((second ? std::string() : second.error().message));
            REQUIRE(second.has_value());
            CHECK(Profiler::GetGpuTimerFactory() == installed);
            CHECK_FALSE((*second)->gpuTimingsActive());
            CHECK((*first)->gpuTimingsActive() == timestamps);

            // Commutateur global éteint : mesures CPU, plus de minuteries GPU annoncées ; rallumé : de nouveau.
            Profiler::SetGpuTimingsEnabled(false);
            CHECK_FALSE((*first)->gpuTimingsActive());
            Profiler::SetGpuTimingsEnabled(true);
            CHECK((*first)->gpuTimingsActive() == timestamps);

            // Pas d'image : deux périphériques OpenGL vivants à la fois ne rendent pas chacun dans son contexte (le dernier créé
            // est courant) ; la création et la destruction suffisent ici.
            CHECK((*first)->device().validationErrorCount() == 0);
            CHECK((*second)->device().validationErrorCount() == 0);
            second->reset(); // la seconde part sans retirer le fournisseur de la première
            CHECK(Profiler::GetGpuTimerFactory() == installed);
            CHECK((*first)->gpuTimingsActive() == timestamps);
            first->reset();
            CHECK(Profiler::GetGpuTimerFactory() == nullptr);
        }
    }
}
