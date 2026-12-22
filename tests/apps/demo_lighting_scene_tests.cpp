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
#include <orosmo/ui/ui.hpp>
#include <orosmo/ui/widgets.hpp>

#include <glm/glm.hpp>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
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

    TEST_CASE("M10bis lighting HUD: the frame limit names the GPU, vsync or the CPU, and n/d without GPU timers")
    {
        CHECK(demo::frameLimitText(16.4, 10.5, false) == "Limit: CPU (GPU busy 10.50 of 16.40 ms)");
        CHECK(demo::frameLimitText(16.4, 15.0, false) == "Limit: GPU (passes 15.00 of 16.40 ms)");
        CHECK(demo::frameLimitText(16.4, 15.0, true) == "Limit: GPU (passes 15.00 of 16.40 ms)");
        CHECK(demo::frameLimitText(33.3, 10.0, true) == "Limit: vsync or CPU (GPU 10.00 of 33.30 ms; --vsync off to see)");
        CHECK(demo::frameLimitText(16.4, std::nullopt, false) == "Limit: n/d (no GPU timers)");
        CHECK(demo::frameLimitText(16.4, std::nullopt, true) == "Limit: n/d (no GPU timers)   vsync on");
        CHECK(demo::frameLimitText(0.0, 3.0, false) == "Limit: n/d (no GPU timers)"); // pas encore d'intervalle
    }

    TEST_CASE("G1306 lighting scene: dynamic resolution on at start only when played in a window ; an explicit budget wins")
    {
        const demo::LightingRun window;
        CHECK(demo::startingDynamicResolutionMs(window) == demo::kDefaultDynamicResolutionMs);
        demo::LightingRun run = window;
        run.headless = true;
        CHECK_FALSE(demo::startingDynamicResolutionMs(run).has_value());
        run = window;
        run.captureDirectory = "out";
        CHECK_FALSE(demo::startingDynamicResolutionMs(run).has_value());
        run = window;
        run.setup.bake = true;
        CHECK_FALSE(demo::startingDynamicResolutionMs(run).has_value());
        run = window;
        run.perfReport = "report.json";
        CHECK_FALSE(demo::startingDynamicResolutionMs(run).has_value());
        run = window;
        run.gpuTimings = true;
        CHECK_FALSE(demo::startingDynamicResolutionMs(run).has_value());
        run.headless = true;
        run.dynamicResolutionMs = 8.0f; // demandé : gardé partout
        CHECK(demo::startingDynamicResolutionMs(run) == 8.0f);
    }

    TEST_CASE("M10bis lighting HUD: the scene's own lines replace the demo's (frame, GPU, limit, draws, lights and GI, effects)")
    {
        demo::LightingHudSample sample;
        sample.updateMs = 0.5;
        sample.drawMs = 15.25;
        sample.intervalMs = 16.0;
        sample.gpuMs = 14.0;
        sample.drawCalls = 779;
        sample.instances = 812;
        sample.shadowDrawCalls = 40;
        sample.lights = 6;
        sample.gi = orosmo::renderer::GiStats{};
        sample.gi->grids = 2;
        sample.gi->probesCaptured = 3;
        sample.gi->reflectionsCaptured = 1;
        sample.gi->wakeups = 4;
        sample.build = "release";
        demo::LightingEffects effects;
        effects.reflections = false;
        PerformanceText text;
        text.fps = "FPS: 62"; // lignes communes gardées
        text.cpuGraph = "CPU work (ms): last 15.75  max 20.00";
        demo::writeLightingHudText(text, sample, effects);
        CHECK(text.fps == "FPS: 62");
        CHECK(text.cpuGraph == "CPU update + draw (ms): last 15.75  max 20.00");
        CHECK(text.frame == "Frame: update 0.50 ms   draw 15.25 ms (vsync and GPU waits included)");
        CHECK(text.gpu == "GPU (sum of passes): 14.00 ms");
        CHECK(text.cpu == "Limit: GPU (passes 14.00 of 16.00 ms)   build release");
        CHECK(text.draws == "Draws: scene 779 (812 instanced shapes)   shadows 40");
        CHECK(text.objects == "Lights 6   GI at rest: 2 grids, captured 3 probes + 1 reflections this frame, 4 wakeups");
        CHECK(text.modes ==
              "Effects (1-7): point shadows on  area on  SSR off  soft on  emissive on  GI on  dedicated on   (8) dynamic res. off");
        sample.gpuMs.reset();
        sample.gi.reset();
        demo::writeLightingHudText(text, sample, effects);
        CHECK(text.gpu == "GPU (sum of passes): n/d");
        CHECK(text.objects == "Lights 6   GI off");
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
                MESSAGE(std::string(tests::backendName(backend)), " ", std::string(effect.name), " off: ", changed, " pixels changed of ",
                        kWidth * kHeight);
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
            MESSAGE(std::string(tests::backendName(backend)), " GI off by key vs started off: ", changed, " pixels changed of ",
                    kWidth * kHeight);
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

    TEST_CASE("M10bis lighting HUD: the performance panel is shown with the scene's measures, and Ctrl+F changes its level")
    {
        REQUIRE_GPU_ALLOWED();
        using orosmo::core::Profiler;
        struct EnabledGuard // le panneau coupe le commutateur global (--gpu-timings off) : rendu même si un REQUIRE échoue
        {
            bool previous = Profiler::GpuTimingsEnabled();
            ~EnabledGuard() { Profiler::SetGpuTimingsEnabled(previous); }
        } guard;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            INFO(std::string(tests::backendName(backend)));
            orosmo::core::ManualClock clock;
            app::ApplicationSettings settings = lightingSettings(backend, &clock, false, false);
            settings.ui = true;
            settings.theme = "themes/hud.json";
            oro::Game game(settings);
            demo::LightingSetup setup;
            setup.liveToggles = true;
            setup.hud = true;
            setup.hudLevel = demo::HudLevel::kFull;
            setup.gpuTimings = demo::GpuTimingsMode::kOff; // pas de minuteries : la ligne GPU dit n/d
            demo::prepareLightingGame(game, setup);
            game.setAssetFiles(oro::AssetFiles::Sources).setAssetDirectory(tests::repoRoot(__FILE__) / "apps" / "demo" / "assets");
            auto created = app::Application::create(game.settings());
            INFO((created ? std::string() : created.error().message));
            REQUIRE(created.has_value());
            std::unique_ptr<app::Application> application = std::move(*created);
            auto attached = game.attach(*application, demo::kLightingSceneName);
            INFO((attached ? std::string() : attached.error().message));
            REQUIRE(attached.has_value());
            const auto step = [&]
            {
                clock.advance(std::chrono::microseconds(16667));
                auto continued = application->frame();
                INFO((continued ? std::string() : continued.error().message));
                REQUIRE(continued.has_value());
                REQUIRE(*continued);
            };
            for (int i = 0; i < 20; ++i) // plus d'un rafraîchissement du panneau (0,25 s)
                step();
            const auto label = [&](std::string_view id) -> std::string
            {
                const auto *widget = dynamic_cast<const orosmo::ui::Label *>(application->ui().find(id));
                REQUIRE(widget != nullptr);
                return widget->text();
            };
            CHECK(label("fps").starts_with("FPS: "));
            CHECK(label("frame").starts_with("Frame: update "));
            CHECK(label("gpu") == "GPU (sum of passes): n/d");
            CHECK(label("cpu").starts_with("Limit: n/d (no GPU timers)"));
            CHECK(label("draws").starts_with("Draws: scene "));
            CHECK(label("objects").starts_with("Lights "));
            CHECK(label("modes").starts_with("Effects (1-7): "));
            CHECK(label("hint") == "Esc: quit   Ctrl+F: HUD level   1-7: effects   8: dynamic resolution   R: reset view");
            CHECK(application->ui().find("hudPanel")->visible());
            CHECK_FALSE(application->ui().find("hudGraph")->visible());
            // Ctrl+F : full -> graph (l'historique en bas à droite).
            game.simulateKey(oro::Key::Control, true);
            game.simulateKey(oro::Key::F, true);
            step();
            game.simulateKey(oro::Key::F, false);
            game.simulateKey(oro::Key::Control, false);
            step();
            CHECK(application->ui().find("hudGraph")->visible());
            // 8 : résolution dynamique (REN-20) allumée avec FSR 1, puis éteinte : la mise à l'échelle de départ revient.
            for (const bool on : {true, false})
            {
                game.simulateKey(oro::Key::Num8, true);
                step();
                game.simulateKey(oro::Key::Num8, false);
                step();
                CHECK(game.dynamicResolution() == on);
                CHECK(game.upscaler() == (on ? oro::Upscaler::Fsr1 : oro::Upscaler::Bilinear));
            }
            CHECK(game.targetFrameMs() == demo::kDefaultDynamicResolutionMs);
            CHECK(application->device().validationErrorCount() == 0);
            CHECK(game.error().empty());
            game.detach();
        }
    }
}
