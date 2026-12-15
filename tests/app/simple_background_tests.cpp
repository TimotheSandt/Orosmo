// API-37 : charger et calculer en arrière-plan depuis `update`.
//   - `inBackground(code)` : ce que `code` demande suit les règles de `desyncStart` (API-32) : rendu tout de suite, lu en
//     arrière-plan, rempli à l'arrivée, réglages rejoués, `ready` / `need` / `loadNow`, son joué à l'arrivée, `--desync-delay`,
//     arrêt en quittant la scène ; un moniteur fait tout de suite (un message) ;
//   - `background(work).then(code)` : `work` sur un fil de la réserve, `code` sur le fil principal une image plus tard au plus
//     tôt, dans l'ordre des appels ; une valeur calculée, un `Loader` (modèle, objet, groupe, texture, son) et la voiture
//     remplacée sans relire le fichier ; `Job::cancel`, scène quittée (le travail en cours est attendu), moniteur qui continue ;
//     erreurs (`onError`, ou le jeu s'arrête) ; réserve bornée ; `--desync-delay`.
// Sans GPU : `Job`, `Loaded` vides, `setBackgroundThreads`. GPU (headless) : OpenGL et Vulkan. Le rechargement à chaud est dans
// simple_reload_tests.cpp (`API-37 a reload cancels the works of background`).
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
using namespace std::chrono_literals;

namespace
{

std::filesystem::path exampleAssets37() { return tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets"; }

struct Files37
{
    static inline std::string model;  // rocher_loin.glb : la « voiture » de départ
    static inline std::string model2; // rocher.glb : la voiture rouge
    static inline std::string texture;
    static inline std::string sound;
};

// Ce que lit chaque travail, d'un `Loader` : tout ce qu'il sait lire.
struct All37
{
    Loaded rock, group, texture, sound;
};

// Ce que le test demande et ce que les scènes ont vu, gardé d'une scène à l'autre (`data<Seen37>()`).
struct Seen37
{
    // Demandé par le test.
    std::string change;
    int askAt = 2;            // l'`update` où la scène demande (inBackground, background)
    bool inStart = false;     // `inBackground` dans `start`
    bool needBox = false;     // `need(box)` juste après
    bool loadNowRock = false; // `loadNow(rock)` juste après
    bool longWork = false;    // un travail long (jusqu'à l'annulation, au plus 5 s)
    bool cancel = false;      // `Job::cancel` à l'`update` suivant
    bool onError = false;     // `onError` posé
    bool throwInWork = false; // le travail lance une exception
    std::string missing;      // `Loader::model` d'un fichier absent
    bool monitorWork = false; // le moniteur lance un travail
    bool monitorInBackground = false;
    // inBackground
    int updates = 0;
    int askedAtPicture = -1;
    bool treeExists = false, treeReady = true, desyncReadyAtAsk = true, rockVisibleAtAsk = true, musicAtAsk = true;
    bool rockReadyAfterLoadNow = false;
    std::size_t membersAtAsk = 99;
    Entity tree{}, rock{}, box{}, startTree{};
    Group decor{};
    std::vector<int> arrivals; // 0 arbre, 1 rocher, 2 caisse, 3 groupe
    int allReadyAt = -1;
    bool treeVisible = true, rockVisible = false;
    std::size_t groupMembers = 0;
    std::size_t musicPlaying = 0;
    bool startTreeReadyAtStart = true;
    int startTreeReadyAt = -1;
    // background
    std::vector<int> values; // les valeurs de `then`, dans l'ordre d'appel de `then`
    std::vector<std::uint64_t> thenPictures;
    std::uint64_t callPicture = 0;
    bool voidThen = false;
    bool workOffMain = true;
    std::thread::id mainThread{};
    Job job{};
    int thens = 0;
    std::string error;
    // la voiture
    Entity car{};
    Entity oldCar{};
    bool replaced = false;
    Position carPlace{0.0};
    std::size_t rockMembers = 0;
    bool boxMade = false;
    bool soundPlayed = false;
    int monitorThens = 0;
};

// Ce que les travaux écrivent sur leur fil (atomiques : lus par le test).
struct Work37
{
    std::atomic<int> running{0};
    std::atomic<int> maxRunning{0};
    std::atomic<bool> sawStop{false};
    std::atomic<bool> ended{false};
    std::atomic<bool> release{false}; // le premier travail attend ce signal
    std::atomic<bool> secondRan{false};
    std::mutex mutex;
    std::set<std::thread::id> threads;
};
Work37 &work37()
{
    static Work37 w;
    return w;
}
void resetWork37()
{
    Work37 &w = work37();
    w.running = 0;
    w.maxRunning = 0;
    w.sawStop = false;
    w.ended = false;
    w.release = false;
    w.secondRan = false;
    const std::lock_guard lock(w.mutex);
    w.threads.clear();
}

struct Menu37 : Scene
{
    // Pour le test : `background` d'ici, sans passer par `update`.
    template <class W> auto run(W work) { return background(std::move(work)); }
    void start() override { plane({.size = {10.0f, 1.0f, 10.0f}}); }
    void update(float) override
    {
        if (Seen37 &seen = data<Seen37>(); !seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

// `inBackground` depuis `update` (ou `start`) : les mêmes demandes que `Level32` (API-32).
struct Later37 : Scene
{
    void start() override
    {
        Seen37 &seen = data<Seen37>();
        sunLight({-0.5f, -0.8f, -0.4f});
        cube({.position = {0.0f, 0.5f, -3.0f}});
        if (seen.inStart)
        {
            inBackground([&]
                         { seen.startTree = model(Files37::model2, {.position = {4.0f, 0.0f, 0.0f}}); }); // un autre fichier que l'arbre
            seen.startTreeReadyAtStart = ready(seen.startTree);
        }
    }
    void update(float) override
    {
        Seen37 &seen = data<Seen37>();
        ++seen.updates;
        if (seen.updates == seen.askAt)
        {
            seen.askedAtPicture = static_cast<int>(app().frameIndex());
            inBackground(
                [&]
                {
                    seen.tree = model(Files37::model, {.position = {-2.0f, 0.0f, 0.0f}}).setName("tree");
                    seen.tree.setVisible(false); // gardé, fait à l'arrivée
                    seen.rock = object("props/rocher", {.position = {2.0f, 0.0f, 0.0f}});
                    seen.box = cube({.position = {0.0f, 0.5f, 2.0f}, .texture = Files37::texture});
                    seen.decor = loadGroup("rochers");
                    seen.musicAtAsk = static_cast<bool>(playMusic(Files37::sound));
                    if (seen.needBox) // dans le bloc, comme dans `desyncStart` : avant que le fil prenne le premier
                        (void)need(seen.box);
                });
            seen.treeExists = seen.tree.exists();
            seen.treeReady = ready(seen.tree);
            seen.desyncReadyAtAsk = desyncReady();
            seen.rockVisibleAtAsk = seen.rock.visible();
            seen.membersAtAsk = seen.decor.members().size();
            if (seen.loadNowRock)
            {
                loadNow(seen.rock);
                seen.rockReadyAfterLoadNow = ready(seen.rock) && seen.rock.visible();
            }
        }
        if (seen.startTreeReadyAt < 0 && !seen.startTree.isNull() && ready(seen.startTree))
            seen.startTreeReadyAt = seen.updates;
        if (seen.updates >= seen.askAt)
        {
            const bool now[] = {ready(seen.tree), ready(seen.rock), ready(seen.box), ready(seen.decor)};
            for (int i = 0; i < 4; ++i)
                if (now[i] && std::ranges::find(seen.arrivals, i) == seen.arrivals.end())
                    seen.arrivals.push_back(i);
            if (seen.allReadyAt < 0 && desyncReady())
            {
                seen.allReadyAt = seen.updates;
                seen.treeVisible = seen.tree.visible();
                seen.rockVisible = seen.rock.visible();
                seen.groupMembers = seen.decor.members().size();
                seen.musicPlaying = playingSounds(Mix::Music).size();
            }
        }
        if (!seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

// `background(...).then(...)` : des valeurs, un travail qui ne rend rien, l'annulation, les erreurs.
struct Calc37 : Scene
{
    void start() override { sunLight({-0.5f, -0.8f, -0.4f}); }
    void update(float) override
    {
        Seen37 &seen = data<Seen37>();
        ++seen.updates;
        if (seen.updates == seen.askAt)
        {
            seen.callPicture = app().frameIndex();
            seen.mainThread = std::this_thread::get_id();
            if (!seen.missing.empty())
            {
                auto asked =
                    background([file = seen.missing](Loader &load) { return load.model(file); }).then([&seen](Loaded) { ++seen.thens; });
                if (seen.onError)
                    asked.onError([&seen](const std::string &message) { seen.error = message; });
                seen.job = asked;
            }
            else if (seen.throwInWork)
            {
                seen.job = background([]() -> int { throw std::runtime_error("boom api37"); })
                               .then([&seen](int) { ++seen.thens; })
                               .onError([&seen](const std::string &message) { seen.error = message; });
            }
            else if (seen.longWork)
            {
                // Long : il tourne jusqu'à l'annulation (au plus 5 s).
                seen.job = background(
                               [](Loader &load)
                               {
                                   for (int i = 0; i < 500 && !load.stopRequested(); ++i)
                                       std::this_thread::sleep_for(10ms);
                                   work37().sawStop = load.stopRequested();
                                   work37().ended = true;
                                   return 1;
                               })
                               .then([&seen](int) { ++seen.thens; });
            }
            else
            {
                // Quatre valeurs : la dernière finit la première.
                for (int i = 0; i < 4; ++i)
                    background(
                        [i, &seen]
                        {
                            std::this_thread::sleep_for(std::chrono::milliseconds((4 - i) * 15));
                            if (std::this_thread::get_id() == seen.mainThread)
                                seen.workOffMain = false;
                            return i * 10;
                        })
                        .then(
                            [this, &seen](int value)
                            {
                                seen.values.push_back(value);
                                seen.thenPictures.push_back(app().frameIndex());
                            });
                background([] {}).then([&seen] { seen.voidThen = true; });
            }
        }
        if (seen.cancel && seen.updates == seen.askAt + 1)
            seen.job.cancel();
        if (!seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

// La voiture remplacée par celle que le travail vient de lire ; puis tout ce qu'un `Loader` sait lire.
struct Garage37 : Scene
{
    void start() override
    {
        sunLight({-0.5f, -0.8f, -0.4f});
        data<Seen37>().car = model(Files37::model, {.position = {1.0f, 0.0f, 2.0f}});
    }
    void update(float) override
    {
        Seen37 &seen = data<Seen37>();
        ++seen.updates;
        if (seen.updates == seen.askAt)
            background([](Loader &load) { return load.model(Files37::model2); })
                .then(
                    [this, &seen](Loaded voiture)
                    {
                        Entity nouvelle = object(voiture); // fait ici, sans relire le fichier
                        nouvelle.setPosition(seen.car.position());
                        seen.oldCar = seen.car;
                        destroy(seen.car);
                        seen.car = nouvelle;
                        seen.replaced = true;
                        seen.carPlace = nouvelle.position();
                    });
        if (seen.updates == seen.askAt + 1)
            background(
                [](Loader &load)
                {
                    return All37{load.object("props/rocher"), load.group("rochers"), load.texture(Files37::texture),
                                 load.sound(Files37::sound)};
                })
                .then(
                    [this, &seen](All37 all)
                    {
                        seen.rock = object(all.rock, {.position = {-2.0f, 0.0f, 0.0f}});
                        seen.decor = loadGroup(all.group);
                        seen.rockMembers = seen.decor.members().size();
                        use(all.texture);
                        seen.box = cube({.position = {0.0f, 0.5f, 2.0f}, .texture = all.texture.name()});
                        seen.boxMade = seen.box.exists();
                        use(all.sound);
                        seen.soundPlayed = static_cast<bool>(playSound(all.sound.name()));
                        ++seen.thens;
                    });
        if (!seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

// Un moniteur : son travail continue d'une scène à l'autre ; `inBackground` y fait tout de suite.
struct Watch37 : Monitor
{
    void update(float) override
    {
        Seen37 &seen = data<Seen37>();
        if (std::exchange(seen.monitorWork, false))
            background(
                []
                {
                    std::this_thread::sleep_for(50ms);
                    return 7;
                })
                .then([&seen](int value) { seen.monitorThens += value; });
        if (std::exchange(seen.monitorInBackground, false))
            inBackground([this, &seen] { seen.tree = model(Files37::model); });
    }
};

app::ApplicationSettings settings37(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-37 test";
    s.width = 96;
    s.height = 64;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    return s;
}

struct Driven37
{
    tests::TempDir directory{"api37"};
    orosmo::core::ManualClock clock;
    std::vector<std::string> args;
    std::vector<char *> argv;
    std::unique_ptr<Game> game;
    std::unique_ptr<app::Application> application;

    // `options` : les options de lancement (`--desync-delay 3`). Les tests sont compilés avec NDEBUG : `GameBuild::Debug` donné.
    explicit Driven37(rhi::Backend backend, std::vector<std::string> options = {}, bool monitor = false)
    {
        resetWork37();
        args.emplace_back("api37");
        for (std::string &option : options)
            args.push_back(std::move(option));
        for (std::string &arg : args)
            argv.push_back(arg.data());
        argv.push_back(nullptr);
        game = std::make_unique<Game>(settings37(backend, &clock), static_cast<int>(args.size()), argv.data(), GameBuild::Debug);
        Files37::model = (exampleAssets37() / "props" / "rocher_loin.glb").string();
        Files37::model2 = (exampleAssets37() / "props" / "rocher.glb").string();
        Files37::texture = (exampleAssets37() / "props" / "pierre.png").string();
        Files37::sound = (directory.path / "tone.wav").string();
        tests::writeConstantWav(Files37::sound, 0.5f);
        game->setAssetDirectory(exampleAssets37()).setAssetFiles(AssetFiles::Sources);
        game->enableShadows();
        game->setDebugTools(true);
        game->setPrepareBudget(0.0f); // un pas par image : la lecture dure plusieurs images
        game->addScene<Menu37>("menu").addScene<Later37>("later").addScene<Calc37>("calc").addScene<Garage37>("garage");
        if (monitor)
            game->addMonitor<Watch37>();
    }
    ~Driven37() { game->detach(); }
    Driven37(const Driven37 &) = delete;
    Driven37 &operator=(const Driven37 &) = delete;

    Seen37 &seen() { return game->data<Seen37>(); }
    void start(const std::string &scene)
    {
        auto created = app::Application::create(game->settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game->attach(*application, scene);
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
    void frames(int n)
    {
        for (int i = 0; i < n; ++i)
            frame();
    }
    // Des images (et un peu de temps réel : les travaux tournent sur leurs fils) jusqu'à `done`, au plus `limit`.
    template <class F> bool until(F done, int limit = 2000)
    {
        for (int i = 0; i < limit && !done() && game->error().empty(); ++i)
        {
            std::this_thread::sleep_for(1ms);
            frame();
        }
        return done();
    }
    std::size_t models() const { return application->resources().animatedModels.size(); }
};

std::size_t said37(std::string_view text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}

struct Said37
{
    std::string text;
    std::size_t before = said37(text);
    std::size_t now() const { return said37(text) - before; }
};

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-37 an empty Job is done, an empty Loaded is not ok ; setBackgroundThreads is bounded")
    {
        const Job none;
        CHECK(none.done());
        CHECK_FALSE(none.cancelled());
        none.cancel(); // sans effet
        CHECK(none.done());
        const Loaded nothing;
        CHECK_FALSE(nothing.ok());
        CHECK_FALSE(static_cast<bool>(nothing));
        CHECK_FALSE(nothing.error().empty());
        CHECK(nothing.name().empty());
        Game game("api-37");
        CHECK(game.backgroundThreads() == 2);
        CHECK(game.setBackgroundThreads(0).backgroundThreads() == 1);
        CHECK(game.setBackgroundThreads(1000).backgroundThreads() == 64);
        CHECK(game.setBackgroundThreads(3).backgroundThreads() == 3);
        const LoadStats stats{};
        CHECK(stats.backgroundStarted + stats.backgroundDone + stats.backgroundCancelled + stats.backgroundFailed == 0);
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-37 inBackground from update: given at once, filled on arrival in the order of the calls, nothing read here")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven37 d(backend);
            d.start("later");
            d.frame();
            const LoadStats before = d.game->loadStats();
            d.frames(2); // l'`update` 2 demande
            Seen37 &seen = d.seen();
            CHECK(seen.treeExists); // rendus tout de suite, invisibles, le groupe vide, la musique pas encore
            CHECK_FALSE(seen.treeReady);
            CHECK_FALSE(seen.desyncReadyAtAsk);
            CHECK_FALSE(seen.rockVisibleAtAsk);
            CHECK(seen.membersAtAsk == 0);
            CHECK_FALSE(seen.musicAtAsk);
            REQUIRE(d.until([&] { return seen.allReadyAt > 0; }));
            CHECK(seen.allReadyAt > seen.askAt); // la scène a joué pendant ce temps
            CHECK(seen.arrivals == std::vector<int>{0, 1, 2, 3});
            const LoadStats after = d.game->loadStats();
            CHECK(after.fromFiles == before.fromFiles); // rien lu sur le fil principal
            CHECK_FALSE(seen.treeVisible);              // caché avant l'arrivée : il le reste
            CHECK(seen.rockVisible);
            CHECK(seen.groupMembers == 4);
            CHECK(after.arrivedLate - before.arrivedLate == 5); // la musique aussi : `desyncReady` l'attend
            CHECK(seen.musicPlaying == 1);                      // jouée à son arrivée
            CHECK(d.game->error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-37 inBackground: in start, need, loadNow ; a monitor makes it at once")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven37 d(backend);
                d.seen().inStart = true;
                d.seen().needBox = true;
                d.start("later");
                CHECK_FALSE(d.seen().startTreeReadyAtStart);
                REQUIRE(d.until([&] { return d.seen().allReadyAt > 0 && d.seen().startTreeReadyAt > 0; }));
                REQUIRE_FALSE(d.seen().arrivals.empty());
                CHECK(d.seen().arrivals.front() == 2); // la caisse, troisième demandée, arrive la première
                CHECK(d.game->error().empty());
            }
            {
                Driven37 d(backend);
                d.seen().loadNowRock = true;
                d.start("later");
                const Said37 forced{"loaded by force at picture"};
                d.frames(3);
                CHECK(d.seen().rockReadyAfterLoadNow); // dans le même appel
                CHECK(d.game->loadStats().loadedNow == 1);
                CHECK(forced.now() == 1);
                REQUIRE(d.until([&] { return d.seen().allReadyAt > 0; }));
                CHECK(d.seen().groupMembers == 4);
                CHECK(d.game->error().empty());
            }
            {
                const Said37 said{"inBackground: a monitor makes what it asks at once"};
                Driven37 d(backend, {}, true);
                d.start("menu");
                d.frame();
                const std::uint64_t files = d.game->loadStats().fromFiles;
                d.seen().monitorInBackground = true;
                d.frame();
                CHECK(d.game->loadStats().fromFiles == files + 1); // lu là, tout de suite
                CHECK(d.seen().tree.exists());
                CHECK(said.now() == 1);
                CHECK(d.game->error().empty());
            }
        }
    }

    TEST_CASE("API-37 inBackground: --desync-delay counts from the call ; leaving the scene stops it")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven37 d(backend, {"--desync-delay", "3"});
                d.seen().askAt = 60; // une seconde après le début de la scène
                d.start("later");
                d.frames(60 + 170); // 2,83 s après l'appel
                CHECK(d.seen().arrivals.empty());
                d.frames(20); // 3,17 s
                CHECK(d.seen().arrivals.size() == 4);
                CHECK(d.game->error().empty());
            }
            {
                Driven37 d(backend, {"--desync-delay", "never"});
                d.start("menu");
                d.frame();
                const std::size_t models = d.models();
                const LoadStats before = d.game->loadStats();
                d.seen().change = "later";
                d.frames(30); // demandé, lu et fait, pas arrivé
                REQUIRE(d.game->sceneName() == "later");
                REQUIRE(d.seen().treeExists);
                d.seen().change = "menu";
                d.frames(30);
                REQUIRE(d.game->sceneName() == "menu");
                CHECK(d.game->loadStats().arrivedLate == before.arrivedLate);
                CHECK(d.seen().arrivals.empty());
                CHECK(d.models() == models); // ce que la lecture avait fait est libéré
                CHECK(d.game->error().empty());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
        }
    }

    TEST_CASE("API-37 background: values computed on threads, then on the main thread a picture later, in the order of the calls")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven37 d(backend);
            d.start("calc");
            d.frames(2); // l'`update` 2 demande
            Seen37 &seen = d.seen();
            CHECK(seen.values.empty());         // pas dans l'image de l'appel
            std::this_thread::sleep_for(200ms); // tous finis, le dernier d'abord
            d.frame();
            CHECK(seen.values == std::vector<int>{0, 10, 20, 30}); // dans l'ordre des appels
            REQUIRE(seen.thenPictures.size() == 4);
            for (const std::uint64_t picture : seen.thenPictures)
                CHECK(picture > seen.callPicture);
            CHECK(seen.voidThen);
            CHECK(seen.workOffMain);
            const LoadStats stats = d.game->loadStats();
            CHECK(stats.backgroundStarted == 5);
            CHECK(stats.backgroundDone == 5);
            CHECK(stats.backgroundCancelled == 0);
            CHECK(d.game->error().empty());
        }
    }

    TEST_CASE("API-37 background with a Loader: the car replaced without reading its file again ; object, group, texture, sound")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven37 d(backend);
            d.start("garage");
            d.frame();
            Seen37 &seen = d.seen();
            const std::size_t models = d.models();
            const std::uint64_t files = d.game->loadStats().fromFiles;
            REQUIRE(d.until([&] { return seen.replaced && seen.thens == 1; }));
            CHECK(d.game->loadStats().fromFiles == files); // rien relu sur le fil principal
            CHECK_FALSE(seen.oldCar.exists());
            CHECK(seen.car.exists());
            CHECK(seen.carPlace.x == doctest::Approx(1.0));
            CHECK(seen.carPlace.z == doctest::Approx(2.0));
            CHECK(seen.rock.exists());
            CHECK(seen.rockMembers == 4);
            CHECK(seen.boxMade);
            CHECK(seen.soundPlayed);
            d.frame();
            // L'ancienne voiture libérée, la nouvelle faite ; le rocher et les rochers du groupe en plus.
            CHECK(d.models() > models);
            CHECK(d.game->error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-37 background: cancel, leaving the scene (the running work waited for), a monitor's goes on")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven37 d(backend);
                d.seen().longWork = true;
                d.seen().cancel = true;
                d.start("calc");
                d.frames(2);
                CHECK_FALSE(d.seen().job.done());
                d.frame(); // `cancel`
                CHECK(d.seen().job.cancelled());
                CHECK(d.seen().job.done());
                REQUIRE(d.until([] { return work37().ended.load(); }));
                d.frames(5);
                CHECK(work37().sawStop);
                CHECK(d.seen().thens == 0);
                CHECK(d.game->loadStats().backgroundCancelled == 1);
                CHECK(d.game->error().empty());
            }
            {
                Driven37 d(backend, {}, true);
                d.seen().longWork = true; // jamais annulé par la scène : elle est quittée
                d.seen().askAt = 1;
                d.start("calc");
                d.frame();
                d.seen().monitorWork = true;
                d.seen().change = "menu";
                d.frames(2);
                REQUIRE(d.game->sceneName() == "menu");
                CHECK(work37().ended); // attendu avant que la scène s'en aille
                CHECK(work37().sawStop);
                REQUIRE(d.until([&] { return d.seen().monitorThens == 7; }));
                d.frames(5);
                CHECK(d.seen().thens == 0);
                CHECK(d.seen().job.done());
                CHECK(d.game->error().empty());
            }
        }
    }

    TEST_CASE("API-37 background: a work not started yet is cancelled before it runs ; the threads are bounded")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven37 d(backend);
                d.game->setBackgroundThreads(1);
                d.start("menu");
                d.frame();
                Menu37 &s = static_cast<Menu37 &>(*d.game->scene());
                int thens = 0;
                Job first = s.run(
                                 []
                                 {
                                     while (!work37().release.load())
                                         std::this_thread::sleep_for(1ms);
                                 })
                                .then([&thens] { ++thens; });
                Job second = s.run([] { work37().secondRan = true; }).then([&thens] { thens += 10; });
                second.cancel();
                work37().release = true;
                REQUIRE(d.until([&] { return thens == 1; }));
                d.frames(3);
                CHECK_FALSE(work37().secondRan);
                CHECK(thens == 1);
                CHECK(second.done());
                CHECK(first.done());
                CHECK(d.game->error().empty());
            }
            {
                Driven37 d(backend);
                d.game->setBackgroundThreads(2);
                d.start("menu");
                d.frame();
                Menu37 &s = static_cast<Menu37 &>(*d.game->scene());
                int thens = 0;
                for (int i = 0; i < 6; ++i)
                    s.run(
                         []
                         {
                             Work37 &w = work37();
                             const int now = ++w.running;
                             int seen = w.maxRunning.load();
                             while (now > seen && !w.maxRunning.compare_exchange_weak(seen, now))
                             {
                             }
                             {
                                 const std::lock_guard lock(w.mutex);
                                 w.threads.insert(std::this_thread::get_id());
                             }
                             std::this_thread::sleep_for(30ms);
                             --w.running;
                         })
                        .then([&thens] { ++thens; });
                REQUIRE(d.until([&] { return thens == 6; }));
                CHECK(work37().maxRunning.load() >= 1); // six demandés, deux fils au plus
                CHECK(work37().maxRunning.load() <= 2);
                CHECK(work37().threads.size() <= 2);
                CHECK(d.game->error().empty());
            }
        }
    }

    TEST_CASE("API-37 background errors: onError, or the game stops ; an exception of the work ; --desync-delay")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven37 d(backend);
                d.seen().missing = "no_such_car_api37.glb";
                d.seen().onError = true;
                d.start("calc");
                REQUIRE(d.until([&] { return !d.seen().error.empty(); }));
                CHECK(d.seen().error.find("no_such_car_api37.glb") != std::string::npos);
                CHECK(d.seen().thens == 0);
                CHECK(d.game->loadStats().backgroundFailed == 1);
                CHECK(d.game->error().empty()); // le jeu continue
            }
            {
                Driven37 d(backend);
                d.seen().missing = "no_such_car_api37.glb";
                d.start("calc");
                d.until([&] { return !d.game->error().empty(); });
                CHECK(d.game->error().find("no_such_car_api37.glb") != std::string::npos); // sans `onError` : arrêté
                CHECK(d.seen().thens == 0);
            }
            {
                Driven37 d(backend);
                d.seen().throwInWork = true;
                d.start("calc");
                REQUIRE(d.until([&] { return !d.seen().error.empty(); }));
                CHECK(d.seen().error.find("boom api37") != std::string::npos);
                CHECK(d.seen().thens == 0);
                CHECK(d.game->error().empty());
            }
            {
                Driven37 d(backend, {"--desync-delay", "2"});
                d.start("calc");
                d.frames(2);
                std::this_thread::sleep_for(200ms); // finis
                d.frames(110);                      // 1,83 s après l'appel
                CHECK(d.seen().values.empty());
                d.frames(15); // 2,08 s
                CHECK(d.seen().values == std::vector<int>{0, 10, 20, 30});
                CHECK(d.game->error().empty());
            }
        }
    }
}
