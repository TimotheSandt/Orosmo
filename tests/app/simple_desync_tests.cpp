// API-32 : `desyncStart` (`WhileLoading::DesyncStart`) : la scène démarre tout de suite, sa préparation continue pendant qu'elle
// tourne, ce qu'elle a demandé et qui n'était pas prêt arrive ensuite sans lecture sur le fil principal (`LoadStats::fromFiles`
// inchangé, `arrivedLate`). Cas : réglages demandés avant l'arrivée (faits à l'arrivée, dans l'ordre), son pas encore lu (ignoré,
// compté), scène quittée avant la fin (rien n'arrive ensuite), scène sans rien à préparer ou déjà prête (= `changeScene`), fichier
// manquant (message, le reste lu sur le fil principal, le jeu s'arrête comme `model`). Sans GPU : le réglage du `Game`. GPU
// (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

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

std::filesystem::path exampleAssets32() { return tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets"; }

struct Files32
{
    static inline std::string model;
    static inline std::string texture;
    static inline std::string sound;
};

// What the scenes saw, kept across the changes.
struct Seen32
{
    std::string change; // the current scene asks for it at its next update
    bool desync = false; // with `desyncStart`
    int levelStarts = 0;
    int levelUpdates = 0;
    int levelFixed = 0;
    int levelStops = 0;
    int updatesBeforeReady = 0; // `update` while the preparation was still going
    int fixedBeforeReady = 0;
    bool preparingAtStart = false;
    bool treeVisibleAtStart = true;
    bool rockVisibleAtStart = true;
    std::size_t groupMembersAtStart = 99;
    bool soundAtStart = true; // `playSound("tone")` gave a sound
    std::vector<std::string> readyNotices;
    Entity tree{};
    Entity rock{};
    Entity box{};
    Group decor{};
    // Read once everything has arrived.
    bool treeVisible = true;
    bool rockVisible = false;
    bool boxVisible = false;
    Position treePosition{0.0};
    std::size_t groupMembers = 0;
    std::string groupName;
};

struct Base32 : Scene
{
    using Scene::sceneProgress;
    void ask()
    {
        Seen32 &seen = data<Seen32>();
        if (seen.change.empty())
            return;
        if (std::exchange(seen.desync, false))
            desyncStart(std::exchange(seen.change, {}));
        else
            changeScene(std::exchange(seen.change, {}));
    }
};

struct Menu32 : Base32
{
    void start() override { plane({.size = {10.0f, 1.0f, 10.0f}}); }
    void update(float) override { ask(); }
};

struct Plain32 : Base32
{
    void update(float) override { ask(); }
};

// What it uses is listed ; `start` asks for all of it at once.
struct Level32 : Base32
{
    static void preload(Preload &p)
    {
        p.model(Files32::model);
        p.object("props/rocher");
        p.group("rochers");
        p.texture(Files32::texture);
    }
    static void sounds(Sounds &s) { s.add("tone", Files32::sound); }
    void start() override
    {
        Seen32 &seen = data<Seen32>();
        ++seen.levelStarts;
        seen.preparingAtStart = sceneProgress(sceneName()).state == PrepareState::Preparing;
        seen.tree = model(Files32::model, {.position = {-2.0f, 0.0f, 0.0f}}).setName("tree");
        seen.tree.setVisible(false); // kept, made when it arrives
        seen.rock = object("props/rocher", {.position = {2.0f, 0.0f, 0.0f}});
        seen.decor = loadGroup("rochers");
        seen.box = cube({.position = {0.0f, 0.5f, 2.0f}, .texture = Files32::texture});
        seen.treeVisibleAtStart = seen.tree.visible();
        seen.rockVisibleAtStart = seen.rock.visible();
        seen.groupMembersAtStart = seen.decor.members().size();
        seen.soundAtStart = static_cast<bool>(playSound("tone"));
        sunLight({-0.5f, -0.8f, -0.4f});
    }
    void update(float) override
    {
        Seen32 &seen = data<Seen32>();
        ++seen.levelUpdates;
        if (sceneProgress(sceneName()).state == PrepareState::Preparing)
        {
            if (seen.updatesBeforeReady++ == 0)
                seen.tree.setPosition({-3.0f, 0.0f, 0.0f}); // moved before its mesh is there : the place stays
        }
        ask();
    }
    void fixedUpdate(float) override
    {
        Seen32 &seen = data<Seen32>();
        ++seen.levelFixed;
        if (sceneProgress(sceneName()).state == PrepareState::Preparing)
            ++seen.fixedBeforeReady;
    }
    void onSceneReady(std::string_view scene) override
    {
        Seen32 &seen = data<Seen32>();
        seen.readyNotices.emplace_back(scene);
        seen.treeVisible = seen.tree.visible();
        seen.rockVisible = seen.rock.visible();
        seen.boxVisible = seen.box.visible();
        seen.treePosition = seen.tree.position();
        seen.groupMembers = seen.decor.members().size();
        seen.groupName = seen.decor.name();
    }
    void stop() override { ++data<Seen32>().levelStops; }
};

// The model that exists is listed first : the missing one is asked while the first is still being made.
struct Broken32 : Base32
{
    static void preload(Preload &p)
    {
        p.model(Files32::model);
        p.model("no_such_model_api32.glb");
    }
    void start() override
    {
        model(Files32::model);
        model("no_such_model_api32.glb");
    }
    void update(float) override { ask(); }
};

app::ApplicationSettings settings32(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-32 test";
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

struct Driven32
{
    tests::TempDir directory{"api32"};
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven32(rhi::Backend backend) : game(settings32(backend, &clock))
    {
        Files32::model = (exampleAssets32() / "props" / "rocher_loin.glb").string();
        Files32::texture = (exampleAssets32() / "props" / "pierre.png").string();
        Files32::sound = (directory.path / "tone.wav").string();
        tests::writeConstantWav(Files32::sound, 0.5f);
        game.setAssetDirectory(exampleAssets32()).setAssetFiles(AssetFiles::Sources);
        game.enableShadows();
        game.setPrepareBudget(0.0f); // one step a picture : the preparation lasts several pictures
        game.addScene<Menu32>("menu").addScene<Plain32>("plain").addScene<Level32>("level").addScene<Broken32>("broken");
    }
    ~Driven32() { game.detach(); }

    Seen32 &seen() { return game.data<Seen32>(); }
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
    // The current scene asks for `scene` (with `desyncStart` when `desync`) ; the change happens at the start of the next picture.
    void change(const std::string &scene, bool desync)
    {
        seen().change = scene;
        seen().desync = desync;
        frame();
        frame();
        REQUIRE(game.sceneName() == scene);
    }
    std::size_t models() const { return application->resources().animatedModels.size(); }
};

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-32 DesyncStart is a choice of the game like the others")
    {
        Game game(Game::simpleSettings("api-32"));
        CHECK((game.whileLoading() == WhileLoading::Stay));
        game.setWhileLoading(WhileLoading::DesyncStart);
        CHECK((game.whileLoading() == WhileLoading::DesyncStart));
        const SceneChange change{.whileLoading = WhileLoading::DesyncStart};
        CHECK((change.whileLoading == WhileLoading::DesyncStart));
        CHECK(LoadStats{}.arrivedLate == 0);
        CHECK(LoadStats{}.soundsSkipped == 0);
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-32 desyncStart: the scene plays before its preparation is over, what it asked arrives without a file read here")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            // Without desync : what the scene has once started, read on the main thread.
            std::size_t plainModels = 0;
            std::size_t plainObjects = 0;
            {
                Driven32 d(backend);
                d.start("menu");
                d.frame();
                d.change("level", false);
                plainModels = d.models();
                plainObjects = d.game.scene()->objectCount();
                CHECK(d.game.error().empty());
            }
            Driven32 d(backend);
            d.start("menu");
            d.frame();
            const LoadStats before = d.game.loadStats();
            d.change("level", true);
            Seen32 &seen = d.seen();
            CHECK(seen.levelStarts == 1);
            CHECK(seen.preparingAtStart); // started before its preparation was over
            CHECK(d.game.loadingTarget().empty()); // no wait
            CHECK((d.game.sceneProgress("level").state == PrepareState::Preparing));
            // Placeholders : there at once, hidden until their mesh arrives ; the group without its objects.
            CHECK(seen.tree.exists());
            CHECK_FALSE(seen.treeVisibleAtStart);
            CHECK_FALSE(seen.rockVisibleAtStart);
            CHECK(seen.groupMembersAtStart == 0);
            CHECK_FALSE(seen.soundAtStart); // still being read : not played
            CHECK(d.game.loadStats().soundsSkipped == before.soundsSkipped + 1);
            CHECK(d.game.scene()->find("tree") == seen.tree);

            float last = 0.0f;
            for (int i = 0; i < 3000 && d.game.sceneProgress("level").state == PrepareState::Preparing; ++i)
            {
                d.frame();
                const float now = d.game.sceneProgress("level").fraction;
                CHECK(now >= last); // readable while the scene plays, only grows
                last = now;
            }
            REQUIRE(d.game.sceneProgress("level").ready());
            d.frame();
            CHECK(seen.updatesBeforeReady > 3); // it played meanwhile
            CHECK(seen.fixedBeforeReady > 3);
            REQUIRE(seen.readyNotices == std::vector<std::string>{"level"});
            const LoadStats after = d.game.loadStats();
            CHECK(after.fromFiles == before.fromFiles); // nothing read on the main thread
            CHECK(after.fromPreparation > before.fromPreparation);
            CHECK(after.arrivedLate - before.arrivedLate == 4); // the model, the object, the group, the textured cube
            // Arrived : visible, except the tree hidden before it arrived ; where it was moved ; the group full.
            CHECK_FALSE(seen.treeVisible);
            CHECK(seen.rockVisible);
            CHECK(seen.boxVisible);
            CHECK(seen.treePosition.x == doctest::Approx(-3.0));
            CHECK(seen.groupMembers == 4);
            CHECK(seen.groupName == "rochers");
            CHECK(d.models() == plainModels); // every model made in advance taken, none made twice
            CHECK(d.game.scene()->objectCount() == plainObjects);
            CHECK(d.game.error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-32 leaving a scene started by desyncStart before its end: its preparation stops, nothing arrives afterwards")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven32 d(backend);
            d.start("menu");
            d.frame();
            const std::size_t models = d.models();
            const LoadStats before = d.game.loadStats();
            d.change("level", true);
            REQUIRE((d.game.sceneProgress("level").state == PrepareState::Preparing));
            d.change("menu", false); // at once : not ready yet
            CHECK(d.seen().levelStops == 1);
            CHECK((d.game.sceneProgress("level").state == PrepareState::None)); // stopped and freed
            const std::uint64_t arrived = d.game.loadStats().arrivedLate;
            for (int i = 0; i < 30; ++i)
                d.frame();
            CHECK(d.game.loadStats().arrivedLate == arrived);
            CHECK(d.game.loadStats().fromFiles == before.fromFiles);
            CHECK(d.seen().readyNotices.empty());
            CHECK(d.game.sceneName() == "menu");
            CHECK(d.models() == models); // what the level and its preparation made is gone
            CHECK(d.game.error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-32 desyncStart to a scene with nothing to prepare, or already ready: the same as changeScene")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven32 d(backend);
            d.start("menu");
            d.frame();
            d.change("plain", true);
            CHECK(d.game.loadStats().preparations == 0);
            CHECK((d.game.sceneProgress("plain").state == PrepareState::None));

            d.game.prepareScene("level");
            for (int i = 0; i < 3000 && d.game.sceneProgress("level").state == PrepareState::Preparing; ++i)
                d.frame();
            REQUIRE(d.game.sceneProgress("level").ready());
            const LoadStats before = d.game.loadStats();
            d.change("level", true);
            const LoadStats after = d.game.loadStats();
            CHECK(after.arrivedLate == before.arrivedLate); // nothing waited for
            CHECK(after.fromFiles == before.fromFiles);
            CHECK(after.soundsSkipped == before.soundsSkipped);
            CHECK(d.seen().soundAtStart);
            CHECK(d.seen().treeVisibleAtStart == false); // hidden by the scene itself, at once
            CHECK(d.seen().rockVisibleAtStart);
            CHECK((d.game.sceneProgress("level").state == PrepareState::None)); // taken at its start
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-32 a file missing while the scene plays: Failed with its name, the rest read here, the game stops as model() would")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven32 d(backend);
            d.start("menu");
            d.frame();
            d.change("broken", true);
            CHECK(d.game.error().empty()); // started : both models wait
            for (int i = 0; i < 3000 && d.game.error().empty(); ++i)
                d.frame();
            const SceneProgress progress = d.game.sceneProgress("broken");
            CHECK((progress.state == PrepareState::Failed));
            CHECK(progress.error.find("no_such_model_api32.glb") != std::string::npos);
            CHECK(d.game.error().find("no_such_model_api32.glb") != std::string::npos);
        }
    }
}
