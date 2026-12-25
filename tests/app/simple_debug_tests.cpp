// API-25 : voir ce qui se passe dans un jeu `oro::Game` : liste des objets d'une scène (`Scene::objects`, `objectCount`, `find`),
// noms des objets, outils de debug du moteur (F12) dans tout jeu. Sans GPU : les réglages ; GPU (headless) : le reste.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/ui/debug_tools.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

app::ApplicationSettings settings25(rhi::Backend backend, const orosmo::core::IClock *clock, bool ui)
{
    app::ApplicationSettings s;
    s.title = "api-25 test";
    s.width = 320;
    s.height = 240;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = ui;
    s.frames = 1000;
    s.clock = clock;
    return s;
}

// What the scenes of a test do, set by the test.
struct Steps25
{
    std::function<void(Scene &)> start;
    std::function<void(Scene &)> update;
};

struct Probe25 : Scene
{
    void start() override
    {
        if (data<Steps25>().start)
            data<Steps25>().start(*this);
    }
    void update(float) override
    {
        if (data<Steps25>().update)
            data<Steps25>().update(*this);
    }
    // The protected calls, for the test.
    using Scene::ambientLight;
    using Scene::changeScene;
    using Scene::cube;
    using Scene::destroy;
    using Scene::group;
    using Scene::keyPressed;
    using Scene::loadGroup;
    using Scene::model;
    using Scene::object;
    using Scene::plane;
    using Scene::pointLight;
    using Scene::sphere;
    using Scene::sunLight;
};

struct Other25 : Scene
{
    void start() override { cube({.position = {0, 5, 0}}).setName("other"); }
};

// What a monitor sees of the current scene, picture after picture.
struct Seen25
{
    std::size_t count = 0;
    std::string firstName;
    std::string scene;
};
struct Watch25 : Monitor
{
    void start() override { sphere({.position = {0, 9, 0}}).setName("hud ball"); }
    void update(float) override
    {
        Seen25 &seen = data<Seen25>();
        seen = {};
        if (Scene *current = currentScene())
        {
            seen.count = current->objectCount();
            const std::vector<ObjectInfo> list = current->objects();
            seen.firstName = list.empty() ? std::string() : list.front().name;
            seen.scene = sceneName();
        }
    }
};

struct Driven25
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    Driven25(rhi::Backend backend, bool ui) : game(settings25(backend, &clock, ui)) {}
    ~Driven25() { game.detach(); }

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
    void frames(int count)
    {
        for (int i = 0; i < count; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
        }
    }
};

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-25 every kind of object has a name")
    {
        CHECK(std::string(kindName(ObjectKind::Cube)) == "cube");
        CHECK(std::string(kindName(ObjectKind::Sphere)) == "sphere");
        CHECK(std::string(kindName(ObjectKind::Plane)) == "plane");
        CHECK(std::string(kindName(ObjectKind::Model)) == "model");
        CHECK(std::string(kindName(ObjectKind::File)) == "file");
        CHECK(std::string(kindName(ObjectKind::SunLight)) == "sun light");
        CHECK(std::string(kindName(ObjectKind::PointLight)) == "point light");
        CHECK(std::string(kindName(ObjectKind::AmbientLight)) == "ambient light");
    }

    TEST_CASE("API-25 debug tools: on in the debug and dev builds, off in the final build, forced by setDebugTools; the key")
    {
        Game game("api-25");
        // The same choice of build as the files of the assets (sources in debug and dev, compiled in the final build), made in
        // the engine library : the flags of this test do not matter.
        CHECK(game.debugToolsEnabled() == (game.assetFiles() == AssetFiles::Sources));
        game.setDebugTools(true);
        CHECK(game.debugToolsEnabled());
        game.setDebugTools(false);
        CHECK_FALSE(game.debugToolsEnabled());
        CHECK(game.debugToolsKey() == Key::F12);
        game.setDebugToolsKey(Key::F9);
        CHECK(game.debugToolsKey() == Key::F9);
        game.setDebugToolsKey(Key::kCount); // not a key : refused, the key stays
        CHECK(game.debugToolsKey() == Key::F9);
        CHECK(game.debugTools() == nullptr); // not attached
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-25 objects() lists what the scene made: kind, name, place, visibility, group, file; find; destroy")
    {
        tests::TempDir dir("api25");
        std::filesystem::create_directories(dir.path / "props");
        std::ofstream(dir.path / "props" / "crate.object.json", std::ios::binary) << R"({"version":1,"shape":"cube"})";
        std::ofstream(dir.path / "decor.group.json", std::ios::binary)
            << R"({"version":1,"name":"decor","objects":[{"ref":"props/crate.object.json","position":[1,0,0]}]})";
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven25 d(backend, false);
            d.game.setAssetFiles(AssetFiles::Sources).setAssetDirectory(dir.path);
            Entity crate, ball, ground, file, sun, lamp, ambient;
            Group decor, loaded;
            d.game.data<Steps25>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe25 &>(scene);
                crate = s.cube({.position = {1, 2, 3}}).setName("crate");
                ball = s.sphere({.position = {0, 1, 0}}).setVisible(false);
                decor = s.group("garden");
                ground = decor.plane({.size = {10, 1, 10}});
                file = s.object("props/crate", {.position = {4, 0, 0}}).setName("crate");
                loaded = s.loadGroup("decor");
                sun = s.sunLight({-0.5f, -1.0f, -0.3f});
                lamp = s.pointLight({0, 3, 0}).setName("lamp");
                ambient = s.ambientLight(0.2f);
            };
            d.game.addScene<Probe25>("probe").addScene<Other25>("other");
            d.start("probe");
            d.frames(1);
            Scene &scene = *d.game.scene();
            const std::vector<ObjectInfo> list = scene.objects();
            REQUIRE(list.size() == 8);
            CHECK(scene.objectCount() == 8);
            // In the order of creation.
            CHECK(list[0].entity == crate);
            CHECK(list[0].kind == ObjectKind::Cube);
            CHECK(list[0].name == "crate");
            CHECK(list[0].position == Position{1.0, 2.0, 3.0});
            CHECK(list[0].visible);
            CHECK(list[0].group.empty());
            CHECK(list[0].file.empty());
            CHECK(list[1].kind == ObjectKind::Sphere);
            CHECK(list[1].name.empty());
            CHECK_FALSE(list[1].visible);
            CHECK(list[2].kind == ObjectKind::Plane);
            CHECK(list[2].group == "garden");
            CHECK(list[3].entity == file);
            CHECK(list[3].kind == ObjectKind::File);
            CHECK(list[3].file == "props/crate");
            CHECK(list[3].position == Position{4.0, 0.0, 0.0});
            CHECK(list[4].kind == ObjectKind::File); // the object of the group file
            CHECK(list[4].group == "decor");
            CHECK(list[4].file == "props/crate");
            CHECK(list[5].kind == ObjectKind::SunLight);
            CHECK(list[5].visible); // a light is always shown as visible
            CHECK(list[6].kind == ObjectKind::PointLight);
            CHECK(list[6].name == "lamp");
            CHECK(list[6].position == Position{0.0, 3.0, 0.0});
            CHECK(list[7].kind == ObjectKind::AmbientLight);
            // Names : read back, found (the first one of the name), changed, removed.
            CHECK(crate.name() == "crate");
            CHECK(scene.find("crate") == crate);
            CHECK(scene.find("lamp") == lamp);
            CHECK(scene.find("nobody").isNull());
            CHECK(scene.find("").isNull());
            crate.setName("");
            CHECK(scene.find("crate") == file);
            crate.setName("box");
            CHECK(crate.name() == "box");
            // The handles of the list work as any other.
            list[1].entity.setVisible(true);
            CHECK(scene.objects()[1].visible);
            // Destroyed : gone from the list, from find, and its name with it.
            crate.destroy();
            CHECK(scene.objectCount() == 7);
            CHECK(scene.find("box").isNull());
            CHECK(scene.objects().front().entity == ball);
            loaded.destroy();
            CHECK(scene.objectCount() == 6);
            // Only what the scene made : the engine's own entities do not count.
            CHECK(d.application->world().entityCount() >= scene.objectCount());
            // A new scene : its objects only.
            static_cast<Probe25 &>(scene).changeScene("other");
            d.frames(1);
            REQUIRE(d.game.scene() != nullptr);
            CHECK(d.game.sceneName() == "other");
            const std::vector<ObjectInfo> other = d.game.scene()->objects();
            REQUIRE(other.size() == 1);
            CHECK(other[0].name == "other");
            CHECK(other[0].kind == ObjectKind::Cube);
            CHECK(d.game.scene()->find("lamp").isNull());
            CHECK(file.name().empty()); // a handle of the gone scene : nothing
        }
    }

    TEST_CASE("API-25 a monitor reads the objects of the current scene; its own objects are its own")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven25 d(backend, false);
            d.game.data<Steps25>().start = [](Scene &scene)
            {
                auto &s = static_cast<Probe25 &>(scene);
                s.cube().setName("first");
                s.cube();
            };
            d.game.addScene<Probe25>("probe").addScene<Other25>("other").addMonitor<Watch25>();
            d.start("probe");
            d.frames(1);
            CHECK(d.game.data<Seen25>().count == 2);
            CHECK(d.game.data<Seen25>().firstName == "first");
            CHECK(d.game.data<Seen25>().scene == "probe");
            static_cast<Probe25 *>(d.game.scene())->changeScene("other");
            d.frames(1);
            CHECK(d.game.data<Seen25>().count == 1);
            CHECK(d.game.data<Seen25>().firstName == "other");
            CHECK(d.game.data<Seen25>().scene == "other");
        }
    }

    TEST_CASE("API-25 debug tools in a game: made when on, the key opens and closes them and is not seen by the game")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven25 d(backend, true);
            d.game.setDebugTools(true);
            int pressesSeen = 0;
            d.game.data<Steps25>().start = [](Scene &scene)
            { static_cast<Probe25 &>(scene).cube({.position = {1, 0, 0}}).setName("crate"); };
            d.game.data<Steps25>().update = [&pressesSeen](Scene &scene)
            {
                if (static_cast<Probe25 &>(scene).keyPressed(Key::F12))
                    ++pressesSeen;
            };
            d.game.addScene<Probe25>("probe").addScene<Other25>("other");
            d.start("probe");
            d.frames(1);
            orosmo::ui::debug::DebugTools *tools = d.game.debugTools();
            REQUIRE(tools != nullptr);
            CHECK(tools == d.application->debugTools());
            CHECK(tools->world() == &d.application->world());
            CHECK_FALSE(tools->isOpen());
            // F12 : open, then closed ; the scene never sees the press.
            d.game.simulateKey(Key::F12, true);
            d.frames(1);
            CHECK(tools->isOpen());
            d.game.simulateKey(Key::F12, false);
            d.frames(1);
            CHECK(tools->isOpen());
            d.game.simulateKey(Key::F12, true);
            d.frames(1);
            CHECK_FALSE(tools->isOpen());
            d.game.simulateKey(Key::F12, false);
            CHECK(pressesSeen == 0);
            // Open on the Entities and Profiler tabs : drawn above the picture without error.
            tools->open();
            tools->selectTab(orosmo::ui::debug::DebugTab::kEntities);
            d.frames(2);
            tools->selectTab(orosmo::ui::debug::DebugTab::kProfiler);
            d.frames(2);
            CHECK(tools->frames().size() > 0); // the game gives it the time of each picture
            // The console knows the game : objects, scene.
            const auto listed = tools->console().execute("objects");
            REQUIRE(listed.has_value());
            CHECK(listed->find("probe: 1 objects") != std::string::npos);
            CHECK(listed->find("\"crate\"") != std::string::npos);
            CHECK(tools->console().execute("scene").value_or("") == "scene: probe");
            CHECK_FALSE(tools->console().execute("scene nowhere").has_value());
            REQUIRE(tools->console().execute("scene other").has_value());
            d.frames(1);
            CHECK(d.game.sceneName() == "other");
            // Another key.
            d.game.setDebugToolsKey(Key::F9);
            d.game.simulateKey(Key::F9, true);
            d.frames(1);
            CHECK_FALSE(tools->isOpen());
            d.game.simulateKey(Key::F9, false);
            // Off : taken back from the application at the next picture.
            d.game.setDebugTools(false);
            d.frames(1);
            CHECK(d.game.debugTools() == nullptr);
            CHECK(d.application->debugTools() == nullptr);
        }
    }

    TEST_CASE("API-25 debug tools off: nothing is made, the key goes to the game; no interface: nothing either")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven25 d(backend, true);
                d.game.setDebugTools(false);
                int pressesSeen = 0;
                d.game.data<Steps25>().update = [&pressesSeen](Scene &scene)
                {
                    if (static_cast<Probe25 &>(scene).keyPressed(Key::F12))
                        ++pressesSeen;
                };
                d.game.addScene<Probe25>("probe");
                d.start("probe");
                d.game.simulateKey(Key::F12, true);
                d.frames(2);
                CHECK(pressesSeen == 1);
                CHECK(d.game.debugTools() == nullptr);
                CHECK(d.application->debugTools() == nullptr);
            }
            {
                Driven25 d(backend, false); // `settings.ui = false`
                d.game.setDebugTools(true);
                d.game.addScene<Probe25>("probe");
                d.start("probe");
                d.frames(2);
                CHECK(d.game.debugTools() == nullptr);
                auto refused = d.application->enableDebugTools();
                CHECK_FALSE(refused.has_value());
            }
        }
    }

    TEST_CASE("API-28 debug tools off: their key says once in the log why nothing opens (final build, or turned off)")
    {
        // Times `text` was logged so far : the logger merges a message identical to a recent one (its `repetition` grows).
        const auto said = [](std::string_view text)
        {
            std::size_t count = 0;
            for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
                count += record.message.find(text) != std::string::npos ? record.repetition : 0;
            return count;
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            for (const bool byDefault : {false, true})
            {
                Driven25 d(backend, true);
                if (!byDefault)
                    d.game.setDebugTools(false);
                else if (d.game.debugToolsEnabled())
                    continue; // a debug or dev build of the engine library : they are on, nothing to say
                d.game.addScene<Probe25>("probe");
                d.start("probe");
                d.frames(1);
                const std::string_view text = byDefault ? "not in the final build" : "turned off by Game::setDebugTools(false)";
                const std::size_t before = said(text);
                const std::size_t hint = said("Game::setDebugTools(true) keeps");
                d.frames(2);
                CHECK(said(text) == before); // nothing while the key is not pressed
                for (int i = 0; i < 3; ++i)
                {
                    d.game.simulateKey(Key::F12, true);
                    d.frames(1);
                    d.game.simulateKey(Key::F12, false);
                    d.frames(1);
                }
                CHECK(said(text) == before + 1);
                if (byDefault)
                    CHECK(said("Game::setDebugTools(true) keeps") == hint + 1);
                CHECK(d.game.debugTools() == nullptr);
            }
        }
    }

    TEST_CASE("API-25 detach takes back the tools this game made; the application keeps running")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven25 d(backend, true);
            d.game.setDebugTools(true);
            d.game.addScene<Probe25>("probe");
            d.start("probe");
            d.frames(1);
            REQUIRE(d.application->debugTools() != nullptr);
            d.application->debugTools()->open();
            d.frames(1);
            d.game.detach();
            CHECK(d.application->debugTools() == nullptr);
            auto frame = d.application->frame();
            CHECK(frame.has_value());
        }
    }
}
