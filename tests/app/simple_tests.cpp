// Simple API (`oro::Game`, `oro::Scene`) : scene changes and what they clean up, persistent data, fixed updates independent of the
// picture rate, a press seen once, errors that stop the game. GPU tests, headless, skipped without a device.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/platform/gamepad.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/ui/ui.hpp>
#include <orosmo/ui/widgets.hpp>
#include <orosmo/ui/layout.hpp>
#include <orosmo/app/scene_render_system.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

struct Log
{
    std::vector<std::string> events;
    int fixed = 0;
    int updates = 0;
    int pressesInFixed = 0;
    int pressesInUpdate = 0;
    int releasesInFixed = 0;
    int padPresses = 0;
};

struct Menu : Scene
{
    void start() override
    {
        data<Log>().events.push_back("menu.start");
        cube({.color = Color::red});
        cube({.position = {2, 0, 0}, .color = Color::red}); // same shape : one mesh
        sphere({.position = {-2, 0, 0}});
        plane({.position = {0, -1, 0}, .size = {10, 1, 10}, .color = Color::green});
        sunLight({-0.6f, -0.8f, -0.5f});
        ambientLight(0.3f);
        pointLight({0, 3, 0});
    }
    void update(float) override
    {
        if (keyPressed(Key::Enter))
            changeScene("level");
    }
    void stop() override { data<Log>().events.push_back("menu.stop"); }
};

struct Level : Scene
{
    Entity ball{};
    void start() override
    {
        data<Log>().events.push_back("level.start");
        ball = sphere({.position = {0, 5, 0}});
        ambientLight(0.5f);
    }
    void fixedUpdate(float dt) override
    {
        ++data<Log>().fixed;
        position(ball).y -= dt;
        data<Log>().pressesInFixed += keyPressed(Key::Space) ? 1 : 0;
        data<Log>().releasesInFixed += keyReleased(Key::Space) ? 1 : 0;
    }
    void update(float) override
    {
        ++data<Log>().updates;
        data<Log>().pressesInUpdate += keyPressed(Key::Space) ? 1 : 0;
        data<Log>().padPresses += padPressed(Pad::A) ? 1 : 0;
    }
    void stop() override { data<Log>().events.push_back("level.stop"); }
};

app::ApplicationSettings testSettings(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "simple api test";
    s.width = 64;
    s.height = 64;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 1000;
    s.clock = clock;
    return s;
}

// An application driven picture by picture, the picture lasting what the test says.
struct Harness
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Harness(rhi::Backend backend) : game(testSettings(backend, &clock)) {}
    ~Harness() { game.detach(); }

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

    bool frames(int count, std::chrono::microseconds picture = std::chrono::microseconds(16667))
    {
        bool running = true;
        for (int i = 0; i < count; ++i)
        {
            clock.advance(picture);
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
            running = *frame;
        }
        return running;
    }
};

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-01 a scene change happens at the next picture, frees what the scene made and keeps data<T>()")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.addScene<Menu>("menu").addScene<Level>("level");
            h.start("menu");
            Log &log = h.game.data<Log>();
            h.frames(3);
            CHECK(h.game.sceneName() == "menu");
            CHECK(h.application->world().entityCount() == 7);
            CHECK(h.application->resources().meshes.size() == 3); // the two red cubes share one mesh

            h.game.simulateKey(Key::Enter, true);
            h.frames(1); // `update` asks for the level
            CHECK(h.game.sceneName() == "menu");
            h.frames(1);
            CHECK(h.game.sceneName() == "level");
            CHECK(h.application->world().entityCount() == 2);
            CHECK(h.application->resources().meshes.size() == 1);
            CHECK(log.events == std::vector<std::string>{"menu.start", "menu.stop", "level.start"});

            h.frames(3);
            CHECK(h.game.error().empty());
            h.game.detach();
            CHECK(log.events.back() == "level.stop");
            CHECK(h.application->world().entityCount() == 0);
            CHECK(h.application->resources().meshes.empty());
        }
    }

    TEST_CASE("API-01 fixedUpdate runs at the physics rate whatever the picture rate, and sees each press once")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.addScene<Level>("level").setPhysicsRate(100);
            h.start("level");
            Log &log = h.game.data<Log>();
            h.frames(1); // the first picture of an application lasts nothing
            log = {};

            h.frames(10, std::chrono::milliseconds(40)); // 25 pictures per second : 4 steps each
            CHECK(log.updates == 10);
            CHECK(log.fixed == 40);

            h.game.simulateKey(Key::Space, true);
            h.frames(5, std::chrono::milliseconds(40));
            CHECK(log.pressesInFixed == 1);
            CHECK(log.pressesInUpdate == 1);

            // Fast pictures (400 per second) : most have no step, the press waits for the next one.
            h.game.simulateKey(Key::Space, false);
            h.frames(1, std::chrono::microseconds(2500));
            h.game.simulateKey(Key::Space, true);
            h.frames(8, std::chrono::microseconds(2500));
            CHECK(log.pressesInFixed == 2);
            CHECK(log.pressesInUpdate == 2);
            CHECK(log.releasesInFixed == 1); // released during a picture without a step : seen once, by the next step
        }
    }

    TEST_CASE("API-01 a scene may choose its physics rate ; the next one gets the rate of the game back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Fast : Scene
            {
                void start() override { setPhysicsRate(200); }
                void fixedUpdate(float dt) override
                {
                    ++data<Log>().fixed;
                    CHECK(dt == doctest::Approx(0.005f));
                    if (data<Log>().fixed == 8)
                        changeScene("level");
                }
            };
            Harness h(backend);
            h.game.addScene<Fast>("fast").addScene<Level>("level").setPhysicsRate(50);
            h.start("fast");
            Log &log = h.game.data<Log>();
            h.frames(1);
            log = {};
            h.frames(2, std::chrono::milliseconds(20)); // 4 steps of 5 ms each
            CHECK(log.fixed == 8);
            h.frames(1, std::chrono::milliseconds(20)); // the level starts : 50 steps per second again
            CHECK(h.game.sceneName() == "level");
            CHECK(h.application->simulation().stepSeconds() == doctest::Approx(0.02));
        }
    }

    TEST_CASE("API-01 without a clock (headless, capture) a picture stays one step after a rate change; frames may follow detach")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Slow : Scene
            {
                void start() override { setPhysicsRate(30); }
                void fixedUpdate(float) override { ++data<Log>().fixed; }
            };
            Game game(testSettings(backend, nullptr));
            game.addScene<Slow>("slow");
            auto created = app::Application::create(game.settings());
            REQUIRE(created.has_value());
            REQUIRE(game.attach(**created, "slow").has_value());
            for (int i = 0; i < 6; ++i)
                REQUIRE((*created)->frame().has_value());
            CHECK(game.data<Log>().fixed == 6);
            game.detach();
            CHECK((*created)->frame().has_value());
        }
    }

    TEST_CASE("API-01 scene changes leave no validation error; without a game library none is asked for")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.addScene<Menu>("menu").addScene<Level>("level");
            CHECK_FALSE(Game("no game library").settings().game.has_value());
            h.start("menu");
            h.frames(2);
            h.game.simulateKey(Key::Enter, true);
            h.frames(3);
            CHECK(h.game.sceneName() == "level");
            REQUIRE(h.game.error().empty());
            h.game.detach();
            CHECK(h.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-01 the gamepad moves in a menu only : a display shown while playing keeps its buttons alone")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            auto settings = h.game.settings();
            settings.ui = true;
            auto created = app::Application::create(settings);
            INFO((created ? std::string() : created.error().message));
            REQUIRE(created.has_value());
            h.application = std::move(*created);
            h.game.addScene<Level>("level");
            REQUIRE(h.game.attach(*h.application, "level").has_value());
            auto root = std::make_unique<orosmo::ui::VBox>();
            root->emplace<orosmo::ui::Button>("Quit");
            h.application->ui().setRoot(std::move(root));

            orosmo::platform::GamepadState pad;
            pad.connected = true;
            const auto tapDown = [&] {
                pad.setButton(orosmo::platform::GamepadButton::kDpadDown, true);
                h.application->gamepads().simulate(0, pad);
                h.frames(2);
                pad.setButton(orosmo::platform::GamepadButton::kDpadDown, false);
                h.application->gamepads().simulate(0, pad);
                h.frames(2);
            };
            tapDown();
            CHECK(h.application->ui().focused() == nullptr);
            h.application->setGamepadNavigation(true);
            tapDown();
            CHECK(h.application->ui().focused() != nullptr);
        }
    }

    TEST_CASE("API-01 the gamepad is read by the scene")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.addScene<Level>("level");
            h.start("level");
            orosmo::platform::GamepadState pad;
            pad.connected = true;
            pad.setButton(orosmo::platform::GamepadButton::kA, true);
            h.application->gamepads().simulate(0, pad);
            h.frames(3);
            CHECK(h.game.data<Log>().padPresses == 1);
        }
    }

    TEST_CASE("API-01 an unknown scene fails with its name and stops the game")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Lost : Scene
            {
                void update(float) override { changeScene("nowhere"); }
            };
            Harness h(backend);
            h.game.addScene<Lost>("lost");
            h.start("lost");
            CHECK_FALSE(h.frames(2));
            CHECK(h.game.error().find("nowhere") != std::string::npos);
        }
    }

    TEST_CASE("API-01 attach refuses an unknown first scene")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            Harness h(backend);
            auto created = app::Application::create(h.game.settings());
            REQUIRE(created.has_value());
            h.application = std::move(*created);
            auto attached = h.game.attach(*h.application, "none");
            REQUIRE_FALSE(attached.has_value());
            CHECK((attached.error().code == orosmo::core::ErrorCode::kNotFound));
        }
    }
}
