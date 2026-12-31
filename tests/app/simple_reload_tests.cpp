// API-29 : modifier les scènes en direct. Une bibliothèque de scènes (tests/app/scene_module/scenes.cpp, OROSMO_SCENES) chargée,
// remplacée par une autre version, rechargée :
//   (a) par défaut, la nouvelle logique continue avec les valeurs nommées (OROSMO_KEEP), les objets et le moniteur ;
//   (b) `ReloadScene::Restart` (ou une scène qui ne nomme rien) : `stop` puis `start` avec le nouveau code ;
//   (c) bibliothèque sans scènes, fichier illisible, compilation en erreur : l'ancien code continue, l'erreur est comptée ;
// sans GPU : les options de la ligne de commande. GPU (headless) : OpenGL et Vulkan. Le délai d'apaisement des constructions
// (d) est dans build_scheduler_tests.cpp.
#include <doctest/doctest.h>

#include "app/animated_arm.hpp"
#include "app/scene_module/probe.hpp"
#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/core/system.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/platform/dynamic_library.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace oro;
namespace app = orosmo::app;

// Les champs de type caractère (`std::vector<char>` de l'exemple complet) : `std::in_range` les refuse, `fitsIn` passe par l'entier
// standard de même taille.
static_assert(oro::detail::fitsIn<char>(std::int64_t{65}) && !oro::detail::fitsIn<char>(std::int64_t{1000}));
static_assert(oro::detail::fitsIn<char8_t>(std::uint64_t{255}) && !oro::detail::fitsIn<char8_t>(std::uint64_t{256}));
static_assert(oro::detail::fitsIn<char32_t>(std::uint64_t{0x10FFFF}));
namespace fs = std::filesystem;
namespace rhi = orosmo::rhi;

namespace
{

fs::path builtLibrary(const std::string &name)
{
    return orosmo::core::system::executablePath().parent_path() / (name + std::string(orosmo::platform::DynamicLibrary::extension()));
}

app::ApplicationSettings settings29(rhi::Backend backend, const orosmo::core::IClock *clock, const fs::path &library)
{
    app::ApplicationSettings s;
    s.title = "api-29 test";
    s.width = 160;
    s.height = 120;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.frames = 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    s.game = app::GameSource::fromLibrary(library, false); // rechargée par le test (`GameModule::reload`)
    s.game->required = true;
    return s;
}

// Une compilation simulée : chaque demande rend le résultat donné à l'image suivante.
struct FakeBuilder final : detail::SceneBuilder
{
    struct Shared
    {
        int requests = 0;
        HotReload watched = HotReload::Off;
        bool ok = false;
    };
    std::shared_ptr<Shared> shared;
    bool pending = false;

    explicit FakeBuilder(std::shared_ptr<Shared> s) : shared(std::move(s)) {}
    void watch(HotReload mode) override { shared->watched = mode; }
    void request() override
    {
        ++shared->requests;
        pending = true;
    }
    bool building() const noexcept override { return false; }
    std::optional<Outcome> poll() override
    {
        if (!std::exchange(pending, false))
            return std::nullopt;
        if (shared->ok)
            return Outcome{true, {}, "done", 5.0};
        return Outcome{false, "src/game/scenes.cpp:12:5: error: 'balle' was not declared", "make: *** [game] Error 1", 12.0};
    }
};

struct Driven29
{
    orosmo::core::ManualClock clock;
    tests::TempDir dir{"api29"};
    fs::path library;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven29(rhi::Backend backend)
        : library(dir.path / ("game" + std::string(orosmo::platform::DynamicLibrary::extension()))),
          game(settings29(backend, &clock, library))
    {
    }
    ~Driven29() { game.detach(); }

    // Remplace la bibliothèque par une version construite (comme l'éditeur de liens).
    void install(const std::string &name)
    {
        const fs::path source = builtLibrary(name);
        REQUIRE_MESSAGE(fs::exists(source), "test library not built: " << source.string());
        fs::copy_file(source, library, fs::copy_options::overwrite_existing);
    }
    void start(const std::string &scene)
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, scene);
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    void frame()
    {
        clock.advance(std::chrono::microseconds(16667));
        auto frame = application->frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
    }
    bool reload()
    {
        auto reloaded = application->game()->reload();
        INFO((reloaded ? std::string() : reloaded.error().message));
        return reloaded.has_value();
    }
    ReloadProbe29 &probe() { return game.data<ReloadProbe29>(); }
};

// A169 : a monitor of an addon, in the program : a reload of the game library leaves it alone.
struct AddonMonitor : Monitor
{
    static inline int starts = 0;
    static inline int ticks = 0;
    static inline int thens = 0;
    static inline std::atomic<bool> finish = false; // its work lasts until then, or until it is cancelled
    void start() override
    {
        ++starts;
        background(
            [](Loader &load)
            {
                while (!finish && !load.stopRequested())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return 7;
            })
            .then([](int value) { thens += value; });
    }
    void update(float) override { ++ticks; }
};
orosmo::core::Result<> addonEntry(app::ModuleContext &module) { return module.addMonitor<AddonMonitor>(); }
constexpr app::ModuleEntry kAddon[] = {{"addon", &addonEntry}};
struct WithAddon
{
    WithAddon() { app::detail::setProjectModules(kAddon); }
    ~WithAddon() { app::detail::setProjectModules({}); }
    WithAddon(const WithAddon &) = delete;
    WithAddon &operator=(const WithAddon &) = delete;
};

bool said(const ReloadStats &stats, const std::string &part)
{
    return std::any_of(stats.lastMessages.begin(), stats.lastMessages.end(),
                       [&part](const std::string &message) { return message.find(part) != std::string::npos; });
}

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-29 projectScenes in a debug build: from the game library, rebuilt by make game in the project")
    {
        const ProjectScenes scenes = projectScenes();
        CHECK(scenes.linked == nullptr);
        CHECK(scenes.fromLibrary);
        CHECK(static_cast<bool>(scenes.builder));
        CHECK(scenes.watchLibrary != nullptr);
        // Le projet de l'exécutable des tests (apps/demo, bin/tests/) a un Makefile : un constructeur, qui ne lance rien sans demande.
        if (const std::unique_ptr<detail::SceneBuilder> builder = detail::makeProjectBuilder())
        {
            builder->watch(HotReload::Off);
            CHECK_FALSE(builder->building());
            CHECK_FALSE(builder->poll().has_value());
        }
        app::ApplicationSettings settings;
        settings.game = app::GameSource::fromLibrary("game");
        detail::watchProjectLibrary(settings, false);
        CHECK(settings.game.has_value());
        app::ApplicationSettings none;
        detail::watchProjectLibrary(none, false);
        CHECK_FALSE(none.game.has_value());
    }

    TEST_CASE("API-29 run: --reload and --reload-scene are taken, a wrong value stops before the window")
    {
        char program[] = "game";
        char reload[] = "--reload";
        char autoValue[] = "auto";
        char how[] = "--reload-scene";
        char restart[] = "restart";
        char wrong[] = "sometimes";
        {
            char *argv[] = {program, reload, wrong, nullptr};
            Game game("api-29", 3, argv);
            game.addScenes({.fromLibrary = true});
            CHECK(game.run("level") == EXIT_FAILURE); // la valeur refusée : rien n'est créé
        }
        {
            char *argv[] = {program, how, wrong, nullptr};
            Game game("api-29", 3, argv);
            CHECK(game.run("level") == EXIT_FAILURE);
        }
        {
            // Pris : une option inconnue de l'application après eux la fait refuser (code 1), sans ouvrir de fenêtre.
            char unknown[] = "--not-an-option";
            char *argv[] = {program, reload, autoValue, how, restart, unknown, nullptr};
            Game game("api-29", 6, argv);
            game.addScene("level", [] { return std::make_unique<Scene>(); });
            CHECK(game.hotReload() == HotReload::Manual);
            CHECK(game.run("level") != EXIT_SUCCESS);
            CHECK(game.hotReload() == HotReload::Auto); // l'option gagne sur le code
            CHECK(game.reloadScene() == ReloadScene::Restart);
            game.setHotReload(HotReload::Off);
            CHECK(game.hotReload() == HotReload::Auto);
        }
        Game plain("api-29");
        CHECK(plain.hotReload() == HotReload::Manual);
        CHECK(plain.reloadScene() == ReloadScene::KeepState);
        plain.setHotReload(HotReload::Auto).setReloadScene(ReloadScene::Restart);
        CHECK(plain.hotReload() == HotReload::Auto);
        CHECK(plain.reloadScene() == ReloadScene::Restart);
        CHECK(plain.reloadStats().reloads == 0);
    }

    TEST_CASE("API-29 data<T> and the board find a value by the name of its type")
    {
        Game game("api-29");
        game.data<ReloadProbe29>().counter = 5;
        CHECK(game.data<ReloadProbe29>().counter == 5);
        game.data<int>() = 3;
        CHECK(game.data<int>() == 3);
        CHECK(game.data<ReloadProbe29>().counter == 5);
        Board board;
        ReloadProbe29 published;
        published.counter = 9;
        board.publish(published);
        board.publish(4);
        CHECK(board.read<ReloadProbe29>().counter == 9);
        CHECK(board.read<int>() == 4);
        CHECK(board.read<float>() == 0.0f);
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-29 (a) keep: the new logic goes on with the values, the objects and the monitor")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven29 d(backend);
            d.install("test_scenes_v1");
            d.game.addScenes({.fromLibrary = true});
            d.start("level");
            for (int i = 0; i < 3; ++i)
                d.frame();
            ReloadProbe29 &p = d.probe();
            REQUIRE(p.version == 1);
            CHECK(p.counter == 3);
            CHECK(p.starts == 1);
            CHECK(p.name == "first");
            CHECK(p.speed == doctest::Approx(1.5));
            CHECK(p.monitorTicks == 3);
            CHECK(p.ballExists);
            CHECK(p.cellsAlive);
            CHECK(p.cellCount == 8);
            CHECK(p.cellReads == 0); // read at each picture, delivered 3 pictures later : still waiting
            const std::uint32_t ball = p.ball;
            const std::size_t objects = d.game.scene()->objectCount();
            const Scene *before = d.game.scene();

            d.install("test_scenes_v2");
            REQUIRE(d.reload());
            d.frame();
            CHECK(p.version == 2);
            CHECK(p.counter == 13); // 3 gardé, +10 : la nouvelle logique
            CHECK(p.starts == 1);   // pas redémarrée
            CHECK(p.stops == 0);
            CHECK(p.reloaded == 1);                 // `reloaded()` du nouveau code
            CHECK(p.speed == doctest::Approx(1.5)); // float -> double
            CHECK(p.extra == 7);                    // nouveau : sa valeur par défaut
            CHECK(p.hits == 4);                     // le vecteur gardé, un de plus
            CHECK(p.inner == 4 + 1000);             // la structure gardée (OROSMO_KEEP à l'intérieur), son vecteur de Vec3 aussi
            CHECK(p.beats == 4);                    // std::atomic
            CHECK(p.ball == ball);                  // le même objet, toujours lié à sa scène
            CHECK(p.ballExists);
            CHECK(p.monitorVersion == 2);
            CHECK(p.monitorTicks == 13); // le moniteur aussi : gardé, +10
            CHECK(p.monitorStarts == 1);
            CHECK(d.game.scene() == before); // même place : une vue qui pointe dans la scène continue
            CHECK(d.game.scene()->objectCount() == objects);
            const ReloadStats stats = d.game.reloadStats();
            CHECK(stats.reloads == 1);
            CHECK(stats.kept == 2);
            CHECK(stats.restarted == 0);
            CHECK(stats.failedReloads == 0);
            CHECK(stats.lastError.empty());
            CHECK(said(stats, "extra: new"));
            CHECK(said(stats, "name: no longer kept"));
            std::printf("API-29 [%s] reload of the scenes (values kept): %.2f ms\n", rhi::toString(backend), stats.lastReloadMilliseconds);
            CHECK(p.cellsAlive); // API-42 : the same buffer of the engine (OROSMO_KEEP), with its values
            CHECK(p.cellCount == 8);
            for (int i = 0; i < 2; ++i)
                d.frame();
            CHECK(p.counter == 33);
            for (int i = 0; i < 3; ++i)
                d.frame();
            // The read of the first picture is due at the start of the picture that applies the reload, before it (the old code
            // is still the scene's) ; those of the 2nd and 3rd pictures are dropped by the reload ; the one of `reloaded()` comes.
            CHECK(p.cellReads == 2);
            CHECK(p.cellValue == doctest::Approx(2.5f));
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-31 a reload drops the waits of after (API-35 : and repeat), the onEnd of the sounds (API-39 : and of the animations) ; "
              "reloaded() sets them again")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            for (const bool reload : {false, true})
            {
                CAPTURE(reload);
                Driven29 d(backend);
                d.probe().tone = (d.dir.path / "tone.wav").string();
                // One second : the first picture may count up to `maxFrameDelta` (2 s here) of sound, the steps at most 8.
                tests::writeConstantWav(d.probe().tone, 0.5f, 48000);
                d.probe().arm = (d.dir.path / "arm39.gltf").string(); // API-39 : « bend » played once (1 s) with onEnd
                REQUIRE(orosmo::assets::saveGltf(tests::makeArm39(), d.probe().arm).has_value());
                d.install("test_scenes_v1");
                d.game.addScenes({.fromLibrary = true});
                d.start("level");
                for (int i = 0; i < 3; ++i)
                    d.frame();
                ReloadProbe29 &p = d.probe();
                REQUIRE(p.version == 1);
                CHECK(p.waits == 0);
                CHECK(p.soundEnds == 0);
                CHECK(p.animationEnds == 0);
                int repeats = p.repeats;
                if (reload)
                {
                    d.install("test_scenes_v2");
                    REQUIRE(d.reload());
                    repeats = p.repeats; // API-35 : what ran before the reload
                }
                for (int i = 0; i < 90; ++i) // past the end of the sound, the 0.5 s of the wait and the 1 s of the clip
                    d.frame();
                // Without a reload, the code of v1 runs ; with one, none of it (it could be the code of a library gone).
                if (reload)
                    CHECK(p.repeats == repeats);
                else
                    CHECK(p.repeats >= repeats + 10); // 1.5 s at least, one run every 0.1 s
                CHECK(p.waits == (reload ? 0 : 1));
                CHECK(p.soundEnds == (reload ? 0 : 1));
                CHECK(p.animationEnds == (reload ? 0 : 1));
                CHECK(p.rearmed == (reload ? 1 : 0));
                CHECK(p.reloaded == (reload ? 1 : 0));
                CHECK(d.game.error().empty());
            }
        }
    }

    TEST_CASE("API-38 a Timer kept outside the game library outlives a reload : done, stop() does nothing ; without a reload it runs")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            for (const bool reload : {false, true})
            {
                CAPTURE(reload);
                Driven29 d(backend);
                d.install("test_scenes_v1");
                d.game.addScenes({.fromLibrary = true});
                d.start("level");
                for (int i = 0; i < 3; ++i)
                    d.frame();
                ReloadProbe29 &p = d.probe();
                REQUIRE(p.version == 1);
                CHECK_FALSE(p.afterTimer.done());
                CHECK_FALSE(p.repeatTimer.done());
                CHECK_FALSE(p.everyTimer.done());
                if (reload)
                {
                    d.install("test_scenes_v2");
                    REQUIRE(d.reload());
                    d.frame(); // taken at the next picture
                    REQUIRE(p.version == 2);
                    // The code of v1 is dropped with its waits and threads : the timers kept are over, not stopped.
                    for (const Timer *timer : {&p.afterTimer, &p.repeatTimer, &p.everyTimer})
                    {
                        CHECK(timer->done());
                        CHECK_FALSE(timer->stopped());
                        timer->stop(); // nothing to stop : no effect, no crash
                        CHECK_FALSE(timer->stopped());
                    }
                }
                for (int i = 0; i < 40; ++i) // past the 0.5 s of `after`
                    d.frame();
                CHECK(p.afterTimer.done());
                CHECK(p.waits == (reload ? 0 : 1));
                CHECK(p.repeatTimer.done() == reload);
                CHECK(p.everyTimer.done() == reload);
                if (!reload)
                {
                    const int repeats = p.repeats;
                    p.repeatTimer.stop(); // stopped from the executable : the code of the library runs no more
                    p.everyTimer.stop();
                    for (int i = 0; i < 20; ++i)
                        d.frame();
                    CHECK(p.repeats == repeats);
                    CHECK(p.repeatTimer.done());
                }
                CHECK(d.game.error().empty());
            }
        }
    }

    TEST_CASE("API-37 a reload cancels the works of background (the running one waited for) ; reloaded() asks again")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            for (const bool reload : {false, true})
            {
                CAPTURE(reload);
                Driven29 d(backend);
                d.install("test_scenes_v1");
                d.game.addScenes({.fromLibrary = true});
                // Avec rechargement, le travail de `start` dure jusqu'à son annulation (10 s au plus) : une machine chargée
                // (copie de la bibliothèque, `dlopen`) ne doit pas le voir finir avant le rechargement.
                d.probe().backgroundWorkMs = reload ? 10000 : 300;
                d.start("level");
                d.frame();
                ReloadProbe29 &p = d.probe();
                REQUIRE(p.version == 1);
                CHECK(p.backgroundThens == 0); // le travail de `start` tourne
                if (reload)
                {
                    d.install("test_scenes_v2");
                    REQUIRE(d.reload()); // pris à l'image suivante
                }
                for (int i = 0; i < 100 && (reload ? p.backgroundRearmed == 0 : p.backgroundThens == 0); ++i)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    d.frame();
                }
                for (int i = 0; i < 40; ++i) // 0,4 s de plus : sans rechargement, rien de plus ne vient
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    d.frame();
                }
                // Sans rechargement, le `then` de v1 ; avec, aucun code de v1, celui de `reloaded()` (v2).
                CHECK(p.backgroundThens == (reload ? 0 : 1));
                CHECK(p.backgroundVersion == (reload ? 0 : 1));
                CHECK(p.backgroundRearmed == (reload ? 2 : 0));
                CHECK(d.game.loadStats().backgroundCancelled == (reload ? 1 : 0));
                CHECK(d.game.error().empty());
            }
        }
    }

    TEST_CASE("A169 a reload of the scenes keeps or restarts its own monitor, and leaves the one of an addon running")
    {
        for (const ReloadScene mode : {ReloadScene::KeepState, ReloadScene::Restart})
            for (const rhi::Backend backend : tests::backendsToRun())
            {
                CAPTURE(rhi::toString(backend));
                const WithAddon addon;
                AddonMonitor::starts = AddonMonitor::ticks = AddonMonitor::thens = 0;
                AddonMonitor::finish = false;
                Driven29 d(backend);
                d.install("test_scenes_v1");
                d.game.addScenes({.fromLibrary = true}).setReloadScene(mode);
                d.start("level");
                for (int i = 0; i < 3; ++i)
                    d.frame();
                d.install("test_scenes_v2");
                REQUIRE(d.reload());
                d.frame();
                CHECK(d.probe().monitorVersion == 2);
                CHECK(d.probe().monitorStarts == (mode == ReloadScene::KeepState ? 1 : 2));
                CHECK(AddonMonitor::starts == 1);
                CHECK(AddonMonitor::ticks == 4);
                CHECK(AddonMonitor::thens == 0); // still running after the reload
                AddonMonitor::finish = true;
                for (int i = 0; i < 400 && AddonMonitor::thens == 0; ++i)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    d.frame();
                }
                CHECK(AddonMonitor::thens == 7); // its work went on through the reload
                CHECK(d.game.error().empty());
            }
    }

    TEST_CASE("API-29 (b) restart: stop, then start with the new code ; data<T> stays")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven29 d(backend);
            d.install("test_scenes_v1");
            d.game.addScenes({.fromLibrary = true}).setReloadScene(ReloadScene::Restart);
            d.start("level");
            for (int i = 0; i < 3; ++i)
                d.frame();
            ReloadProbe29 &p = d.probe();
            REQUIRE(p.counter == 3);
            d.install("test_scenes_v2");
            REQUIRE(d.reload());
            d.frame();
            CHECK(p.version == 2);
            CHECK(p.stops == 1);
            CHECK(p.starts == 2);   // `start` appelé de nouveau
            CHECK(p.counter == 10); // repartie de zéro
            CHECK(p.reloaded == 0);
            CHECK(p.monitorStarts == 2);
            CHECK(p.monitorTicks == 10);
            CHECK(p.ballExists);
            CHECK(d.game.reloadStats().restarted == 2);
            CHECK(d.game.sceneName() == "level");
            CHECK(d.game.error().empty());
        }
        // Valeurs gardées demandées, mais la nouvelle scène ne nomme rien (v3) : elle repart, avec un message ; le moniteur garde.
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven29 d(backend);
            d.install("test_scenes_v1");
            d.game.addScenes({.fromLibrary = true});
            d.start("level");
            for (int i = 0; i < 3; ++i)
                d.frame();
            d.install("test_scenes_v3");
            REQUIRE(d.reload());
            d.frame();
            ReloadProbe29 &p = d.probe();
            CHECK(p.version == 3);
            CHECK(p.starts == 2);
            CHECK(p.counter == 100);
            CHECK(p.monitorTicks == 103);
            const ReloadStats stats = d.game.reloadStats();
            CHECK(stats.restarted == 1);
            CHECK(stats.kept == 1);
            CHECK(said(stats, "names nothing to keep"));
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-29 (c) no scenes in the library, a file that is not one, a failed build: the old code goes on")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven29 d(backend);
            d.install("test_scenes_v1");
            auto shared = std::make_shared<FakeBuilder::Shared>();
            d.game.addScenes({.fromLibrary = true, .builder = [shared] { return std::make_unique<FakeBuilder>(shared); }});
            d.start("level");
            for (int i = 0; i < 3; ++i)
                d.frame();
            ReloadProbe29 &p = d.probe();
            REQUIRE(p.counter == 3);
            CHECK(shared->watched == HotReload::Manual);

            // Une compilation en erreur (F5) : comptée, message gardé ; la touche n'est pas vue par le jeu.
            d.game.simulateKey(Key::F5, true);
            d.frame();
            d.game.simulateKey(Key::F5, false);
            d.frame();
            CHECK(shared->requests == 1);
            ReloadStats stats = d.game.reloadStats();
            CHECK(stats.builds == 1);
            CHECK(stats.failedBuilds == 1);
            CHECK(stats.lastError.find("error: 'balle'") != std::string::npos);
            CHECK_FALSE(p.sawReloadKey);
            CHECK(p.version == 1);
            CHECK(p.counter == 5);

            // Une bibliothèque de jeu sans OROSMO_SCENES : chargée par le module, refusée pour les scènes.
            d.install("test_game_v1");
            REQUIRE(d.reload());
            d.frame();
            stats = d.game.reloadStats();
            CHECK(stats.failedReloads == 1);
            CHECK(stats.lastError.find("OROSMO_SCENES") != std::string::npos);
            CHECK(p.version == 1);
            CHECK(p.counter == 6);

            // Un fichier qui n'est pas une bibliothèque : le module le refuse.
            {
                std::ofstream garbage(d.library, std::ios::binary | std::ios::trunc);
                garbage << "not a library";
            }
            CHECK_FALSE(d.reload());
            d.frame();
            CHECK(d.game.reloadStats().failedReloads == 2);
            CHECK(p.counter == 7);
            CHECK(p.starts == 1);

            // Corrigé : la version suivante est prise, valeurs gardées.
            d.install("test_scenes_v2");
            REQUIRE(d.reload());
            d.frame();
            CHECK(p.version == 2);
            CHECK(p.counter == 17);
            CHECK(p.starts == 1);
            CHECK(d.game.reloadStats().reloads == 1);

            // Les réglages suivent : automatique, puis rien.
            d.game.setHotReload(HotReload::Auto);
            d.frame();
            CHECK(shared->watched == HotReload::Auto);
            d.game.setHotReload(HotReload::Off);
            d.game.reloadNow();
            d.frame();
            CHECK(shared->requests == 1);
            CHECK(d.game.error().empty());
        }
    }
}
