// API-28 : changer vers une scène pas prête. Trois façons : la scène actuelle continue (`WhileLoading::Stay`, et
// `changeSceneWhenReady`), une scène de chargement (`Game::setLoadingScene`, `SceneChange::loadingScene`), la scène lancée tout
// de suite avec son `loading` (`WhileLoading::StartAnyway`) ; `onSceneReady`, `sceneReady`, `loadingTarget`. Cas : changement
// demandé pendant une attente, cible en erreur, scène de chargement qui demande elle-même un changement, `Monitor` pendant le
// chargement. Sans GPU : réglages du `Game`. GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

std::filesystem::path exampleAssets28() { return tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets"; }

struct Files28
{
    static inline std::string model;
    static inline std::string texture;
};

// What the scenes did, kept across the changes.
struct Seen28
{
    std::string change;   // the current scene asks for it at its next update (or its `loading`)
    SceneChange options{};
    bool whenReady = false; // `changeSceneWhenReady` instead
    int menuUpdates = 0;
    int levelStarts = 0;
    int levelUpdates = 0;
    int levelFixed = 0;
    int levelFixedBeforeStart = 0;
    int levelLoadings = 0;
    int levelStops = 0;
    std::vector<float> levelProgress;
    int loadingStarts = 0;
    int loadingUpdates = 0;
    int loadingStops = 0;
    std::vector<std::string> loadingTargets;
    std::vector<float> loadingFractions;
    std::vector<std::string> readyNotices;   // `onSceneReady` of the current scene
    std::vector<std::string> monitorNotices; // of the monitor
    std::vector<std::string> monitorTargets; // `loadingTarget()` seen by the monitor
    int monitorWithoutScene = 0;             // updates where `currentScene()` was null
};

struct Base28 : Scene
{
    using Scene::changeScene;
    using Scene::changeSceneWhenReady;
    using Scene::loadingTarget;
    using Scene::prepareScene;
    using Scene::sceneProgress;
    using Scene::sceneReady;
    void onSceneReady(std::string_view scene) override { data<Seen28>().readyNotices.emplace_back(scene); }
    // Asks what the test wrote in `Seen28` : from `update` and `loading`.
    void ask()
    {
        Seen28 &seen = data<Seen28>();
        if (seen.change.empty())
            return;
        if (std::exchange(seen.whenReady, false))
            changeSceneWhenReady(std::exchange(seen.change, {}));
        else
            changeScene(std::exchange(seen.change, {}), std::exchange(seen.options, {}));
    }
};

struct Menu28 : Base28
{
    void start() override { plane({.size = {10.0f, 1.0f, 10.0f}}); }
    void update(float) override
    {
        ++data<Seen28>().menuUpdates;
        ask();
    }
};

struct Plain28 : Base28
{
    void update(float) override { ask(); }
};

// Files to prepare : a model, an object of the example, a texture.
struct Level28 : Base28
{
    static void preload(Preload &p)
    {
        p.model(Files28::model);
        p.object("props/rocher");
        p.texture(Files28::texture);
    }
    void start() override
    {
        ++data<Seen28>().levelStarts;
        model(Files28::model);
        object("props/rocher", {.position = {2.0f, 0.0f, 0.0f}});
        cube({.position = {0.0f, 0.5f, 2.0f}, .texture = Files28::texture});
        sunLight({-0.5f, -0.8f, -0.4f});
    }
    void update(float) override
    {
        ++data<Seen28>().levelUpdates;
        ask();
    }
    void fixedUpdate(float) override
    {
        Seen28 &seen = data<Seen28>();
        ++seen.levelFixed;
        if (seen.levelStarts == 0)
            ++seen.levelFixedBeforeStart;
    }
    void loading(const SceneProgress &progress, float dt) override
    {
        Seen28 &seen = data<Seen28>();
        ++seen.levelLoadings;
        seen.levelProgress.push_back(progress.fraction);
        CHECK(dt > 0.0f);
        CHECK(loadingTarget() == "level");
        if (seen.levelLoadings == 1)
            cube({.position = {0.0f, 2.0f, 0.0f}}); // a shape while it waits : it stays after `start`
        ask();
    }
    void stop() override { ++data<Seen28>().levelStops; }
};

struct Broken28 : Base28
{
    static void preload(Preload &p) { p.model("no_such_model_api28.glb"); }
    void start() override { model("no_such_model_api28.glb"); }
};

// The loading scene : an ordinary scene, it reads the progress of the one waited for.
struct Loading28 : Base28
{
    void start() override { ++data<Seen28>().loadingStarts; }
    void update(float) override
    {
        Seen28 &seen = data<Seen28>();
        ++seen.loadingUpdates;
        seen.loadingTargets.push_back(loadingTarget());
        seen.loadingFractions.push_back(sceneProgress(loadingTarget()).fraction);
        ask();
    }
    void stop() override { ++data<Seen28>().loadingStops; }
};

struct Watch28 : Monitor
{
    void update(float) override
    {
        Seen28 &seen = data<Seen28>();
        seen.monitorTargets.push_back(loadingTarget());
        if (currentScene() == nullptr)
            ++seen.monitorWithoutScene;
    }
    void onSceneReady(std::string_view scene) override { data<Seen28>().monitorNotices.emplace_back(scene); }
};

app::ApplicationSettings settings28(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-28 test";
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

struct Driven28
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven28(rhi::Backend backend, bool monitor = false) : game(settings28(backend, &clock))
    {
        Files28::model = (exampleAssets28() / "props" / "rocher_loin.glb").string();
        Files28::texture = (exampleAssets28() / "props" / "pierre.png").string();
        game.setAssetDirectory(exampleAssets28()).setAssetFiles(AssetFiles::Sources);
        game.setPrepareBudget(0.0f); // one step a picture : the waits last several pictures
        game.addScene<Menu28>("menu").addScene<Plain28>("plain").addScene<Level28>("level").addScene<Broken28>("broken");
        game.addScene<Loading28>("loading");
        if (monitor)
            game.addMonitor<Watch28>();
    }
    ~Driven28() { game.detach(); }

    Seen28 &seen() { return game.data<Seen28>(); }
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
    // Pictures until `scene` is the current one and started (at most `limit`) ; how many.
    int until(const std::string &scene, int limit = 600)
    {
        int count = 0;
        while (count < limit && !(game.sceneName() == scene && game.loadingTarget().empty()))
        {
            frame();
            ++count;
        }
        REQUIRE(game.sceneName() == scene);
        return count;
    }
};

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-28 the game's choice while loading : Stay by default, LoadingScene once a loading scene is set")
    {
        Game game(Game::simpleSettings("api-28"));
        CHECK((game.whileLoading() == WhileLoading::Stay));
        CHECK(game.loadingScene().empty());
        game.setLoadingScene("loading");
        CHECK((game.whileLoading() == WhileLoading::LoadingScene));
        CHECK(game.loadingScene() == "loading");
        game.setWhileLoading(WhileLoading::StartAnyway);
        CHECK((game.whileLoading() == WhileLoading::StartAnyway));
        CHECK(game.loadingScene() == "loading"); // kept, for `SceneChange::loadingScene`-less calls that ask for it
        game.setWhileLoading(WhileLoading::Default);
        CHECK((game.whileLoading() == WhileLoading::LoadingScene));
        game.setLoadingScene("");
        CHECK((game.whileLoading() == WhileLoading::Stay));
        CHECK(game.loadingTarget().empty());
        CHECK_FALSE(game.sceneReady("anything"));
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-28 a loading scene is shown while the scene asked is prepared, then the scene starts without reading a file")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven28 d(backend, true);
            d.game.setLoadingScene("loading");
            d.start("menu");
            d.frame();

            // A scene with nothing to prepare : at once, no loading scene.
            d.seen().change = "plain";
            d.frame(); // asked
            d.frame(); // changed
            CHECK(d.game.sceneName() == "plain");
            CHECK(d.seen().loadingStarts == 0);

            d.seen().change = "level";
            d.frame(); // asked
            d.frame(); // the loading scene, the preparation started
            CHECK(d.game.sceneName() == "loading");
            CHECK(d.game.loadingTarget() == "level");
            CHECK((d.game.sceneProgress("level").state == PrepareState::Preparing));
            const LoadStats before = d.game.loadStats();
            const int waited = d.until("level");
            CHECK(waited >= 2);
            Seen28 &seen = d.seen();
            CHECK(seen.loadingStarts == 1);
            CHECK(seen.loadingStops == 1);
            CHECK(seen.levelStarts == 1);
            CHECK(seen.levelLoadings == 0); // not started anyway : `loading` is not called
            REQUIRE_FALSE(seen.loadingTargets.empty());
            for (const std::string &target : seen.loadingTargets)
                CHECK(target == "level");
            for (std::size_t i = 1; i < seen.loadingFractions.size(); ++i)
                CHECK(seen.loadingFractions[i] >= seen.loadingFractions[i - 1]);
            CHECK(seen.loadingFractions.back() < 1.0f);
            CHECK(d.game.loadStats().fromFiles == before.fromFiles); // everything taken from the preparation
            CHECK(d.game.loadStats().fromPreparation > before.fromPreparation);
            // The monitor saw the wait, and the scene being ready.
            CHECK(std::count(seen.monitorTargets.begin(), seen.monitorTargets.end(), "level") >= 2);
            CHECK(std::count(seen.monitorNotices.begin(), seen.monitorNotices.end(), "level") == 1);
            CHECK(std::count(seen.readyNotices.begin(), seen.readyNotices.end(), "level") == 1); // the loading scene's
            CHECK(seen.monitorWithoutScene == 0);
            CHECK(d.game.loadingTarget().empty());
            d.frame();
            CHECK(seen.levelUpdates >= 1);

            // Per call : stay instead (the level is not prepared any more : read at once, as in API-27).
            seen.change = "menu";
            d.frame();
            d.frame();
            REQUIRE(d.game.sceneName() == "menu");
            seen.change = "level";
            seen.options = {.whileLoading = WhileLoading::Stay};
            const std::uint64_t files = d.game.loadStats().fromFiles;
            d.frame();
            d.frame();
            CHECK(d.game.sceneName() == "level");
            CHECK(d.game.loadStats().fromFiles > files);
            CHECK(seen.loadingStarts == 1);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-28 a loading scene given by the call ; a change asked by the loading scene ; a target that fails")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven28 d(backend);
                d.start("menu");
                d.frame();
                d.seen().change = "level";
                d.seen().options = {.loadingScene = "loading"}; // no loading scene for the game : this one
                d.frame();
                d.frame();
                CHECK(d.game.sceneName() == "loading");
                // The loading scene leaves for another : the wait ends, the level goes on being prepared.
                d.seen().change = "plain";
                d.frame();
                d.frame();
                CHECK(d.game.sceneName() == "plain");
                CHECK(d.game.loadingTarget().empty());
                for (int i = 0; i < 600 && !d.game.sceneReady("level"); ++i)
                    d.frame();
                CHECK(d.game.sceneReady("level"));
                CHECK(d.seen().levelStarts == 0);
                // Ready : any change to it is at once, the loading scene is not shown again.
                d.seen().change = "level";
                d.seen().options = {.loadingScene = "loading"};
                d.frame();
                d.frame();
                CHECK(d.game.sceneName() == "level");
                CHECK(d.seen().levelStarts == 1);
                CHECK(d.seen().loadingStarts == 1);
                CHECK(d.game.error().empty());
            }
            {
                // A missing file : the wait ends, the scene starts and reads its files : the game stops, as without preparation.
                Driven28 d(backend);
                d.game.setLoadingScene("loading");
                d.start("menu");
                d.frame();
                d.seen().change = "broken";
                for (int i = 0; i < 600 && d.game.error().empty(); ++i)
                    d.frame();
                CHECK(d.seen().loadingStarts == 1);
                CHECK(d.game.error().find("no_such_model_api28.glb") != std::string::npos);
            }
            {
                // An unknown loading scene stops the game, as an unknown scene does.
                Driven28 d(backend);
                d.start("menu");
                d.frame();
                d.seen().change = "level";
                d.seen().options = {.loadingScene = "nowhere"};
                d.frame();
                d.frame();
                CHECK(d.game.error().find("no loading scene named 'nowhere'") != std::string::npos);
            }
        }
    }

    TEST_CASE("API-28 started anyway : the scene is made at once, `loading` at each picture, `start` when it is ready")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven28 d(backend, true);
            d.start("menu");
            d.frame();
            const std::uint64_t files = d.game.loadStats().fromFiles;
            d.seen().change = "level";
            d.seen().options = {.whileLoading = WhileLoading::StartAnyway};
            d.frame();
            d.frame();
            Seen28 &seen = d.seen();
            CHECK(d.game.sceneName() == "level");
            CHECK(d.game.loadingTarget() == "level");
            CHECK(seen.levelStarts == 0);
            const int waited = d.until("level");
            CHECK(waited >= 2);
            CHECK(seen.levelStarts == 1);
            CHECK(seen.levelLoadings >= 2);
            CHECK(seen.levelFixedBeforeStart == 0); // no physics before `start`
            for (std::size_t i = 1; i < seen.levelProgress.size(); ++i)
                CHECK(seen.levelProgress[i] >= seen.levelProgress[i - 1]);
            CHECK(seen.monitorWithoutScene >= 2); // `currentScene()` : null while it waits
            CHECK(d.game.loadStats().fromFiles == files);
            CHECK(seen.readyNotices.empty()); // the scene itself gets `start`, not `onSceneReady`
            CHECK(std::count(seen.monitorNotices.begin(), seen.monitorNotices.end(), "level") == 1);
            d.frame();
            d.frame();
            CHECK(seen.levelUpdates >= 1);
            CHECK(seen.levelFixed >= 1);
            CHECK(d.game.scene()->objectCount() >= 4); // the cube made while it waited stays
            CHECK(d.game.error().empty());

            // Left while it waits : no `stop` (it never started).
            seen.change = "menu";
            d.frame();
            d.frame();
            CHECK(seen.levelStops == 1);
            seen.change = "level";
            seen.options = {.whileLoading = WhileLoading::StartAnyway};
            d.frame();
            d.frame();
            REQUIRE(d.game.sceneName() == "level");
            REQUIRE(d.game.loadingTarget() == "level");
            seen.change = "menu"; // asked by its `loading`
            d.frame();
            d.frame();
            CHECK(d.game.sceneName() == "menu");
            CHECK(seen.levelStops == 1);
            CHECK(seen.levelStarts == 1);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-28 a scene prepares the next one, plays on, and leaves when it wants : sceneReady, onSceneReady, changeSceneWhenReady")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven28 d(backend);
            d.game.setLoadingScene("loading"); // not used by `changeSceneWhenReady`
            d.start("menu");
            d.frame();
            auto *menu = static_cast<Base28 *>(d.game.scene());
            menu->prepareScene("level");
            CHECK_FALSE(menu->sceneReady("level"));
            for (int i = 0; i < 600 && !menu->sceneReady("level"); ++i)
                d.frame();
            CHECK(menu->sceneReady("level"));
            CHECK(d.seen().readyNotices == std::vector<std::string>{"level"});
            CHECK(d.game.sceneName() == "menu"); // nothing changes until it asks
            d.frame();
            d.seen().change = "level";
            d.seen().whenReady = true;
            d.frame();
            d.frame();
            CHECK(d.game.sceneName() == "level");
            CHECK(d.seen().loadingStarts == 0);

            // Not prepared yet : prepared now, the current scene goes on until it is ready.
            d.seen().change = "menu";
            d.frame();
            d.frame();
            REQUIRE(d.game.sceneName() == "menu");
            const int menuBefore = d.seen().menuUpdates;
            const std::uint64_t files = d.game.loadStats().fromFiles;
            d.seen().change = "level";
            d.seen().whenReady = true;
            d.frame();
            d.frame();
            CHECK(d.game.sceneName() == "menu");
            CHECK(d.game.loadingTarget() == "level");
            d.until("level");
            CHECK(d.seen().menuUpdates - menuBefore >= 3); // played on while it waited
            CHECK(d.seen().loadingStarts == 0);
            CHECK(d.seen().levelStarts == 2);
            CHECK(d.game.loadStats().fromFiles == files);

            // A change asked during the wait replaces it.
            d.seen().change = "menu";
            d.frame();
            d.frame();
            d.seen().change = "level";
            d.seen().whenReady = true;
            d.frame();
            d.frame();
            REQUIRE(d.game.loadingTarget() == "level");
            static_cast<Base28 *>(d.game.scene())->changeScene("plain");
            d.frame();
            CHECK(d.game.sceneName() == "plain");
            CHECK(d.game.loadingTarget().empty());
            CHECK(d.game.error().empty());
        }
    }
}
