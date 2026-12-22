// Simple API (`oro::Game`, `oro::Scene`) : scene changes and what they clean up, persistent data, fixed updates independent of the
// picture rate, a press seen once, errors that stop the game. GPU tests, headless, skipped without a device.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/result_support.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/tasks.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/platform/gamepad.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/ui/ui.hpp>
#include <orosmo/ui/widgets.hpp>
#include <orosmo/ui/layout.hpp>
#include <orosmo/anim/animated_model.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/assets/asset_build.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/renderer/camera.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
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

struct Counted
{
    int scene = 0;
};
struct FromService
{
    std::string scene;
    int seen = 0;
};

struct Listener : Service
{
    std::atomic<int> *starts;
    std::atomic<int> *stops;
    Listener(std::atomic<int> *started, std::atomic<int> *stopped) : starts(started), stops(stopped) { setInterval(0.001f); }
    void start() override { ++*starts; }
    void update() override { publish(FromService{sceneName(), read<Counted>().scene}); }
    void stop() override { ++*stops; }
};

struct Threaded : Scene
{
    std::atomic<int> ticks{0};
    std::atomic<bool> ended{false};
    void start() override
    {
        every(0.001f, [this] { ++ticks; });
        startThread(
            [this](const StopSignal &signal)
            {
                while (signal.wait(0.001f))
                {
                }
                ended = true;
            });
        publish(Counted{7});
        cube({.color = Color::random()});
    }
    void stop() override
    {
        data<Log>().events.push_back(ended ? "threads ended before stop" : "threads still running");
        data<Log>().fixed = ticks;
    }
};

struct Watch : Monitor
{
    Entity mark{};
    void start() override { mark = cube({.size = {0.5f, 0.5f, 0.5f}}); }
    void update(float) override
    {
        Log &log = data<Log>();
        ++log.updates;
        log.events.push_back("watch:" + sceneName() + (currentScene<Level>() != nullptr ? ":level" : "") + (exists(mark) ? "" : ":lost"));
    }
    void stop() override { data<Log>().events.push_back("watch.stop"); }
};

// Waits (in real time) for another thread, without a fixed delay.
template <class Condition> bool eventually(Condition condition)
{
    for (int i = 0; i < 20000 && !condition(); ++i) // generous : a loaded machine
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return condition();
}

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

// Bras à deux os et deux clips (comme tests/anim/animated_model_tests.cpp).
orosmo::assets::Model makeSimpleArm()
{
    namespace as = orosmo::assets;
    using orosmo::core::Vec3;
    auto clip = [](const char *name, int node, const Vec3 &axis, float angle)
    {
        as::AnimationData anim;
        anim.name = name;
        anim.duration = 1.0f;
        as::AnimationChannel ch;
        ch.node = node;
        ch.path = as::AnimationPath::kRotation;
        ch.interpolation = as::Interpolation::kLinear;
        ch.componentCount = 4;
        for (int i = 0; i <= 4; ++i)
        {
            const float t = static_cast<float>(i) / 4.0f;
            const glm::quat q = glm::angleAxis(angle * t, axis);
            ch.times.push_back(t);
            ch.values.insert(ch.values.end(), {q.x, q.y, q.z, q.w});
        }
        anim.channels.push_back(std::move(ch));
        return anim;
    };
    as::Model m;
    as::MeshPrimitive prim;
    for (int y = 0; y <= 3; ++y)
    {
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 0.5f - 0.25f, static_cast<float>(y) * 0.5f, 0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y) / 3.0f);
            const float w = y <= 1 ? 0.0f : (y == 2 ? 0.5f : 1.0f);
            prim.joints.emplace_back(0, 1, 0, 0);
            prim.weights.emplace_back(1.0f - w, w, 0.0f, 0.0f);
        }
    }
    for (std::uint32_t s = 0; s < 3; ++s)
    {
        const std::uint32_t a = s * 2;
        prim.indices.insert(prim.indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
    }
    prim.material = 0;
    m.meshes.push_back({"arm", {prim}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.materials.back().metallicFactor = 0.0f;
    m.nodes.resize(3);
    m.nodes[0].name = "mesh";
    m.nodes[0].mesh = 0;
    m.nodes[0].skin = 0;
    m.nodes[1].name = "shoulder";
    m.nodes[1].children = {2};
    m.nodes[2].name = "elbow";
    m.nodes[2].parent = 1;
    m.nodes[2].translation = Vec3(0.0f, 0.75f, 0.0f);
    as::SkinData skin;
    skin.joints = {1, 2};
    skin.inverseBindMatrices = {orosmo::core::Mat4(1.0f), glm::translate(orosmo::core::Mat4(1.0f), Vec3(0.0f, -0.75f, 0.0f))};
    m.skins.push_back(skin);
    m.animations.push_back(clip("bend", 2, Vec3(0, 0, 1), 1.5f));
    m.animations.push_back(clip("twist", 1, Vec3(0, 1, 0), 3.0f));
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

// A horizontal square of side `side`, around its origin : a model that is not a skinned one.
orosmo::assets::Model makePlate(float side)
{
    namespace as = orosmo::assets;
    as::Model m;
    as::MeshPrimitive prim;
    const float h = side * 0.5f;
    for (const auto &[x, z] : {std::pair{-h, -h}, std::pair{h, -h}, std::pair{h, h}, std::pair{-h, h}})
    {
        prim.positions.emplace_back(x, 0.0f, z);
        prim.normals.emplace_back(0.0f, 1.0f, 0.0f);
        prim.uv0.emplace_back(0.0f, 0.0f);
    }
    prim.indices = {0, 2, 1, 0, 3, 2};
    prim.material = 0;
    m.meshes.push_back({"plate", {prim}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.nodes.resize(1);
    m.nodes[0].name = "plate";
    m.nodes[0].mesh = 0;
    m.scenes.push_back({"s", {0}});
    m.defaultScene = 0;
    return m;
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

// Without a GPU : also run under ThreadSanitizer.
TEST_SUITE("app/simple")
{
    TEST_CASE("API-02 Workers stop every thread and wait for it; a StopSignal cuts a long wait short")
    {
        std::atomic<int> running{0};
        std::atomic<int> ended{0};
        Workers workers;
        for (int i = 0; i < 3; ++i)
            workers.start(
                [&](const StopSignal &signal)
                {
                    ++running;
                    while (signal.wait(3600.0f))
                    {
                    }
                    CHECK(signal.requested());
                    ++ended;
                });
        CHECK(eventually([&] { return running == 3; }));
        workers.stopAll();
        CHECK(ended == 3);
    }

    TEST_CASE("API-02 Board hands out whole values while another thread publishes")
    {
        struct Pair
        {
            int a = 0;
            int b = 0;
        };
        Board board;
        CHECK(board.read<Pair>().a == 0);
        Workers workers;
        workers.start(
            [&](const StopSignal &signal)
            {
                for (int i = 1; !signal.requested() && i < 100000; ++i)
                {
                    board.publish(Pair{i, -i});
                    board.setSceneName(std::to_string(i));
                }
            });
        for (int i = 0; i < 2000; ++i)
        {
            const Pair seen = board.read<Pair>();
            CHECK(seen.b == -seen.a);
            (void)board.sceneName();
        }
        workers.stopAll();
    }
}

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
            // API-26 : one unit mesh per kind (cube, sphere, plane), made by the warm-up when the scene starts, shared by its shapes.
            CHECK(h.application->resources().meshes.size() == 3);

            h.game.simulateKey(Key::Enter, true);
            h.frames(1); // `update` asks for the level
            CHECK(h.game.sceneName() == "menu");
            h.frames(1);
            CHECK(h.game.sceneName() == "level");
            CHECK(h.application->world().entityCount() == 2);
            CHECK(h.application->resources().meshes.size() == 3); // those of the menu freed, the level's own three unit meshes (API-26)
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

    TEST_CASE("API-01 scene changes leave no validation error")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.addScene<Menu>("menu").addScene<Level>("level");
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
            const auto tapDown = [&]
            {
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

    TEST_CASE("API-02 a game destroyed without detach leaves the application running, empty and safe")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            orosmo::core::ManualClock clock;
            std::unique_ptr<app::Application> application;
            {
                Game game(testSettings(backend, &clock));
                game.addScene<Menu>("menu").addMonitor<Watch>();
                auto created = app::Application::create(game.settings());
                REQUIRE(created.has_value());
                application = std::move(*created);
                REQUIRE(game.attach(*application, "menu").has_value());
                REQUIRE(application->frame().has_value());
            }
            CHECK(application->world().entityCount() == 0);
            for (int i = 0; i < 3; ++i)
            {
                clock.advance(std::chrono::milliseconds(40));
                CHECK(application->frame().has_value());
            }
        }
    }

    TEST_CASE("API-02 attach twice is refused; after detach the same application takes a game again")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.addScene<Level>("level");
            h.start("level");
            const auto again = h.game.attach(*h.application, "level");
            REQUIRE_FALSE(again.has_value());
            CHECK((again.error().code == orosmo::core::ErrorCode::kBusy));
            h.frames(2);
            h.game.detach();
            REQUIRE(h.game.attach(*h.application, "level").has_value());
            h.frames(1);
            h.game.data<Log>() = {};
            h.frames(2);
            CHECK(h.game.data<Log>().fixed == 2); // one fixed system, not two
            h.game.detach();
            Game other(h.game.settings());
            other.addScene<Level>("level");
            CHECK(other.attach(*h.application, "level").has_value());
            other.detach();
        }
    }

    TEST_CASE("API-03 actions: pressed, held, released, axes, common ones, rebinding, and one press per fixed step")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Seen
            {
                int pressed = 0, held = 0, released = 0, fixedPressed = 0, pause = 0;
                float move = 0.0f;
                bool rebind = false;
            };
            struct Play : Scene
            {
                static void actions(Actions &a)
                {
                    a.add("jump", {Key::Space, Pad::A});
                    a.axis("move", Stick::LeftX);
                    a.axis("move", Key::Left, Key::Right);
                }
                void update(float) override
                {
                    Seen &s = data<Seen>();
                    s.pressed += pressed("jump") ? 1 : 0;
                    s.held += held("jump") ? 1 : 0;
                    s.released += released("jump") ? 1 : 0;
                    s.pause += pressed("pause") ? 1 : 0;
                    s.move = value("move");
                    if (s.rebind)
                    {
                        bind("jump", {Key::J});
                        s.rebind = false;
                    }
                }
                void fixedUpdate(float) override { data<Seen>().fixedPressed += pressed("jump") ? 1 : 0; }
            };
            Harness h(backend);
            h.game.addScene<Play>("play").setPhysicsRate(100).setStrictActions(true);
            h.game.actions().add("pause", {Key::P});
            h.start("play");
            h.frames(1);
            Seen &seen = h.game.data<Seen>();

            h.game.simulateKey(Key::Space, true);
            h.frames(3, std::chrono::milliseconds(40));
            CHECK(seen.pressed == 1);
            CHECK(seen.held == 3);
            CHECK(seen.fixedPressed == 1);
            h.game.simulateKey(Key::Space, false);
            h.frames(2);
            CHECK(seen.released == 1);

            h.game.simulateKey(Key::Left, true);
            h.frames(1);
            CHECK(seen.move == -1.0f);
            h.game.simulateKey(Key::Left, false);
            orosmo::platform::GamepadState pad;
            pad.connected = true;
            pad.setAxis(orosmo::platform::GamepadAxis::kLeftX, 0.6f);
            h.application->gamepads().simulate(0, pad);
            h.frames(1);
            CHECK(seen.move == doctest::Approx(0.6f));

            // Two keys of one way count once : with the opposite key, the axis is at rest.
            h.application->gamepads().stopSimulation(0);
            h.game.simulateKey(Key::Left, true);
            h.game.simulateKey(Key::Right, true);
            h.frames(1);
            CHECK(seen.move == 0.0f);
            h.game.simulateKey(Key::Left, false);
            h.game.simulateKey(Key::Right, false);
            h.game.simulateKey(Key::P, true);
            h.frames(2);
            CHECK(seen.pause == 1);

            seen.rebind = true;
            h.frames(1);
            h.game.simulateKey(Key::Space, true);
            h.frames(2);
            CHECK(seen.pressed == 1); // Space no longer jumps
            h.game.simulateKey(Key::J, true);
            h.frames(2);
            CHECK(seen.pressed == 2);
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-03 an unknown action stops a strict game with its name; the final build goes on")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Typo : Scene
            {
                void update(float) override { CHECK_FALSE(pressed("jmup")); }
            };
            Harness strict(backend);
            strict.game.addScene<Typo>("typo").setStrictActions(true);
            strict.start("typo");
            CHECK_FALSE(strict.frames(2));
            CHECK(strict.game.error().find("jmup") != std::string::npos);

            Harness released(backend);
            released.game.addScene<Typo>("typo").setStrictActions(false);
            released.start("typo");
            CHECK(released.frames(3));
            CHECK(released.game.error().empty());
        }
    }

    TEST_CASE("API-03 a service sees an action pressed and released since its previous update, however short, and held")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Seen
            {
                std::atomic<int> presses{0};
                std::atomic<int> releases{0};
                std::atomic<bool> down{false};
            };
            struct Counter : Service
            {
                Seen *seen;
                explicit Counter(Seen *s) : seen(s) { setInterval(0.02f); }
                void update() override
                {
                    seen->presses += pressed("shoot") ? 1 : 0;
                    seen->releases += released("shoot") ? 1 : 0;
                    seen->down = held("shoot");
                }
            };
            Seen seen;
            Harness h(backend);
            h.game.addScene<Level>("level");
            h.game.actions().add("shoot", {Key::F});
            h.game.addService<Counter>(&seen);
            h.start("level");
            h.frames(1);
            h.game.simulateKey(Key::F, true);
            h.frames(1);
            h.game.simulateKey(Key::F, false); // released at once, long before the service looks again
            h.frames(1);
            CHECK(eventually([&] { return seen.presses == 1 && seen.releases == 1; }));
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            CHECK(seen.presses == 1);
            CHECK(seen.releases == 1);
            CHECK_FALSE(seen.down);

            h.game.simulateKey(Key::F, true); // held : the service sees it down until the release
            h.frames(2);
            CHECK(eventually([&] { return seen.down.load(); }));
            CHECK(seen.presses == 2);
            CHECK(seen.releases == 1);
            h.game.simulateKey(Key::F, false);
            h.frames(2);
            CHECK(eventually([&] { return !seen.down && seen.releases == 2; }));
            CHECK(seen.presses == 2);
        }
    }

    TEST_CASE("API-04 enableShadows darkens the ground under a shape, with no validation error")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Over : Scene
            {
                void start() override
                {
                    plane({.size = {12.0f, 1.0f, 12.0f}});
                    cube({.position = {0.0f, 2.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}});
                    sunLight({-0.5f, -1.0f, 0.0f}); // the shadow falls beside the cube, on the left
                    ambientLight(0.2f);
                    placeCamera({0.0f, 10.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
                }
            };
            const auto picture = [&](bool shadows)
            {
                orosmo::core::ManualClock clock;
                auto settings = testSettings(backend, &clock);
                settings.width = settings.height = 128;
                Game game(settings);
                game.addScene<Over>("over");
                if (shadows)
                    game.enableShadows();
                auto created = app::Application::create(game.settings());
                REQUIRE(created.has_value());
                auto attached = game.attach(**created, "over");
                INFO((attached ? std::string() : attached.error().message));
                REQUIRE(attached.has_value());
                for (int i = 0; i < 4; ++i)
                    REQUIRE((*created)->frame().has_value());
                auto image = (*created)->readOutput();
                REQUIRE(image.has_value());
                CHECK((*created)->device().validationErrorCount() == 0);
                CHECK(game.error().empty());
                game.detach();
                return *image;
            };
            const auto without = picture(false);
            const auto with = picture(true);
            REQUIRE(without.rgba.size() == with.rgba.size());
            std::size_t darker = 0;
            std::size_t brighter = 0;
            std::size_t columns = 0; // sum of the columns of the darker pixels
            for (std::size_t i = 0; i < with.rgba.size(); i += 4)
            {
                const bool shadowed = with.rgba[i] + 20 < without.rgba[i];
                darker += shadowed ? 1u : 0u;
                columns += shadowed ? (i / 4) % with.width : 0u;
                brighter += with.rgba[i] > without.rgba[i] + 20 ? 1u : 0u;
            }
            CHECK(darker > 100); // the shadow beside the cube, on a 128 x 128 picture
            CHECK(brighter == 0);
            REQUIRE(darker > 0);
            CHECK(columns / darker < with.width / 2); // on the left : where the light carries it
        }
    }

    TEST_CASE("API-03 review: first press after start, hidden common action, latches across scenes, failed start undone")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Second : Scene
            {
                void fixedUpdate(float) override { data<Log>().fixed += pressed("next") ? 1 : 0; }
            };
            struct First : Scene
            {
                static void actions(Actions &a) { a.add("jump", {Key::J}); }
                void update(float) override
                {
                    data<Log>().updates += pressed("jump") ? 1 : 0;
                    if (pressed("next"))
                        changeScene("second");
                }
            };
            std::atomic<int> count{0};
            struct Counter : Service
            {
                std::atomic<int> *count;
                std::atomic<int> passes{0};
                explicit Counter(std::atomic<int> *c) : count(c) { setInterval(0.001f); }
                void update() override
                {
                    *count += pressed("jump") ? 1 : 0;
                    ++passes;
                }
            };
            Harness h(backend);
            h.game.addScene<First>("first").addScene<Second>("second").setStrictActions(true);
            h.game.actions().add("jump", {Key::E}).add("next", {Key::N}).add("never", {Key::kCount});
            const Counter &service = h.game.addService<Counter>(&count);
            // Two more passes : the second one began after the state was published.
            const auto looked = [&service]
            {
                const int before = service.passes;
                return eventually([&] { return service.passes >= before + 2; });
            };
            h.start("first");
            h.game.simulateKey(Key::J, true); // pressed before the first picture
            h.frames(1);
            CHECK(h.game.data<Log>().updates == 1);
            h.game.simulateKey(Key::J, false);
            h.frames(1);
            REQUIRE(looked());
            count = 0;
            h.game.simulateKey(Key::E, true); // the common "jump", hidden by the scene's
            h.frames(3);
            REQUIRE(looked()); // the service has seen the state of that press
            CHECK(count == 0);
            // "next" starts during a picture without a step : the new scene does not see it.
            h.game.simulateKey(Key::N, true);
            h.frames(1, std::chrono::microseconds(100));
            h.frames(3);
            CHECK(h.game.sceneName() == "second");
            CHECK(h.game.data<Log>().fixed == 0);
            h.game.detach();

            struct Broken : Scene
            {
                void start() override { (void)pressed("nothing"); }
            };
            std::atomic<int> starts{0};
            std::atomic<int> stops{0};
            Harness failed(backend);
            failed.game.addScene<Broken>("broken").addScene<Level>("level").setStrictActions(true);
            failed.game.addService<Listener>(&starts, &stops);
            auto created = app::Application::create(failed.game.settings());
            REQUIRE(created.has_value());
            failed.application = std::move(*created);
            CHECK_FALSE(failed.game.attach(*failed.application, "broken").has_value());
            CHECK(stops == starts.load()); // nothing left running
            CHECK(failed.application->world().entityCount() == 0);
        }
    }

    TEST_CASE("API-05 positionOf reads without marking; setPosition places at once; position() in a parallel loop")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Many : Scene
            {
                std::vector<Entity> balls;
                void start() override
                {
                    for (int i = 0; i < 300; ++i)
                        balls.push_back(sphere({.position = {0.0f, 4.0f, 0.0f}}));
                    app().world().updateTransforms();
                    CHECK(positionOf(balls[0]).y == 4.0);
                    CHECK(app().world().dirtyTransformCount() == 0);
                    setPosition(balls[0], {1.0, 2.0, 3.0});
                    CHECK(app().world().transform(balls[0])->worldPosition.z == 3.0);
                    CHECK(app().world().dirtyTransformCount() == 0);
                }
                void fixedUpdate(float) override
                {
                    data<orosmo::core::TaskSystem>().parallelFor(balls.size(), 8, [&](std::size_t i) { position(balls[i]).y += 1.0; });
                }
            };
            Harness h(backend);
            h.game.addScene<Many>("many");
            h.start("many");
            h.frames(6);
            const auto *scene = static_cast<Many *>(h.game.scene());
            std::size_t wrong = 0;
            for (std::size_t i = 1; i < scene->balls.size(); ++i)
            {
                const auto *t = h.application->world().transform(scene->balls[i]);
                wrong += t->worldPosition.y == t->position.y ? 0u : 1u; // none left behind
            }
            CHECK(wrong == 0);
            CHECK(h.application->world().transform(scene->balls[1])->position.y > 4.0); // the loop did move them
        }
    }

    TEST_CASE("API-05 parallelFor and parallelForEven reach every element; onMainThread runs on the main thread, not after its scene")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Loops : Scene
            {
                void start() override
                {
                    Log &log = data<Log>();
                    for (const std::size_t count : {0u, 1u, 7u, 1000u})
                    {
                        std::vector<std::atomic<int>> hits(count);
                        parallelFor(count, [&](std::size_t i) { ++hits[i]; });
                        parallelFor(count, [&](std::size_t i) { ++hits[i]; }, 3);
                        parallelForEven(count, [&](std::size_t i) { ++hits[i]; });
                        parallelForEven(count, [&](std::size_t i) { ++hits[i]; }, 2);
                        for (const auto &hit : hits)
                            log.fixed += hit == 4 ? 0 : 1; // wrong ones
                    }
                    const std::thread::id main = std::this_thread::get_id();
                    startThread(
                        [this, main](const StopSignal &)
                        {
                            onMainThread(
                                [this, main]
                                {
                                    data<Log>().pressesInFixed = std::this_thread::get_id() == main ? 1 : 100; // which thread ran it
                                    ++data<Log>().updates;
                                });
                        });
                }
                void update(float) override
                {
                    if (data<Log>().updates > 0 && !asked)
                    {
                        changeScene("level");
                        asked = true;
                    }
                }
                void stop() override
                {
                    onMainThread([this] { data<Log>().pressesInUpdate += 1; }); // dropped : the scene is gone by then
                }
                bool asked = false;
            };
            Harness h(backend);
            h.game.addScene<Loops>("loops").addScene<Level>("level").setThreadCount(3);
            h.start("loops");
            Log &log = h.game.data<Log>();
            CHECK(log.fixed == 0);
            for (int i = 0; i < 2000 && h.game.sceneName() != "level"; ++i)
            {
                h.frames(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            h.frames(2);
            CHECK(h.game.sceneName() == "level");
            CHECK(log.pressesInUpdate == 0);
            CHECK(log.pressesInFixed == 1); // the request ran on the main thread
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-05 parallelForEven hands out exactly the parts asked for; a request may detach the game")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Parts : Scene
            {
                void start() override
                {
                    std::vector<std::thread::id> by(10);
                    std::vector<std::atomic<int>> hits(10);
                    parallelForEven(
                        10,
                        [&](std::size_t i)
                        {
                            ++hits[i];
                            by[i] = std::this_thread::get_id();
                        },
                        6);
                    parallelForEven(3, [&](std::size_t i) { ++hits[i]; }, 50);
                    for (std::size_t i = 0; i < hits.size(); ++i)
                        data<Log>().fixed += hits[i] == (i < 3 ? 2 : 1) ? 0 : 1;
                    for (const std::size_t first : {0u, 2u, 4u, 6u}) // shares of 2, 2, 2, 2, 1, 1
                        data<Log>().fixed += by[first] == by[first + 1] ? 0 : 1;
                }
            };
            Harness h(backend);
            h.game.addScene<Parts>("parts").setThreadCount(3);
            h.start("parts");
            CHECK(h.game.data<Log>().fixed == 0);
            struct Leaves : Scene
            {
                void start() override
                {
                    onMainThread([this] { data<Game *>()->detach(); });
                }
            };
            Harness other(backend);
            other.game.addScene<Leaves>("leaves").setPhysicsRate(100);
            other.game.data<Game *>() = &other.game;
            other.start("leaves");
            other.frames(3);
            CHECK(other.game.sceneName().empty());
        }
    }

    TEST_CASE("API-05 an engine call from a thread of its own is refused: a strict game stops, the final build goes on")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Wrong : Scene
            {
                Entity ball{};
                std::atomic<bool> done{false};
                void start() override
                {
                    ball = sphere({.position = {0.0f, 2.0f, 0.0f}});
                    startThread(
                        [this](const StopSignal &)
                        {
                            position(ball).y = 50.0; // refused
                            (void)cube();
                            done = true;
                        });
                }
            };
            for (const bool strict : {true, false})
            {
                Harness h(backend);
                h.game.addScene<Wrong>("wrong").setStrictThreads(strict);
                h.start("wrong");
                auto *scene = static_cast<Wrong *>(h.game.scene());
                REQUIRE(eventually([scene] { return scene->done.load(); }));
                const bool running = h.frames(2);
                CHECK(running == !strict);
                CHECK((h.game.error().find("position") != std::string::npos) == strict);
                CHECK(h.application->world().transform(scene->ball)->position.y == 2.0);
                CHECK(h.application->world().entityCount() == 1);
            }
        }
    }

    TEST_CASE("API-06 identical shapes each cast their shadow; setCastShadows; cached lights; qualities")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Two : Scene
            {
                void start() override
                {
                    const Entity ground = plane({.size = {14.0f, 1.0f, 14.0f}});
                    // Two identical cubes : one on each side.
                    const Entity left = cube({.position = {-3.0f, 2.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}});
                    const Entity right = cube({.position = {3.0f, 2.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}});
                    const Entity sun = sunLight({-0.5f, -1.0f, 0.0f});
                    ambientLight(0.2f);
                    placeCamera({0.0f, 12.0f, 7.0f}, {0.0f, 0.0f, 0.0f});
                    const int variant = data<Log>().fixed;
                    if (variant == 1)
                        setCastShadows(right, false);
                    if (variant == 2)
                    {
                        setStatic(ground);
                        setStatic(left);
                        setStatic(right);
                        setShadowCached(sun);
                        setShadowResolution(sun, 512);
                        setShadowPriority(sun, 3);
                    }
                    // Destroyed and made again : the mesh is taken back.
                    destroy(cube({.position = {0.0f, 20.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}}));
                    destroy(cube({.position = {0.0f, 20.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}}));
                }
            };
            struct Seen
            {
                std::size_t left = 0, right = 0;
            };
            const auto shadows = [&](int variant, ShadowQuality quality)
            {
                std::array<orosmo::renderer::Image, 2> images;
                for (const bool on : {false, true})
                {
                    orosmo::core::ManualClock clock;
                    auto settings = testSettings(backend, &clock);
                    settings.width = settings.height = 128;
                    Game game(settings);
                    game.addScene<Two>("two");
                    if (on)
                        game.enableShadows(quality);
                    game.data<Log>().fixed = variant;
                    auto created = app::Application::create(game.settings());
                    REQUIRE(created.has_value());
                    auto attached = game.attach(**created, "two");
                    INFO((attached ? std::string() : attached.error().message));
                    REQUIRE(attached.has_value());
                    for (int i = 0; i < 4; ++i)
                        REQUIRE((*created)->frame().has_value());
                    // API-26 : the three unit meshes of the warm-up (cube, sphere, plane), shared by every shape, shadows or not
                    // (before : 2 meshes, and 4 with shadows : ground, two cubes, one spare).
                    CHECK((*created)->resources().meshes.size() == 3u);
                    auto image = (*created)->readOutput();
                    REQUIRE(image.has_value());
                    images[on ? 1 : 0] = *image;
                    CHECK((*created)->device().validationErrorCount() == 0);
                    CHECK(game.error().empty());
                    game.detach();
                }
                Seen seen;
                for (std::size_t i = 0; i < images[0].rgba.size(); i += 4)
                    if (images[1].rgba[i] + 20 < images[0].rgba[i])
                        ((i / 4) % images[0].width < images[0].width / 2 ? seen.left : seen.right) += 1;
                return seen;
            };
            const Seen both = shadows(0, ShadowQuality::High);
            CHECK(both.left > 50);
            CHECK(both.right > 50);
            const Seen one = shadows(1, ShadowQuality::Medium);
            CHECK(one.left > 50);
            CHECK(one.right < 10);
            const Seen cached = shadows(2, ShadowQuality::Low);
            CHECK(cached.left > 30);
            CHECK(cached.right > 30);
        }
    }

    TEST_CASE("API-08 between two steps the picture shows objects in between; the physics sees exact places")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Seen
            {
                std::vector<double> shown, exact, alone;
                bool jump = false;
            };
            struct Glide : Scene
            {
                Entity moved{}, still{};
                void start() override
                {
                    moved = cube();
                    still = cube({.position = {0.0f, 3.0f, 0.0f}});
                }
                void fixedUpdate(float) override
                {
                    data<Seen>().exact.push_back(positionOf(moved).x);
                    position(moved).x += 1.0;
                    if (data<Seen>().jump)
                    {
                        teleport(moved, {100.0, 0.0, 0.0});
                        data<Seen>().jump = false;
                    }
                }
                void update(float) override
                {
                    data<Seen>().shown.push_back(positionOf(moved).x);
                    position(still).x += 0.5; // moved by update only : never smoothed
                    data<Seen>().alone.push_back(positionOf(still).x);
                }
            };
            for (const bool smooth : {true, false})
            {
                Harness h(backend);
                h.game.addScene<Glide>("glide").setPhysicsRate(10).setSmoothing(smooth);
                h.start("glide");
                h.frames(1);
                Seen &seen = h.game.data<Seen>();
                seen = {};
                h.frames(12, std::chrono::milliseconds(25)); // 4 pictures per step
                REQUIRE(seen.exact.size() == 3);
                CHECK(seen.exact[1] - seen.exact[0] == doctest::Approx(1.0)); // whole steps, never a shown place
                CHECK(seen.exact[2] - seen.exact[1] == doctest::Approx(1.0));
                double largest = 0.0;
                for (std::size_t i = 5; i < seen.shown.size(); ++i)
                    largest = std::max(largest, seen.shown[i] - seen.shown[i - 1]);
                CHECK(largest == doctest::Approx(smooth ? 0.25 : 1.0));
                for (std::size_t i = 1; i < seen.alone.size(); ++i)
                    CHECK(seen.alone[i] - seen.alone[i - 1] == doctest::Approx(0.5));
                seen.jump = true;
                seen.shown.clear();
                h.frames(8, std::chrono::milliseconds(25));
                for (const double x : seen.shown)
                    CHECK((x < 10.0 || x >= 100.0)); // never on the way of a teleport
                REQUIRE_FALSE(seen.shown.empty());
                CHECK(seen.shown.back() >= 100.0);
            }
        }
    }

    TEST_CASE("API-10 textured shapes and animated models: shown, played, destroyed and freed with the scene")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            static std::string image;                         // test only
            const tests::TempDir directory("simple_texture"); // its own : two runs at once do not share the file
            const std::filesystem::path file = directory.path / "texture.png";
            orosmo::renderer::Image red;
            red.width = red.height = 4;
            for (int i = 0; i < 16; ++i)
                red.rgba.insert(red.rgba.end(), {255, 0, 0, 255});
            REQUIRE(orosmo::renderer::savePng(red, file).has_value());
            image = file.string();
            struct Shown : Scene
            {
                void start() override
                {
                    placeCamera({0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 0.0f});
                    ambientLight(1.0f);
                    sunLight({0.0f, 0.0f, -1.0f});
                    cube({.size = {2.0f, 2.0f, 0.2f}, .texture = image});
                    destroy(sphere({.position = {9.0f, 0.0f, 0.0f}, .texture = image}));
                    const Entity arm = model(makeSimpleArm(), {.position = {-2.0f, -1.0f, 0.0f}});
                    const auto names = animations(arm);
                    data<Log>().fixed = static_cast<int>(names.size());
                    data<Log>().updates = !names.empty() && play(arm, names.front()).loop() ? 1 : 0;
                    data<Log>().padPresses = play(arm, "no such clip") ? 1 : 0;
                    destroy(model(makeSimpleArm()));
                }
            };
            Harness h(backend);
            h.game.addScene<Shown>("shown").addScene<Level>("level").enableShadows();
            h.start("shown");
            h.frames(4);
            const Log &log = h.game.data<Log>();
            CHECK(log.fixed == 2);
            CHECK(log.updates == 1);
            CHECK(log.padPresses == 0);
            CHECK(h.application->resources().animatedModels.size() == 1);
            CHECK(h.application->resources().meshes.size() == 4); // the textured cube, and the three unit meshes of the warm-up (API-26)
            auto shown = h.application->readOutput();
            REQUIRE(shown.has_value());
            const std::size_t centre = (static_cast<std::size_t>(shown->height / 2) * shown->width + shown->width / 2) * 4;
            CHECK(shown->rgba[centre] > 80);                          // the red image
            CHECK(shown->rgba[centre + 1] < shown->rgba[centre] / 2); // not the white of the shape
            CHECK(h.application->device().validationErrorCount() == 0);
            CHECK(h.game.error().empty());
            h.game.detach();
            CHECK(h.application->resources().animatedModels.empty());
            CHECK(h.application->resources().meshes.empty());
            std::filesystem::remove(file);
        }
    }

    TEST_CASE("API-11 size, rotation and visibility are read and changed like the position")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Turned : Scene
            {
                void start() override
                {
                    const Entity box = cube();
                    CHECK(scaleOf(box) == Vec3{1.0f});
                    scale(box).y = 3.0;
                    CHECK(scaleOf(box) == Vec3{1.0f, 3.0f, 1.0f});
                    setScale(box, 2.0f);
                    CHECK(scaleOf(box) == Vec3{2.0f});
                    setRotation(box, {0.0f, 30.0f, 0.0f});
                    CHECK(rotationOf(box).y == doctest::Approx(30.0f).epsilon(0.001));
                    rotate(box, {0.0f, 15.0f, 0.0f});
                    CHECK(rotationOf(box).y == doctest::Approx(45.0f).epsilon(0.001));
                    CHECK(visibleOf(box));
                    setVisible(box, false);
                    CHECK_FALSE(visibleOf(box));
                    const Entity arm = model(makeSimpleArm());
                    setVisible(arm, false);
                    CHECK_FALSE(visibleOf(arm));
                    destroy(box);
                    CHECK(scaleOf(box) == Vec3{1.0f}); // gone : a warning, and nothing breaks
                    scale(box).x = 5.0;
                    setVisible(box, true);
                    data<Log>().updates = 1;
                }
            };
            Harness h(backend);
            h.game.addScene<Turned>("turned");
            h.start("turned");
            h.frames(2);
            CHECK(h.game.data<Log>().updates == 1);
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-12 beyond its distance an object casts no shadow; its own limit wins over the one of the scene")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Far : Scene
            {
                Entity close{}, away{}, own{}, off{};
                void start() override
                {
                    placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                    close = cube({.position = {0.0f, 0.0f, -5.0f}});
                    away = cube({.position = {0.0f, 0.0f, -50.0f}});
                    own = cube({.position = {1.0f, 0.0f, -50.0f}});
                    off = cube({.position = {1.0f, 0.0f, -5.0f}});
                    setCastShadows(off, false);
                    setShadowMaxDistance(20.0f);
                    setShadowMaxDistance(own, 80.0f);
                }
                void update(float) override
                {
                    if (data<Log>().updates++ == 2)
                        placeCamera({0.0f, 0.0f, -45.0f}, {0.0f, 0.0f, -60.0f});
                }
            };
            Harness h(backend);
            h.game.addScene<Far>("far").enableShadows();
            h.start("far");
            const auto *scene = static_cast<Far *>(h.game.scene());
            const auto casts = [&](Entity e) { return h.application->world().get(e, h.application->components().mesh)->castShadows; };
            h.frames(2);
            CHECK(casts(scene->close));
            CHECK_FALSE(casts(scene->away));
            CHECK(casts(scene->own));
            CHECK_FALSE(casts(scene->off));
            h.frames(2); // the camera moved to the far side
            CHECK_FALSE(casts(scene->close));
            CHECK(casts(scene->away));
            CHECK_FALSE(casts(scene->off)); // what was asked off stays off
            CHECK(h.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-08 update changing one coordinate leaves the others exact for the physics")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Half : Scene
            {
                Entity box{};
                void start() override { box = cube(); }
                void fixedUpdate(float) override
                {
                    const Position here = positionOf(box);
                    data<std::vector<double>>().push_back(here.x);
                    position(box).x += 1.0;
                }
                void update(float) override { position(box).y += 0.125; } // another coordinate than the physics moves
            };
            Harness h(backend);
            h.game.addScene<Half>("half").setPhysicsRate(10);
            h.start("half");
            h.frames(1);
            auto &exact = h.game.data<std::vector<double>>();
            exact.clear();
            h.frames(16, std::chrono::milliseconds(25));
            REQUIRE(exact.size() == 4);
            for (std::size_t i = 1; i < exact.size(); ++i)
                CHECK(exact[i] - exact[i - 1] == doctest::Approx(1.0));
        }
    }

    TEST_CASE("API-13 simpler meshes far from the camera, for the picture and for the shadow")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Trees : Scene
            {
                Entity tree{}, box{};
                void start() override
                {
                    placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                    sunLight({0.0f, -1.0f, 0.0f});
                    tree = model(makeSimpleArm(), {.position = {0.0f, 0.0f, -5.0f}});
                    box = cube({.position = {2.0f, 0.0f, -5.0f}});
                    CHECK(setLod(tree, {{mesh(makeSimpleArm()), 20.0f}, {mesh(makeSimpleArm()), 60.0f}}));
                    CHECK(setShadowLod(tree, {{mesh(makeSimpleArm()), 30.0f}}));
                    CHECK(setShadowLod(box, {{mesh(makeSimpleArm()), 30.0f}}));
                    CHECK_FALSE(setLod(box, {{mesh(makeSimpleArm()), 20.0f}}));                                  // not a model
                    CHECK_FALSE(setLod(tree, {{mesh(makeSimpleArm()), 20.0f}, {mesh(makeSimpleArm()), 10.0f}})); // order
                    CHECK(play(tree, animations(tree).front()).loop());
                }
                void update(float) override
                {
                    const int picture = data<Log>().updates++;
                    if (picture == 3)
                        placeCamera({0.0f, 0.0f, 40.0f}, {0.0f, 0.0f, 0.0f}); // 45 m
                    if (picture == 6)
                        placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                    if (picture == 9)
                    {
                        destroy(tree);
                        CHECK(setShadowLod(box, {}));
                    }
                }
            };
            Harness h(backend);
            h.game.addScene<Trees>("trees").addScene<Level>("level").enableShadows();
            h.start("trees");
            const auto *scene = static_cast<Trees *>(h.game.scene());
            const auto &types = h.application->components();
            const auto tree = [&] { return *h.application->world().get(scene->tree, types.animatedModel); };
            const auto box = [&] { return *h.application->world().get(scene->box, types.mesh); };
            auto &models = h.application->resources().animatedModels;
            CHECK(models.size() == 5); // the tree, its three levels, the one of the box
            h.frames(3);
            const auto near = tree().model;
            CHECK_FALSE(models.contains(tree().shadowModel));
            CHECK_FALSE(models.contains(box().shadowModel));
            h.frames(3);
            CHECK(tree().model != near);
            CHECK(models.contains(tree().model));
            CHECK(models.contains(tree().shadowModel));
            CHECK(models.contains(box().shadowModel));
            CHECK(h.application->animatedModel(tree().model)->current() == h.application->animatedModel(near)->current());
            h.frames(3);
            CHECK(tree().model == near);
            CHECK_FALSE(models.contains(tree().shadowModel));
            h.frames(3);
            CHECK(models.empty());
            CHECK_FALSE(models.contains(box().shadowModel));
            CHECK(h.game.error().empty());
            CHECK(h.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-13 the simpler mesh of a shadow casts where the object is")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Over : Scene
            {
                void start() override
                {
                    plane({.size = {14.0f, 1.0f, 14.0f}});
                    // A small cube whose shadow is cast by a wide plate : the dark area grows, beside the cube.
                    const Entity box = cube({.position = {3.0f, 2.0f, 0.0f}, .size = {0.5f, 0.5f, 0.5f}});
                    sunLight({-0.5f, -1.0f, 0.0f});
                    ambientLight(0.2f);
                    placeCamera({0.0f, 12.0f, 7.0f}, {0.0f, 0.0f, 0.0f});
                    if (data<Log>().fixed == 1)
                        CHECK(setShadowLod(box, {{mesh(makePlate(2.5f)), 1.0f}}));
                }
            };
            const auto picture = [&](int variant)
            {
                orosmo::core::ManualClock clock;
                auto settings = testSettings(backend, &clock);
                settings.width = settings.height = 128;
                Game game(settings);
                game.addScene<Over>("over").enableShadows();
                game.data<Log>().fixed = variant;
                auto created = app::Application::create(game.settings());
                REQUIRE(created.has_value());
                REQUIRE(game.attach(**created, "over").has_value());
                for (int i = 0; i < 4; ++i)
                    REQUIRE((*created)->frame().has_value());
                auto image = (*created)->readOutput();
                REQUIRE(image.has_value());
                CHECK((*created)->device().validationErrorCount() == 0);
                CHECK(game.error().empty());
                game.detach();
                return *image;
            };
            const auto small = picture(0);
            const auto wide = picture(1);
            std::size_t added = 0;
            std::size_t right = 0;
            for (std::size_t i = 0; i < wide.rgba.size(); i += 4)
                if (wide.rgba[i] + 20 < small.rgba[i])
                {
                    ++added;
                    right += (i / 4) % wide.width > wide.width / 2 ? 1u : 0u;
                }
            CHECK(added > 100);
            CHECK(right * 10 > added * 9); // where the cube is, not at the origin of the world
        }
    }

    TEST_CASE("API-14 a dedicated shadow is sharper than the ordinary one")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Post : Scene
            {
                void start() override
                {
                    plane({.size = {40.0f, 1.0f, 40.0f}});
                    const Entity post = cube({.position = {0.0f, 1.2f, 0.0f}, .size = {0.35f, 2.0f, 0.35f}});
                    sunLight({-0.8f, -1.0f, 0.0f});
                    ambientLight(0.2f);
                    placeCamera({0.0f, 9.0f, 6.0f}, {-0.5f, 0.0f, 0.0f});
                    if (data<Log>().fixed == 1)
                        setShadow(post, Shadow::Dedicated);
                }
            };
            std::uint32_t views = 0;
            const auto picture = [&](int variant, bool shadows)
            {
                orosmo::core::ManualClock clock;
                auto settings = testSettings(backend, &clock);
                settings.width = settings.height = 256;
                Game game(settings);
                game.addScene<Post>("post");
                if (shadows)
                    game.enableShadows(ShadowQuality::Low); // coarse cascades
                game.data<Log>().fixed = variant;
                auto created = app::Application::create(game.settings());
                REQUIRE(created.has_value());
                REQUIRE(game.attach(**created, "post").has_value());
                for (int i = 0; i < 4; ++i)
                    REQUIRE((*created)->frame().has_value());
                auto image = (*created)->readOutput();
                REQUIRE(image.has_value());
                if (shadows)
                    views = (*created)->shadows()->stats().dedicatedViews;
                CHECK((*created)->device().validationErrorCount() == 0);
                CHECK(game.error().empty());
                game.detach();
                return *image;
            };
            const auto lit = picture(0, false);
            const auto ordinary = picture(0, true);
            CHECK(views == 0);
            const auto dedicated = picture(1, true);
            CHECK(views == 1);
            // How dark each pixel became : a sharp shadow is mostly full or nothing, a coarse one mostly in between.
            const auto measure = [&](const orosmo::renderer::Image &image)
            {
                int darkest = 1;
                for (std::size_t i = 0; i < image.rgba.size(); i += 4)
                    darkest = std::max(darkest, lit.rgba[i] - image.rgba[i]);
                std::pair<std::size_t, std::size_t> seen{0, 0}; // full, partial
                for (std::size_t i = 0; i < image.rgba.size(); i += 4)
                {
                    const int lost = lit.rgba[i] - image.rgba[i];
                    if (lost * 10 > darkest * 8)
                        ++seen.first;
                    else if (lost * 10 > darkest * 2)
                        ++seen.second;
                }
                return seen;
            };
            const auto [fullOrdinary, partialOrdinary] = measure(ordinary);
            const auto [full, partial] = measure(dedicated);
            CAPTURE(fullOrdinary);
            CAPTURE(partialOrdinary);
            CAPTURE(full);
            CAPTURE(partial);
            CHECK(full > 100);
            CHECK(partial * fullOrdinary < partialOrdinary * full);
            std::size_t changed = 0;
            for (std::size_t i = 0; i < dedicated.rgba.size(); i += 4)
                changed += std::abs(dedicated.rgba[i] - ordinary.rgba[i]) > 20 ? 1u : 0u;
            CHECK(changed > 25);
        }
    }

    TEST_CASE("API-14 many dedicated shadows : those without room keep the ordinary one ; importances")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Many : Scene
            {
                Entity first{}, arm{};
                void start() override
                {
                    placeCamera({0.0f, 14.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
                    plane({.size = {30.0f, 1.0f, 30.0f}});
                    sunLight({-0.5f, -1.0f, 0.0f});
                    ambientLight(0.2f);
                    for (int i = 0; i < 20; ++i)
                    {
                        const Entity box =
                            cube({.position = {static_cast<float>(i % 5) * 2.5f - 5.0f, 1.0f, static_cast<float>(i / 5) * 2.5f - 3.75f},
                                  .size = {1.0f, 0.4f, 1.0f}});
                        if (i == 0)
                            first = box;
                        if (data<Log>().fixed == 1)
                            setShadow(box, Shadow::Dedicated);
                    }
                    if (data<Log>().fixed == 2)
                    {
                        arm = model(makeSimpleArm(), {.position = {0.0f, 0.0f, 4.0f}});
                        setShadowImportance(arm, ShadowImportance::Hero);
                        setShadowImportance(first, ShadowImportance::Minor); // about 15.7 m away
                    }
                }
                void update(float) override
                {
                    const int picture = data<Log>().updates++;
                    if (data<Log>().fixed != 2)
                        return;
                    if (picture == 3)
                        placeCamera({-5.0f, 6.0f, 0.0f}, {-5.0f, 0.0f, -3.75f}); // near the first cube
                    if (picture == 6)
                    {
                        setShadowImportance(arm, ShadowImportance::Normal);
                        destroy(first);
                    }
                    if (picture == 9)
                    {
                        setShadow(arm, Shadow::Dedicated);
                        setScale(arm, 0.0f); // nothing to frame : the pictures go on
                    }
                }
            };
            const auto picture = [&](int variant)
            {
                orosmo::core::ManualClock clock;
                auto settings = testSettings(backend, &clock);
                settings.width = settings.height = 256;
                Game game(settings);
                game.addScene<Many>("many").enableShadows(ShadowQuality::Low); // an atlas with room for 14 dedicated shadows
                game.data<Log>().fixed = variant;
                auto created = app::Application::create(game.settings());
                REQUIRE(created.has_value());
                REQUIRE(game.attach(**created, "many").has_value());
                for (int i = 0; i < 4; ++i)
                    REQUIRE((*created)->frame().has_value());
                auto image = (*created)->readOutput();
                REQUIRE(image.has_value());
                const auto &stats = (*created)->shadows()->stats();
                CHECK(stats.dedicatedViews + stats.dedicatedDropped == (variant == 1 ? 20u : 0u));
                if (variant == 1)
                {
                    CHECK(stats.dedicatedViews > 8);
                    CHECK(stats.dedicatedDropped > 0);
                }
                CHECK((*created)->device().validationErrorCount() == 0);
                CHECK(game.error().empty());
                game.detach();
                return *image;
            };
            const auto ordinary = picture(0);
            const auto dedicated = picture(1);
            // Every shadow of the ordinary picture is still there (a dropped object keeps it) : dark pixels stay dark nearby.
            const auto dark = [](const orosmo::renderer::Image &image, int x, int y)
            { return image.rgba[(static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4] < 60; };
            std::size_t all = 0, kept = 0;
            for (int y = 4; y < 252; ++y)
                for (int x = 4; x < 252; ++x)
                {
                    if (!dark(ordinary, x, y))
                        continue;
                    ++all;
                    bool near = false;
                    for (int dy = -4; dy <= 4 && !near; ++dy)
                        for (int dx = -4; dx <= 4 && !near; ++dx)
                            near = dark(dedicated, x + dx, y + dy);
                    kept += near ? 1u : 0u;
                }
            CAPTURE(all);
            CAPTURE(kept);
            CHECK(all > 200);
            CHECK(kept * 10 > all * 9);

            Harness h(backend);
            h.game.addScene<Many>("many").enableShadows();
            h.game.data<Log>().fixed = 2;
            h.start("many");
            const auto *scene = static_cast<Many *>(h.game.scene());
            const auto &types = h.application->components();
            const auto box = [&] { return *h.application->world().get(scene->first, types.mesh); };
            const auto arm = [&] { return *h.application->world().get(scene->arm, types.animatedModel); };
            h.frames(2);
            CHECK(arm().dedicatedRadius > 0.0f);
            CHECK(box().dedicatedRadius == 0.0f);
            CHECK_FALSE(box().castShadows); // Minor, beyond 15 m
            CHECK(h.application->shadows()->stats().dedicatedViews == 1);
            h.frames(3);
            CHECK(box().castShadows);
            h.frames(3);
            CHECK(arm().dedicatedRadius == 0.0f);
            CHECK(h.application->shadows()->stats().dedicatedViews == 0);
            h.frames(3);
            CHECK(arm().dedicatedRadius > 0.0f);
            CHECK(h.application->shadows()->stats().dedicatedViews == 0);
            CHECK(h.application->device().validationErrorCount() == 0);
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-14 two resolutions for one light : fine for what does not move, coarse for the rest, both seen")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            struct Both : Scene
            {
                void start() override
                {
                    plane({.size = {14.0f, 1.0f, 14.0f}});
                    const Entity fixed = cube({.position = {-3.0f, 1.5f, 0.0f}, .size = {1.5f, 0.3f, 1.5f}});
                    const Entity moving = cube({.position = {3.0f, 1.5f, 0.0f}, .size = {1.5f, 0.3f, 1.5f}});
                    setRotation(fixed, {0.0f, 30.0f, 0.0f});
                    setRotation(moving, {0.0f, 30.0f, 0.0f});
                    setStatic(fixed);
                    const Entity sun = sunLight({-0.5f, -1.0f, 0.0f});
                    ambientLight(0.2f);
                    placeCamera({0.0f, 11.0f, 7.0f}, {0.0f, 0.0f, 0.0f});
                    setShadowResolution(sun, {.fixed = 1024, .moving = static_cast<std::uint32_t>(data<Log>().fixed)});
                }
            };
            orosmo::renderer::ShadowStats stats;
            const auto picture = [&](int moving, bool shadows)
            {
                orosmo::core::ManualClock clock;
                auto settings = testSettings(backend, &clock);
                settings.width = settings.height = 256;
                Game game(settings);
                game.addScene<Both>("both");
                if (shadows)
                    game.enableShadows();
                game.data<Log>().fixed = moving;
                auto created = app::Application::create(game.settings());
                REQUIRE(created.has_value());
                REQUIRE(game.attach(**created, "both").has_value());
                for (int i = 0; i < 12; ++i)
                    REQUIRE((*created)->frame().has_value());
                auto image = (*created)->readOutput();
                REQUIRE(image.has_value());
                if (shadows)
                    stats = (*created)->shadows()->stats();
                CHECK((*created)->device().validationErrorCount() == 0);
                CHECK(game.error().empty());
                game.detach();
                return *image;
            };
            const auto lit = picture(64, false);
            const auto fine = picture(1024, true);
            const auto coarse = picture(64, true);
            CHECK(stats.views == 8); // four cascades, two pictures each
            CHECK(stats.dropped == 0);
            CHECK(stats.staticRedraws == 0);                                        // nothing moves : the fine picture is kept
            std::array<std::size_t, 2> changed{}, shadowedFine{}, shadowedCoarse{}; // left : fixed ; right : moving
            for (std::size_t i = 0; i < coarse.rgba.size(); i += 4)
            {
                const std::size_t side = (i / 4) % coarse.width < coarse.width / 2 ? 0 : 1;
                changed[side] += std::abs(coarse.rgba[i] - fine.rgba[i]) > 20 ? 1u : 0u;
                shadowedFine[side] += fine.rgba[i] + 20 < lit.rgba[i] ? 1u : 0u;
                shadowedCoarse[side] += coarse.rgba[i] + 20 < lit.rgba[i] ? 1u : 0u;
            }
            CAPTURE(changed[0]);
            CAPTURE(changed[1]);
            CHECK(shadowedFine[0] > 100);
            CHECK(shadowedFine[1] > 100);
            CHECK(shadowedCoarse[0] > 100);
            CHECK(shadowedCoarse[1] > 100); // coarse, but still there
            CHECK(changed[0] < 20);         // the fine picture of the fixed one did not change
            CHECK(changed[1] > 50);         // the coarse one of the moving one did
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

    TEST_CASE("API-02 services run beside the game on their own thread; scene threads end before stop()")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            std::atomic<int> starts{0};
            std::atomic<int> stops{0};
            {
                Harness h(backend);
                h.game.addScene<Threaded>("threaded").addScene<Level>("level");
                h.game.addService<Listener>(&starts, &stops);
                h.game.addService<Listener>(&starts, &stops); // several of one type are fine
                CHECK(starts == 0);                           // nothing runs before the game does
                h.start("threaded");
                CHECK(eventually([&] { return starts == 2; }));
                CHECK(eventually(
                    [&]
                    {
                        const FromService got = h.game.read<FromService>();
                        return got.scene == "threaded" && got.seen == 7;
                    }));
                h.frames(2);
                CHECK(eventually([&] { return static_cast<Threaded *>(h.game.scene())->ticks > 0; })); // `every` has run
                h.game.detach();
                CHECK(stops == 2);
                Log &log = h.game.data<Log>();
                CHECK(log.events == std::vector<std::string>{"threads ended before stop"});
                CHECK(log.fixed > 0); // `every` ran
            }
            CHECK(starts == 2);
        }
    }

    TEST_CASE("API-02 a monitor outlives scene changes, sees the current scene, and its objects stay")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.addScene<Menu>("menu").addScene<Level>("level").addMonitor<Watch>();
            h.start("menu");
            Log &log = h.game.data<Log>();
            h.frames(1);
            CHECK(log.events.back() == "watch:menu");
            h.game.simulateKey(Key::Enter, true);
            h.frames(2);
            CHECK(log.events.back() == "watch:level:level"); // the cube of the monitor survived the change
            CHECK(h.application->world().entityCount() == 3);
            h.game.detach();
            CHECK(log.events.back() == "watch.stop");
            CHECK(h.application->world().entityCount() == 0);
            CHECK(h.application->resources().meshes.empty());
            CHECK(h.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-02 random colours differ, repeat with the same seed, and an overlay is drawn above the view")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            static std::vector<float> colours; // test only : read after the scene is gone
            struct Colours : Scene
            {
                void start() override
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        const Color c = Color::random();
                        colours.insert(colours.end(), {c.r, c.g, c.b});
                    }
                }
            };
            const auto draw = [&](std::uint64_t seed)
            {
                colours.clear();
                Harness h(backend);
                h.game.addScene<Colours>("colours").setRandomSeed(seed);
                h.start("colours");
                return colours;
            };
            const auto first = draw(5);
            CHECK(first == draw(5));
            CHECK(first != draw(6));
            CHECK(std::vector<float>(first.begin(), first.begin() + 3) != std::vector<float>(first.begin() + 3, first.begin() + 6));

            Harness h(backend);
            auto settings = h.game.settings();
            settings.ui = true;
            auto created = app::Application::create(settings);
            REQUIRE(created.has_value());
            h.application = std::move(*created);
            auto layer = h.application->addOverlay();
            auto second = h.application->addOverlay();
            REQUIRE(layer.has_value());
            REQUIRE(second.has_value());
            REQUIRE(h.application->overlayUi(*layer) != nullptr);
            h.application->overlayUi(*layer)->setRoot(std::make_unique<orosmo::ui::Button>("above"));
            h.frames(2);
            CHECK(h.application->removeOverlay(*layer)); // the first of two : the other one is left as it was
            CHECK_FALSE(h.application->removeOverlay(*layer));
            CHECK(h.application->overlayUi(*second) != nullptr);
            h.frames(1);
            h.frames(1);
            CHECK(h.application->device().validationErrorCount() == 0);
        }
    }
}

namespace
{
// A scene that does what the test says.
struct Probe;
struct Hooks
{
    std::function<void(Probe &)> start;
    std::function<void(Probe &)> update;
    std::function<void(Probe &)> fixed;
};
struct Probe : Scene
{
    using Scene::ambientLight;
    using Scene::app;
    using Scene::bind;
    using Scene::changeScene;
    using Scene::cube;
    using Scene::data;
    using Scene::destroy;
    using Scene::exists;
    using Scene::group;
    using Scene::held;
    using Scene::loadGroup;
    using Scene::model;
    using Scene::object;
    using Scene::onMainThread;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::play;
    using Scene::playingSounds;
    using Scene::playSoundOn;
    using Scene::position;
    using Scene::positionOf;
    using Scene::scale;
    using Scene::scaleOf;
    using Scene::setCastShadows;
    using Scene::setLod;
    using Scene::setPhysicsRate;
    using Scene::setPosition;
    using Scene::setRotation;
    using Scene::setScale;
    using Scene::setShadow;
    using Scene::setShadowImportance;
    using Scene::setShadowMaxDistance;
    using Scene::setShadowResolution;
    using Scene::setSoundsAfterDestroy;
    using Scene::setStatic;
    using Scene::setVisible;
    using Scene::sphere;
    using Scene::startThread;
    using Scene::sunLight;
    using Scene::teleport;
    using Scene::visibleOf;
    void start() override { run(data<Hooks>().start); }
    void update(float) override { run(data<Hooks>().update); }
    void fixedUpdate(float) override { run(data<Hooks>().fixed); }
    void run(const std::function<void(Probe &)> &hook)
    {
        if (hook)
            hook(*this);
    }
};

bool casts(app::Application &application, Entity entity)
{
    const auto &world = std::as_const(application.world());
    if (const auto *shape = world.get(entity, application.components().mesh))
        return shape->castShadows;
    const auto *animated = world.get(entity, application.components().animatedModel);
    return animated != nullptr && animated->castShadows;
}

// One box drawn by `nodes` nodes of a model, side by side : the geometry is shared.
orosmo::assets::Model makeRepeated(int nodes)
{
    namespace as = orosmo::assets;
    as::Model model = makeSimpleArm();
    model.skins.clear();
    model.animations.clear();
    model.meshes[0].primitives[0].joints.clear();
    model.meshes[0].primitives[0].weights.clear();
    model.nodes.assign(static_cast<std::size_t>(nodes), {});
    model.scenes[0].roots.clear();
    for (int i = 0; i < nodes; ++i)
    {
        model.nodes[static_cast<std::size_t>(i)].mesh = 0;
        model.nodes[static_cast<std::size_t>(i)].translation = {static_cast<float>(2 * i - 1), 0.0f, 0.0f};
        model.scenes[0].roots.push_back(i);
    }
    return model;
}
} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API review: distances are measured from the camera and the places of the picture being drawn")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity camera{}, far{}, parent{}, child{};
            Hooks &hooks = h.game.data<Hooks>();
            hooks.start = [&](Probe &s)
            {
                camera = s.app().spawn(app::CameraComponent{});
                far = s.cube({.position = {100.0f, 0.0f, -5.0f}});
                s.setShadowMaxDistance(far, 20.0f);
                parent = s.cube({.position = {300.0f, 0.0f, 0.0f}});
                child = s.cube();
                REQUIRE(s.app().world().setParent(child, parent).has_value());
                s.setShadowMaxDistance(child, 20.0f);
            };
            // The camera of the scene moves in `update` : the same picture is measured from there.
            hooks.update = [&](Probe &s) { s.position(camera) = {100.0, 0.0, 0.0}; };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(1);
            CHECK(casts(*h.application, far));
            CHECK_FALSE(casts(*h.application, child)); // 200 m away through its parent, though its own place is the origin
        }
    }

    TEST_CASE("API review: a game detached from an update or a fixed step lets the picture end")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            for (const bool fromFixed : {false, true})
            {
                CAPTURE(fromFixed);
                Harness h(backend);
                bool asked = false;
                const auto leave = [&](Probe &)
                {
                    if (!asked)
                    {
                        asked = true;
                        h.game.detach(); // the scene is gone from here on
                    }
                };
                (fromFixed ? h.game.data<Hooks>().fixed : h.game.data<Hooks>().update) = leave;
                h.game.addScene<Probe>("probe");
                h.start("probe");
                h.frames(3);
                CHECK(asked);
                CHECK(h.game.scene() == nullptr);
                CHECK(h.game.error().empty());
            }
        }
    }

    TEST_CASE("API review: after a detach from a fixed step, the same application takes a game again (G647)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            // 0 : the same game, before any other frame ; 1 : the same game, one frame later ; 2 : another game, one frame
            // later ; 3 : another game, the first one being destroyed.
            for (const int again : {0, 1, 2, 3})
            {
                CAPTURE(again);
                orosmo::core::ManualClock clock;
                auto created = app::Application::create(testSettings(backend, &clock));
                REQUIRE(created.has_value());
                app::Application &application = **created;
                const auto frames = [&](int count)
                {
                    for (int i = 0; i < count; ++i)
                    {
                        clock.advance(std::chrono::microseconds(16667));
                        REQUIRE(application.frame().has_value());
                    }
                };
                auto first = std::make_unique<Game>(testSettings(backend, &clock));
                bool asked = false;
                first->data<Hooks>().fixed = [&](Probe &)
                {
                    if (!asked)
                    {
                        asked = true;
                        first->detach();
                    }
                };
                first->addScene<Probe>("probe");
                first->addScene<Level>("level");
                REQUIRE(first->attach(application, "probe").has_value());
                frames(3);
                REQUIRE(asked);
                Game other(testSettings(backend, &clock));
                other.addScene<Level>("level");
                if (again == 3)
                    first.reset();
                if (again == 1)
                    frames(1);
                Game &game = again < 2 ? *first : other;
                const auto attached = game.attach(application, "level");
                INFO((attached ? std::string() : attached.error().message));
                REQUIRE(attached.has_value());
                frames(1);
                game.data<Log>() = {};
                frames(2);
                CHECK(game.data<Log>().fixed == 2); // one fixed system, and it is the new one
                game.detach();
            }
        }
    }

    TEST_CASE("API review: what update writes on purpose stays, even equal to what is shown ; teleport keeps the scale axis by axis")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Entity put{}, grown{};
            int steps = 0;
            bool write = false, wrote = false, checked = false;
            double written = 0.0;
            int expectedSteps = 0;
            Hooks &hooks = h.game.data<Hooks>();
            hooks.start = [&](Probe &s)
            {
                put = s.cube();
                grown = s.cube();
            };
            hooks.fixed = [&](Probe &s)
            {
                if (wrote && !checked)
                {
                    checked = true;
                    CHECK(s.positionOf(put).x == written);
                    CHECK(s.scaleOf(grown).x == doctest::Approx(static_cast<float>(1 + expectedSteps)));
                    CHECK(s.scaleOf(grown).y == doctest::Approx(9.0f));
                }
                ++steps;
                s.position(put).x += 2.0;
                s.scale(grown) = {1.0 + steps, 1.0 + steps, 1.0 + steps};
            };
            hooks.update = [&](Probe &s)
            {
                if (!write || wrote || s.positionOf(put).x >= 2.0 * steps) // wait for a place in between
                    return;
                wrote = true;
                written = s.positionOf(put).x;
                expectedSteps = steps;
                s.setPosition(put, s.positionOf(put));
                s.scale(grown).y = 9.0;
                s.teleport(grown, {5.0, 0.0, 0.0});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(4, std::chrono::milliseconds(25));
            write = true;
            h.frames(8, std::chrono::milliseconds(25));
            REQUIRE(wrote);
            CHECK(checked);
        }
    }

    TEST_CASE("API review: a level of detail without the clip played does not go on with the previous one ; ANIM-07 : it takes the clip of "
              "the model")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Entity tree{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                tree = s.model(makeSimpleArm(), {.position = {0.0f, 0.0f, -5.0f}});
                orosmo::assets::Model simple = makeSimpleArm();
                simple.animations.resize(1); // "bend" only
                CHECK(s.setLod(tree, {{mesh(std::move(simple)), 2.0f}}));
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            Probe &scene = *static_cast<Probe *>(h.game.scene());
            const auto shown = [&]
            {
                const auto *component = std::as_const(h.application->world()).get(tree, h.application->components().animatedModel);
                REQUIRE(component != nullptr);
                return h.application->animatedModel(component->model);
            };
            CHECK(scene.play(tree, "bend").loop());
            h.frames(2);
            CHECK(shown()->current() == "bend");
            CHECK(scene.play(tree, "twist").loop());
            h.frames(2);
            // ANIM-07 : the level has the same bones ; it plays the model's own "twist" (before : it rested).
            CHECK(shown()->current() == "twist");
            CHECK(shown()->clips().size() == 2);
            CHECK(scene.play(tree, "bend").loop());
            h.frames(1);
            CHECK(shown()->current() == "bend");
        }
    }

    TEST_CASE("API review: a geometry shared by two nodes of a model casts a shadow from each")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            const auto drawn = [&](int nodes)
            {
                Harness h(backend);
                h.game.enableShadows(ShadowQuality::Low);
                h.game.data<Hooks>().start = [nodes](Probe &s)
                {
                    s.sunLight({-0.2f, -1.0f, -0.1f});
                    s.model(makeRepeated(nodes), {.position = {0.0f, 0.0f, -5.0f}});
                };
                h.game.addScene<Probe>("probe");
                h.start("probe");
                h.frames(1); // the first picture draws every view
                return h.application->shadows()->stats().casterInstances;
            };
            const auto one = drawn(1);
            CHECK(one > 0);
            CHECK(drawn(2) == 2 * one);
        }
    }

    TEST_CASE("API review: physics rate refused from a thread of its own ; a request of a starting scene waits for the next picture")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.setStrictThreads(false);
            const auto done = std::make_shared<std::atomic<bool>>(false);
            bool ran = false;
            Hooks &hooks = h.game.data<Hooks>();
            hooks.start = [&](Probe &s)
            {
                if (h.game.sceneName() == "second")
                    s.onMainThread([&ran] { ran = true; });
            };
            h.game.addScene<Probe>("first").addScene<Probe>("second");
            h.start("first");
            Probe &scene = *static_cast<Probe *>(h.game.scene());
            scene.startThread(
                [done, &scene](const StopSignal &)
                {
                    scene.setPhysicsRate(30);
                    *done = true;
                });
            REQUIRE(eventually([&] { return done->load(); }));
            h.frames(2);
            CHECK(h.application->simulation().stepSeconds() == doctest::Approx(1.0 / 60.0));
            scene.setPhysicsRate(30); // the main thread may
            h.frames(1);
            CHECK(h.application->simulation().stepSeconds() == doctest::Approx(1.0 / 30.0));
            scene.changeScene("second");
            h.frames(1);
            CHECK(h.game.sceneName() == "second");
            CHECK_FALSE(ran);
            h.frames(1);
            CHECK(ran);
        }
    }

    TEST_CASE("API review: shadow distance 0 of an object, casting choice of a model and resolutions are kept as asked")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low).setShadowMaxDistance(20.0f);
            Entity unlimited{}, common{}, normal{}, quiet{}, sun{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                unlimited = s.cube({.position = {0.0f, 0.0f, -50.0f}});
                common = s.cube({.position = {2.0f, 0.0f, -50.0f}});
                normal = s.cube({.position = {4.0f, 0.0f, -50.0f}});
                s.setShadowMaxDistance(unlimited, 0.0f);
                s.setShadowMaxDistance(normal, 0.0f);
                s.setShadowImportance(normal, ShadowImportance::Normal); // no distance of its own any more
                quiet = s.model(makeSimpleArm(), {.position = {0.0f, 0.0f, -5.0f}});
                s.app().world().get(quiet, s.app().components().animatedModel)->castShadows = false;
                s.setShadowMaxDistance(quiet, 100.0f);
                sun = s.sunLight({-0.2f, -1.0f, -0.1f});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(2);
            CHECK(casts(*h.application, unlimited));
            CHECK_FALSE(casts(*h.application, common));
            CHECK_FALSE(casts(*h.application, normal));
            CHECK_FALSE(casts(*h.application, quiet));

            Probe &scene = *static_cast<Probe *>(h.game.scene());
            const auto light = [&] { return std::as_const(h.application->world()).get(sun, h.application->components().light); };
            scene.setShadowResolution(sun, 300);
            CHECK(light()->shadowResolution == 256);
            scene.setShadowResolution(sun, 512);
            CHECK(light()->shadowResolution == 512);
            scene.setShadowResolution(sun, 0);
            CHECK(light()->shadowResolution == 0);
            scene.setShadowResolution(sun, {.fixed = 3000, .moving = 10});
            CHECK(light()->shadowResolution == 2048);
            CHECK(light()->shadowMovingResolution == 64);
        }
    }

    TEST_CASE("API review: without enableShadows, attach keeps the shadow settings of the application it is given")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            orosmo::core::ManualClock clock;
            app::ApplicationSettings settings = testSettings(backend, &clock);
            settings.shadows = true;
            Game game(settings);
            game.addScene<Probe>("probe");
            auto created = app::Application::create(settings);
            REQUIRE(created.has_value());
            auto wanted = (*created)->shadows()->settings();
            wanted.maxDistance = 33.0f;
            REQUIRE((*created)->shadows()->setSettings(wanted).has_value());
            REQUIRE(game.attach(**created, "probe").has_value());
            CHECK((*created)->shadows()->settings().maxDistance == doctest::Approx(33.0f));
            game.detach();
        }
    }
}

namespace
{
// A monitor that makes one model, for a scene to hang on one of its own objects.
struct Hanger : Monitor
{
    void start() override { data<Entity>() = model(makeSimpleArm()); }
};

// A monitor that counts its fixed steps.
struct Stepping : Monitor
{
    void fixedUpdate(float) override { ++data<Log>().fixed; }
};
} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API review: destroying a parent frees what is kept for all that hangs on it, sounds included")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            const tests::TempDir directory("simple_destroy");
            orosmo::renderer::Image red;
            red.width = red.height = 4;
            red.rgba.assign(4 * 16, 255);
            const std::filesystem::path image = directory.path / "texture.png";
            REQUIRE(orosmo::renderer::savePng(red, image).has_value());
            const std::filesystem::path tone = directory.path / "tone.wav";
            tests::writeConstantWav(tone, 0.5f);

            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity parent{}, child{}, grandchild{};
            std::size_t meshes = 0, models = 0;
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.sunLight({-0.2f, -1.0f, -0.1f});
                parent = s.cube();
                meshes = s.app().resources().meshes.size();
                models = s.app().resources().animatedModels.size(); // the one of the monitor
                child = s.model(makeSimpleArm());
                CHECK(s.setLod(child, {{mesh(makeSimpleArm()), 20.0f}}));
                grandchild = s.cube({.texture = image.string()});
                s.setShadowMaxDistance(grandchild, 5.0f);
                orosmo::scene::World &world = s.app().world();
                REQUIRE(world.setParent(child, parent).has_value());
                REQUIRE(world.setParent(grandchild, child).has_value());
                REQUIRE(world.setParent(s.data<Entity>(), child).has_value()); // the object of the monitor hangs there too
                s.setSoundsAfterDestroy(grandchild, {.keep = false});
                CHECK(s.playSoundOn(tone.string(), grandchild, {.loop = true}).playing());
                CHECK(s.playSoundOn(tone.string(), child, {.loop = true}).playing()); // default : goes on
            };
            h.game.addMonitor<Hanger>();
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(2);
            CHECK(models == 1);
            CHECK(h.application->resources().animatedModels.size() == 3); // monitor, child, its level
            CHECK(h.application->resources().meshes.size() == meshes + 1);
            Probe &scene = *static_cast<Probe *>(h.game.scene());
            scene.destroy(parent);
            CHECK_FALSE(h.application->world().alive(grandchild));
            CHECK(h.application->resources().animatedModels.size() == 0);
            CHECK(h.application->resources().meshes.size() == meshes); // the textured one is gone
            h.frames(2);
            CHECK(scene.playingSounds().size() == 1); // the grandchild asked for silence
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API review: bind is refused from a thread of its own")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.setStrictThreads(false);
            h.game.actions().add("jump", {Key::Enter});
            h.game.addScene<Probe>("probe");
            h.start("probe");
            Probe &scene = *static_cast<Probe *>(h.game.scene());
            const auto done = std::make_shared<std::atomic<bool>>(false);
            scene.startThread(
                [done, &scene](const StopSignal &)
                {
                    scene.bind("jump", {Key::Space});
                    *done = true;
                });
            REQUIRE(eventually([&] { return done->load(); }));
            h.game.simulateKey(Key::Space, true);
            h.frames(2);
            CHECK_FALSE(scene.held("jump"));
            h.game.simulateKey(Key::Enter, true);
            h.frames(2);
            CHECK(scene.held("jump")); // the keys are still those of the game
        }
    }

    TEST_CASE("API review: a scene change frees what a monitor keeps about its objects hung on the scene")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                if (h.game.sceneName() == "first")
                    REQUIRE(s.app().world().setParent(s.data<Entity>(), s.cube()).has_value());
            };
            h.game.addMonitor<Hanger>();
            h.game.addScene<Probe>("first").addScene<Probe>("second");
            h.start("first");
            h.frames(1);
            CHECK(h.application->resources().animatedModels.size() == 1);
            static_cast<Probe *>(h.game.scene())->changeScene("second");
            h.frames(1);
            CHECK(h.game.sceneName() == "second");
            CHECK(h.application->resources().animatedModels.size() == 0);
            CHECK(h.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API review: a game moved to another application from a fixed step ends that step")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            std::unique_ptr<app::Application> second; // outlives the harness, which detaches
            Harness h(backend);
            auto created = app::Application::create(h.game.settings());
            REQUIRE(created.has_value());
            second = std::move(*created);
            int atMove = -1;
            h.game.data<Hooks>().fixed = [&](Probe &)
            {
                if (atMove >= 0)
                    return;
                atMove = h.game.data<Log>().fixed;
                h.game.detach(); // the scene is gone from here on
                REQUIRE(h.game.attach(*second, "probe").has_value());
            };
            h.game.addMonitor<Stepping>();
            h.game.addScene<Probe>("probe");
            h.start("probe");
            for (int i = 0; i < 3 && atMove < 0; ++i)
                h.frames(1);
            REQUIRE(atMove >= 0);
            CHECK(h.game.data<Log>().fixed == atMove); // no step of the first application reaches the monitors of the second
            h.game.detach();
        }
    }

    TEST_CASE("API review: castShadows written by the game stays under a shadow distance")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low).setShadowMaxDistance(20.0f);
            Entity box{}, arm{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                box = s.cube({.position = {0.0f, 0.0f, -5.0f}});
                arm = s.model(makeSimpleArm(), {.position = {1.0f, 0.0f, -5.0f}});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(2);
            const auto write = [&](bool value)
            {
                orosmo::scene::World &world = h.application->world();
                world.get(box, h.application->components().mesh)->castShadows = value;
                world.get(arm, h.application->components().animatedModel)->castShadows = value;
            };
            for (const bool value : {false, true})
            {
                CAPTURE(value);
                write(value);
                h.frames(2);
                CHECK(casts(*h.application, box) == value);
                CHECK(casts(*h.application, arm) == value);
            }
            Probe &scene = *static_cast<Probe *>(h.game.scene());
            scene.placeCamera({0.0f, 0.0f, 100.0f}, {0.0f, 0.0f, 0.0f}); // hidden by the distance, then back
            h.frames(2);
            CHECK_FALSE(casts(*h.application, box));
            scene.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
            h.frames(2);
            CHECK(casts(*h.application, box));
        }
    }

    TEST_CASE("API review: a dedicated shadow frames all of an object stretched by its parent then turned")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.sunLight({-0.2f, -1.0f, -0.1f});
                s.placeCamera({0.0f, 6.0f, 8.0f}, {0.0f, 0.0f, 0.0f});
                const Entity parent = s.cube();
                s.setScale(parent, Vec3{4.0f, 1.0f, 1.0f});
                const Entity child = s.cube();
                s.setRotation(child, {0.0f, 0.0f, 45.0f});
                REQUIRE(s.app().world().setParent(child, parent).has_value());
                s.setShadow(child, Shadow::Dedicated);
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(2);
            const auto &data = h.application->shadows()->gpuData();
            REQUIRE(data.atlas.w == 1.0f);
            const float side = data.dedicated[0].params.x * static_cast<float>(h.application->shadows()->settings().dedicatedResolution);
            CHECK(side >= 2.0f * 4.0f * std::sqrt(0.75f)); // the sphere of a unit cube, stretched four times
        }
    }

    TEST_CASE("API review: setLod copes with the base model taken away by the program")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Entity tree{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                tree = s.model(makeSimpleArm(), {.position = {0.0f, 0.0f, -5.0f}});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            Probe &scene = *static_cast<Probe *>(h.game.scene());
            const auto base = std::as_const(h.application->world()).get(tree, h.application->components().animatedModel)->model;
            CHECK(scene.setLod(tree, {{mesh(makeSimpleArm()), 2.0f}}));
            h.frames(2); // the level is shown
            CHECK(h.application->resources().animatedModels.remove(base));
            CHECK(scene.setLod(tree, {}));
            h.frames(1);
        }
    }
}

// ── API-16 : chained setters and shadow flags ; API-17 : groups ──────────────
namespace
{
const app::MeshRenderer *shapeOf(Harness &h, Entity entity)
{
    return std::as_const(h.application->world()).get(entity, h.application->components().mesh);
}
const app::LightComponent *lightOf(Harness &h, Entity entity)
{
    return std::as_const(h.application->world()).get(entity, h.application->components().light);
}
} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-16 chained setters change the object and give it back ; shadow flags name only what changes")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity ball{}, ground{}, wall{}, sun{}, hero{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                ball = s.sphere({.position = {0.0f, 4.0f, 0.0f}}).setShadow(Shadow::Dynamic | Shadow::Receive);
                ground = s.plane({.size = {12.0f, 1.0f, 12.0f}}).setShadow(Shadow::Static);
                wall = s.cube({.position = {3.0f, 0.0f, 0.0f}}).setShadow(Shadow::Static | Shadow::NoCast);
                hero = s.cube({.position = {-3.0f, 0.0f, 0.0f}}).setShadow(Shadow::Hero).setPosition({-3.0, 1.0, 0.0}).setScale(2.0f);
                sun = s.sunLight({-0.5f, -0.8f, -0.4f}).setShadow(Shadow::Cached).setShadowResolution(2048).setShadowPriority(7);
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(1);
            CHECK(shapeOf(h, ball)->castShadows); // a sphere casts by default : not named, not changed
            CHECK_FALSE(shapeOf(h, ball)->staticShadow);
            CHECK_FALSE(shapeOf(h, ground)->castShadows); // a plane does not, and `Static` alone leaves it so
            CHECK(shapeOf(h, ground)->staticShadow);
            CHECK_FALSE(shapeOf(h, wall)->castShadows);
            CHECK(shapeOf(h, wall)->staticShadow);
            CHECK(shapeOf(h, hero)->dedicatedRadius > 0.0f);
            CHECK(shapeOf(h, hero)->castShadows);
            CHECK(hero.position().y == doctest::Approx(1.0));
            CHECK(hero.scale().x == doctest::Approx(2.0f));
            CHECK(lightOf(h, sun)->shadowCached);
            CHECK(lightOf(h, sun)->shadowResolution == 2048);
            CHECK(lightOf(h, sun)->shadowPriority == 7);

            // The plane may cast when asked ; the others come back.
            ground.setShadow(Shadow::Cast).setShadow(Shadow::Ordinary).setVisible(false);
            CHECK(shapeOf(h, ground)->castShadows);
            CHECK_FALSE(ground.visible());
            wall.setShadow(Shadow::Dynamic | Shadow::Cast | Shadow::Dedicated);
            CHECK(shapeOf(h, wall)->castShadows);
            CHECK_FALSE(shapeOf(h, wall)->staticShadow);
            CHECK(shapeOf(h, wall)->dedicatedRadius > 0.0f);
            hero.setShadow(Shadow::Minor); // ordinary again, no shadow beyond 15 m
            CHECK(shapeOf(h, hero)->dedicatedRadius == 0.0f);
            sun.setShadow(Shadow::Uncached);
            CHECK_FALSE(lightOf(h, sun)->shadowCached);
        }
    }

    TEST_CASE("API-16 a refused flag changes nothing : opposite flags, a flag that does not suit, NoReceive on a light")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity box{}, sun{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                box = s.cube();
                sun = s.sunLight({-0.5f, -0.8f, -0.4f});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            box.setShadow(Shadow::Cast | Shadow::NoCast | Shadow::Static);
            CHECK_FALSE(shapeOf(h, box)->staticShadow);
            box.setShadow(Shadow::Static | Shadow::Cached); // Cached is for lights : the whole call is refused
            CHECK_FALSE(shapeOf(h, box)->staticShadow);
            box.setShadow(Shadow::NoReceive | Shadow::Receive | Shadow::Static);
            CHECK_FALSE(shapeOf(h, box)->staticShadow);
            CHECK(shapeOf(h, box)->receiveShadows);
            box.setShadow(Shadow::Hero | Shadow::Minor | Shadow::Static);
            CHECK_FALSE(shapeOf(h, box)->staticShadow);
            sun.setShadow(Shadow::Static); // not for a light
            sun.setShadow(Shadow::Dedicated);
            sun.setShadow(Shadow::NoReceive | Shadow::Cached); // API-24 : a light receives nothing, NoReceive is a mistake
            CHECK_FALSE(lightOf(h, sun)->shadowCached);
            sun.setShadow(Shadow::Cached | Shadow::Cast | Shadow::Receive); // a mix that suits a light
            CHECK(lightOf(h, sun)->shadowCached);
            box.setShadow(Shadow::Receive); // what every object does : accepted, nothing to change
            CHECK(shapeOf(h, box)->castShadows);
        }
    }

    TEST_CASE("API-16 the old Scene setters still work and the chained ones do the same")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity a{}, b{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                a = s.cube();
                b = s.cube();
                s.setCastShadows(a, false);
                s.setStatic(a, true);
                s.setShadow(b, Shadow::Dedicated);
                s.setShadowImportance(b, ShadowImportance::Minor);
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            CHECK_FALSE(shapeOf(h, a)->castShadows);
            CHECK(shapeOf(h, a)->staticShadow);
            CHECK(shapeOf(h, b)->dedicatedRadius == 0.0f); // Minor : ordinary
            Entity c = a;
            c.setShadow(Shadow::Cast | Shadow::Dynamic);
            CHECK(shapeOf(h, a)->castShadows);
            CHECK_FALSE(shapeOf(h, a)->staticShadow);
        }
    }

    TEST_CASE("API-16 a handle does not dangle : after a change of scene, a destroyed object, a raw or empty handle")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity first{}, second{}, kept{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                if (h.game.sceneName() == "one")
                    kept = first = s.cube({.position = {1.0f, 0.0f, 0.0f}});
                else
                    second = s.cube({.position = {2.0f, 0.0f, 0.0f}});
            };
            h.game.addScene<Probe>("one");
            h.game.addScene<Probe>("two");
            h.start("one");
            REQUIRE(first.exists());
            Entity mine = first;
            mine.destroy(); // the object is gone : its handle says so and does nothing
            h.frames(1);
            CHECK_FALSE(first.exists());
            first.setPosition({9.0, 9.0, 9.0}).setShadow(Shadow::Static).setVisible(false);
            CHECK(first.position().x == 0.0);

            static_cast<Probe *>(h.game.scene())->changeScene("two");
            h.frames(2);
            REQUIRE(h.game.sceneName() == "two");
            REQUIRE(second.exists());
            // The handle of the scene that went : no effect, not on the new scene's objects either, even if its link was reused.
            kept.setPosition({7.0, 7.0, 7.0}).setScale(3.0f).setShadow(Shadow::Static);
            CHECK_FALSE(kept.exists());
            CHECK(second.position().x == doctest::Approx(2.0));
            CHECK(second.scale().x == doctest::Approx(1.0f));
            CHECK_FALSE(shapeOf(h, second)->staticShadow);

            // A raw engine handle and an empty one know no scene : the setters do nothing.
            Entity raw = orosmo::scene::Entity{second.index, second.generation};
            raw.setPosition({5.0, 5.0, 5.0});
            CHECK(second.position().x == doctest::Approx(2.0));
            CHECK(raw == second);
            Entity none;
            none.setShadow(Shadow::Static).setScale(2.0f).destroy();
            CHECK(none.isNull());
            CHECK(second.exists());
        }
    }

    TEST_CASE("API-16 the chained LOD setters give the same levels as the Scene calls")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity tree{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                tree = s.model(makeSimpleArm(), {.position = {0.0f, 0.0f, -5.0f}})
                           .setLod({{mesh(makeSimpleArm()), 2.0f}})
                           .setShadowLod({{mesh(makeSimpleArm()), 3.0f}});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            const auto animated = [&]
            { return std::as_const(h.application->world()).get(tree, h.application->components().animatedModel); };
            const auto base = animated()->model;
            h.frames(2);
            CHECK(animated()->model != base); // beyond 2 m : the simpler model is drawn
            CHECK(animated()->shadowModel != orosmo::core::Handle<orosmo::anim::AnimatedModel>{});
        }
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-17 a group applies its settings to the objects it holds, and an object keeps its own choices")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity a{}, b{}, own{}, late{}, outside{};
            Group decor;
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                decor = s.group("decor");
                outside = s.cube();
                a = decor.cube({.position = {1.0f, 0.0f, 0.0f}});
                b = decor.sphere({.position = {2.0f, 0.0f, 0.0f}});
                own = decor.cube({.position = {3.0f, 0.0f, 0.0f}}).setShadow(Shadow::Dynamic); // its own choice
                decor.setShadow(Shadow::Static | Shadow::NoCast).setVisible(false);
                late = decor.cube({.position = {4.0f, 0.0f, 0.0f}}); // made after : same settings
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(1);
            REQUIRE(decor);
            CHECK(decor.name() == "decor");
            CHECK(decor.members().size() == 4);
            for (const Entity e : {a, b, late})
            {
                CHECK(shapeOf(h, e)->staticShadow);
                CHECK_FALSE(shapeOf(h, e)->castShadows);
                CHECK_FALSE(e.visible());
            }
            CHECK_FALSE(shapeOf(h, own)->staticShadow); // kept its own Dynamic
            CHECK_FALSE(shapeOf(h, own)->castShadows);  // but took what it did not decide
            CHECK_FALSE(own.visible());
            CHECK(outside.visible()); // not in the group
            CHECK(shapeOf(h, outside)->castShadows);
            CHECK(a.group() == decor);

            // Changing the group later reaches everyone without their own value.
            decor.setVisible(true).setShadow(Shadow::Cast);
            CHECK(a.visible());
            CHECK(shapeOf(h, a)->castShadows);
            CHECK(shapeOf(h, own)->castShadows);
            own.setVisible(false); // its own now
            decor.setVisible(true);
            CHECK_FALSE(own.visible());
            CHECK(a.visible());
            // Back to the group's value.
            own.inherit(GroupSetting::Visible);
            CHECK(own.visible());
            own.setShadow(Shadow::Static);
            decor.setShadow(Shadow::Dynamic);
            CHECK(shapeOf(h, own)->staticShadow); // chosen
            CHECK_FALSE(shapeOf(h, a)->staticShadow);
            own.inherit();
            CHECK_FALSE(shapeOf(h, own)->staticShadow);

            // A setting the group stops defining : the objects keep what they have.
            decor.setVisible(false);
            decor.unset(GroupSetting::Visible);
            decor.setVisible(true).unset(GroupSetting::Visible);
            decor.setShadowMaxDistance(50.0f).unset(GroupSetting::ShadowDistance);
            CHECK(a.visible());
        }
    }

    TEST_CASE("API-17 a group distance, importance and shadow LOD reach its objects ; move shifts them together")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity far{}, near{}, tree{}, plain{}, child{}, parent{};
            Group crowd;
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                crowd = s.group("crowd");
                far = crowd.cube({.position = {0.0f, 0.0f, -60.0f}});
                near = crowd.cube({.position = {0.0f, 0.0f, -5.0f}});
                plain = crowd.cube({.position = {0.0f, 0.0f, -70.0f}}).setShadowMaxDistance(0.0f); // no limit : its own
                tree = crowd.model(makeSimpleArm(), {.position = {1.0f, 0.0f, -5.0f}});
                parent = crowd.cube({.position = {9.0f, 0.0f, 0.0f}});
                child = crowd.cube({.position = {1.0f, 0.0f, 0.0f}});
                REQUIRE(s.app().world().setParent(child, parent).has_value());
                crowd.setShadowMaxDistance(30.0f);
                crowd.setShadowLod({{mesh(makeSimpleArm()), 3.0f}});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            h.frames(2);
            CHECK_FALSE(shapeOf(h, far)->castShadows); // beyond the group's 30 m
            CHECK(shapeOf(h, near)->castShadows);
            CHECK(shapeOf(h, plain)->castShadows); // its own : no limit
            const auto *model = std::as_const(h.application->world()).get(tree, h.application->components().animatedModel);
            CHECK(model->shadowModel != orosmo::core::Handle<orosmo::anim::AnimatedModel>{});
            CHECK(shapeOf(h, near)->shadowModel != orosmo::core::Handle<orosmo::anim::AnimatedModel>{});

            crowd.setShadow(Shadow::Hero);
            CHECK(shapeOf(h, near)->dedicatedRadius > 0.0f);
            CHECK(shapeOf(h, far)->dedicatedRadius > 0.0f);
            crowd.setShadow(Shadow::Ordinary);
            CHECK(shapeOf(h, near)->dedicatedRadius == 0.0f);

            // `move` : the child follows its parent, which is moved once.
            const double before = parent.position().x;
            crowd.move({2.0, 0.0, 0.0});
            CHECK(parent.position().x == doctest::Approx(before + 2.0));
            CHECK(child.position().x == doctest::Approx(1.0));
            CHECK(near.position().x == doctest::Approx(2.0));
        }
    }

    TEST_CASE("API-17 adding, leaving, moving between groups, destroying and dissolving a group")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity a{}, b{}, c{}, stranger{};
            Group one, two, again;
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                one = s.group("one");
                two = s.group("two");
                again = s.group("one");
                a = s.cube();
                b = s.cube();
                c = s.cube();
                stranger = s.app().spawn(app::LightComponent{}); // not made by the scene
                one.setVisible(false);
                two.setVisible(true).setShadow(Shadow::Static);
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            auto &probe = *static_cast<Probe *>(h.game.scene());
            CHECK(again == one); // same name : the same group
            CHECK(one != two);
            CHECK(one.add(a));
            CHECK(one.add(a)); // twice : still one
            CHECK(one.add(b));
            CHECK(one.members().size() == 2);
            CHECK_FALSE(a.visible());
            CHECK_FALSE(one.add(stranger)); // not made by the scene
            CHECK_FALSE(one.add(Entity{}));

            // One group at most : the object moves and takes the new group's values for what the new group defines.
            CHECK(two.add(a));
            CHECK(one.members().size() == 1);
            CHECK_FALSE(one.contains(a));
            CHECK(two.contains(a));
            CHECK(a.visible());
            CHECK(shapeOf(h, a)->staticShadow);
            CHECK_FALSE(b.visible());

            // Leaving : it keeps what it has now.
            CHECK(two.remove(a));
            CHECK_FALSE(two.remove(a));
            CHECK(a.visible());
            CHECK_FALSE(a.group());
            two.setVisible(false);
            CHECK(a.visible());

            // A destroyed object leaves its group.
            CHECK(one.add(c));
            c.destroy();
            h.frames(1);
            CHECK(one.members().size() == 1);

            // dissolve : the objects stay, the handle goes.
            one.dissolve();
            CHECK_FALSE(one);
            CHECK_FALSE(again);
            CHECK(b.exists());
            CHECK_FALSE(b.group());
            one.setVisible(true); // no effect, no crash
            CHECK_FALSE(b.visible());
            Group fresh = probe.group("one"); // the name is free again, and it is not the old one
            CHECK(fresh);
            CHECK(fresh != one);
            CHECK(fresh.members().empty());

            // destroy : the objects and the group.
            Entity x = fresh.cube(), y = fresh.sphere();
            REQUIRE(fresh.members().size() == 2);
            fresh.destroy();
            h.frames(1);
            CHECK_FALSE(x.exists());
            CHECK_FALSE(y.exists());
            CHECK_FALSE(fresh);
            CHECK(fresh.cube().isNull()); // a gone group makes nothing
            CHECK(b.exists());
        }
    }

    TEST_CASE("API-17 a group goes with its scene ; the handle of an old scene does nothing in the next")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Group old, now;
            Entity inOld{}, inNow{};
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                if (h.game.sceneName() == "one")
                {
                    old = s.group("g");
                    inOld = old.cube();
                }
                else
                {
                    now = s.group("g");
                    inNow = now.cube();
                }
            };
            h.game.addScene<Probe>("one");
            h.game.addScene<Probe>("two");
            h.start("one");
            REQUIRE(old);
            static_cast<Probe *>(h.game.scene())->changeScene("two");
            h.frames(2);
            REQUIRE(h.game.sceneName() == "two");
            CHECK_FALSE(old);
            CHECK(now);
            old.setVisible(false).setShadow(Shadow::Static).move({5.0, 0.0, 0.0});
            old.destroy();
            CHECK(old.cube().isNull());
            CHECK(inNow.visible());
            CHECK(inNow.position().x == doctest::Approx(0.0));
            CHECK(now.members().size() == 1);
            CHECK_FALSE(now.add(inOld)); // an object of another scene
        }
    }

    TEST_CASE("API-17 a group refuses a flag it cannot spread and a bad level list, and changes nothing")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity a{};
            Group g;
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                g = s.group("g");
                a = g.cube();
                g.setShadow(Shadow::Cached | Shadow::Static);
                g.setShadow(Shadow::NoReceive | Shadow::Receive | Shadow::Static);
                g.setShadow(Shadow::Cast | Shadow::NoCast | Shadow::Static);
                g.setShadowLod({{mesh(makeSimpleArm()), 5.0f}, {mesh(makeSimpleArm()), 2.0f}}); // not increasing
                g.setLod({{MeshSource{}, 5.0f}});                                               // no mesh
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            CHECK_FALSE(shapeOf(h, a)->staticShadow);
            CHECK(shapeOf(h, a)->shadowModel == orosmo::core::Handle<orosmo::anim::AnimatedModel>{});
        }
    }
}

// ── API-22 : objects and groups described by files, read as JSON (development) or as .asset (final build) ─────────
namespace
{
// A project's assets folder (`root`) and its compiled copy (`out`), as `make release` writes it.
struct AssetsProject
{
    tests::TempDir dir{"api22_gpu"};
    std::filesystem::path root = dir.path / "assets";
    std::filesystem::path out = dir.path / "bin" / "assets";

    AssetsProject()
    {
        namespace as = orosmo::assets;
        std::filesystem::create_directories(root / "props");
        REQUIRE(as::saveGltf(makePlate(1.0f), root / "props" / "plate.glb").has_value());
        REQUIRE(as::saveGltf(makePlate(0.5f), root / "props" / "plate_far.glb").has_value());
        REQUIRE(as::saveGltf(makePlate(0.25f), root / "props" / "plate_shadow.glb").has_value());
        orosmo::renderer::Image image;
        image.width = image.height = 4;
        image.rgba.assign(64, std::uint8_t{180});
        REQUIRE(orosmo::renderer::savePng(image, root / "props" / "wood.png").has_value());
        const auto write = [this](const char *file, const char *text) { std::ofstream(root / file, std::ios::binary) << text; };
        write("props/plate.object.json", R"({"version":1,"mesh":"plate.glb","scale":[2,2,2],
            "lod":[{"mesh":"plate_far.glb","distance":2}],
            "shadow":{"cast":true,"importance":"hero","lod":[{"mesh":"plate_shadow.glb","distance":3}]}})");
        write("props/box.object.json", R"({"version":1,"shape":"cube","scale":[1,2,1],
            "material":{"texture":"wood.png","tint":[0.9,0.4,0.2,1]},"shadow":{"static":false,"maxDistance":5}})");
        write("props/crate.object.json", R"({"version":1,"shape":"cube"})");
        write("decor.group.json", R"({"version":1,"name":"decor","position":[10,0,0],
            "defaults":{"shadow":{"cast":false,"static":true}},
            "objects":[{"ref":"props/box.object.json","position":[1,0,0]},
                       {"ref":"props/crate.object.json","position":[0,0,2],"scale":[2,2,2]}]})");
        as::BuildOptions options;
        options.root = root;
        options.out = out;
        options.compile.texture.uastcLevel = 0;
        options.compile.texture.zstd = false;
        const auto report = tests::valueOf(as::buildAssets(options));
        REQUIRE(report.ok());
    }
};

// What a test sees of an object, to compare the two kinds of files.
struct Seen
{
    bool casts = false, fixed = false, dedicated = false, lodSwitched = false, shadowLod = false;
    Vec3 scale{0.0f};
    bool operator==(const Seen &) const = default;
};
} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-22 object() reads the JSON in development and the .asset in the final build : same mesh, levels and shadows")
    {
        REQUIRE_GPU_ALLOWED();
        AssetsProject project;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            std::vector<std::pair<Seen, Seen>> results;
            for (const AssetFiles files : {AssetFiles::Sources, AssetFiles::Compiled})
            {
                CAPTURE(static_cast<int>(files));
                Harness h(backend);
                h.game.enableShadows(ShadowQuality::Low);
                h.game.setAssetFiles(files).setAssetDirectory(files == AssetFiles::Sources ? project.root : project.out);
                CHECK(h.game.assetFiles() == files);
                Entity plate{}, box{}, far{};
                h.game.data<Hooks>().start = [&](Probe &s)
                {
                    s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                    plate = s.object("props/plate", {.position = {0.0f, 0.0f, -5.0f}});
                    box = s.object("props/box", {.position = {0.0f, 0.0f, -1.0f}});
                    far = s.object("props/box.object.json", {.position = {0.0f, 0.0f, -10.0f}}); // a suffix is fine
                };
                h.game.addScene<Probe>("probe");
                h.start("probe");
                REQUIRE(h.game.error().empty());
                REQUIRE(plate.exists());
                REQUIRE(box.exists());
                const auto animated = [&]
                { return std::as_const(h.application->world()).get(plate, h.application->components().animatedModel); };
                REQUIRE(animated() != nullptr);
                const auto base = animated()->model;
                h.frames(2);
                Seen p;
                p.casts = animated()->castShadows;
                p.dedicated = animated()->dedicatedRadius > 0.0f; // importance hero
                p.lodSwitched = animated()->model != base;        // 5 m > 2 m : the simpler mesh of the file
                p.shadowLod = animated()->shadowModel != orosmo::core::Handle<orosmo::anim::AnimatedModel>{};
                p.scale = plate.scale();
                Seen b;
                b.casts = shapeOf(h, box)->castShadows; // within its 5 m
                b.fixed = shapeOf(h, box)->staticShadow;
                b.scale = box.scale();
                CHECK(p.casts);
                CHECK(p.dedicated);
                CHECK(p.lodSwitched);
                CHECK(p.shadowLod);
                CHECK(p.scale == Vec3{2.0f});
                CHECK(b.scale == Vec3{1.0f, 2.0f, 1.0f});
                CHECK(b.casts);
                CHECK_FALSE(b.fixed);
                CHECK_FALSE(shapeOf(h, far)->castShadows); // beyond the 5 m of its file
                results.emplace_back(p, b);
            }
            REQUIRE(results.size() == 2);
            CHECK(results[0].first == results[1].first);
            CHECK(results[0].second == results[1].second);
        }
    }

    TEST_CASE(
        "API-22 loadGroup : objects placed in the group, the file's defaults are the group's, the object's own wins ; the code places it")
    {
        REQUIRE_GPU_ALLOWED();
        AssetsProject project;
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const AssetFiles files : {AssetFiles::Sources, AssetFiles::Compiled})
            {
                CAPTURE(rhi::toString(backend));
                CAPTURE(static_cast<int>(files));
                Harness h(backend);
                h.game.enableShadows(ShadowQuality::Low);
                h.game.setAssetFiles(files).setAssetDirectory(files == AssetFiles::Sources ? project.root : project.out);
                Group decor, moved;
                Entity extra{};
                h.game.data<Hooks>().start = [&](Probe &s)
                {
                    decor = s.loadGroup("decor");
                    moved = s.loadGroup("decor", {.position = Vec3{0.0f, 5.0f, 0.0f}});
                    extra = decor.object("props/crate", {.position = {0.0f, 0.0f, 30.0f}});
                };
                h.game.addScene<Probe>("probe");
                h.start("probe");
                h.frames(1);
                REQUIRE(h.game.error().empty());
                REQUIRE(decor);
                CHECK(decor.name() == "decor");
                CHECK(decor != moved); // each call : a new group
                const std::vector<Entity> members = decor.members();
                REQUIRE(members.size() == 3);
                const Entity box = members[0], crate = members[1];
                // Placed relative to the group, which stands where its file says.
                CHECK(decor.position() == Position{10.0, 0.0, 0.0});
                CHECK(box.position() == Position{11.0, 0.0, 0.0});
                CHECK(crate.position() == Position{10.0, 0.0, 2.0});
                CHECK(crate.scale() == Vec3{2.0f});
                CHECK(box.scale() == Vec3{1.0f, 2.0f, 1.0f});
                // The group's settings : no shadow, static ; the box set `static: false` itself and keeps it.
                CHECK_FALSE(shapeOf(h, crate)->castShadows);
                CHECK(shapeOf(h, crate)->staticShadow);
                CHECK_FALSE(shapeOf(h, box)->castShadows);
                CHECK_FALSE(shapeOf(h, box)->staticShadow);
                CHECK_FALSE(shapeOf(h, extra)->castShadows); // made in the group later : its settings too
                // The code changes the group : what an object did not set follows, its own choice stays.
                decor.setShadow(Shadow::Cast | Shadow::Dynamic);
                CHECK(shapeOf(h, crate)->castShadows);
                CHECK_FALSE(shapeOf(h, crate)->staticShadow);
                CHECK(shapeOf(h, box)->castShadows);
                decor.setShadow(Shadow::Static);
                CHECK(shapeOf(h, crate)->staticShadow);
                CHECK_FALSE(shapeOf(h, box)->staticShadow);
                box.inherit(GroupSetting::Static); // back to the group's value
                CHECK(shapeOf(h, box)->staticShadow);
                // The place given by the code wins over the file's ; the group moves as a whole.
                REQUIRE(moved.members().size() == 2);
                CHECK(moved.position() == Position{0.0, 5.0, 0.0});
                CHECK(moved.members()[0].position() == Position{1.0, 5.0, 0.0});
                moved.setPosition({20.0, 5.0, 0.0});
                CHECK(moved.members()[0].position() == Position{21.0, 5.0, 0.0});
                CHECK(moved.members()[1].position() == Position{20.0, 5.0, 2.0});
                CHECK(moved.position() == Position{20.0, 5.0, 0.0});
            }
    }

    TEST_CASE("API-22 a missing or broken file : an empty handle, the message names the file and the folder, the game stops")
    {
        REQUIRE_GPU_ALLOWED();
        AssetsProject project;
        std::ofstream(project.root / "props" / "bad.object.json", std::ios::binary) << R"({"version":1,"shape":)";
        std::ofstream(project.root / "props" / "new.object.json", std::ios::binary) << R"({"version":42,"shape":"cube"})";
        struct Case
        {
            AssetFiles files;
            std::filesystem::path folder;
            bool group;
            std::string name, expected;
        };
        const std::vector<Case> cases{
            {AssetFiles::Sources, project.root, false, "props/ghost", "props/ghost.object.json not found in"},
            {AssetFiles::Sources, project.root, false, "props/bad", "props/bad.object.json"},
            {AssetFiles::Sources, project.root, false, "props/new", "version"},
            {AssetFiles::Compiled, project.out, false, "props/ghost", "build-assets"},
            {AssetFiles::Compiled, project.dir.path / "nowhere", true, "decor", "nowhere"},
            {AssetFiles::Sources, project.root, true, "missing", "missing.group.json not found in"},
        };
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const Case &c : cases)
            {
                CAPTURE(rhi::toString(backend));
                CAPTURE(c.name);
                Harness h(backend);
                h.game.setAssetFiles(c.files).setAssetDirectory(c.folder);
                Entity made{};
                Group group;
                h.game.data<Hooks>().start = [&](Probe &s)
                {
                    if (c.group)
                        group = s.loadGroup(c.name);
                    else
                        made = s.object(c.name);
                };
                h.game.addScene<Probe>("probe");
                auto created = app::Application::create(h.game.settings());
                REQUIRE(created.has_value());
                h.application = std::move(*created);
                // The failure happens in start() : the game stops at once, attach reports it.
                const auto attached = h.game.attach(*h.application, "probe");
                CHECK_FALSE(attached.has_value());
                CHECK(made.isNull());
                CHECK_FALSE(group);
                CHECK(h.game.error().find(c.expected) != std::string::npos);
                CHECK(h.game.error().find(c.name) != std::string::npos);
            }
    }
}

// ── API-24 : an object that receives no shadow (`Shadow::NoReceive`, `shadow.receive`) ─────────────────────────────
namespace
{
const app::AnimatedModelComponent *modelOf(Harness &h, Entity entity)
{
    return std::as_const(h.application->world()).get(entity, h.application->components().animatedModel);
}

// Variants of the picture : bits.
struct ReceiveCase
{
    int variant = 0;
};
constexpr int kFloorNoReceive = 1;
constexpr int kBoxHero = 2;      // dedicated shadow
constexpr int kTwoPictures = 4;  // the light keeps a fixed picture and a moving one ; the box is in the fixed one
constexpr int kFloorInGroup = 8; // the floor takes NoReceive from its group

struct ReceiveScene : Scene
{
    void start() override
    {
        const int v = data<ReceiveCase>().variant;
        Entity ground{};
        if ((v & kFloorInGroup) != 0)
        {
            Group floor = group("floor");
            ground = floor.plane({.size = {12.0f, 1.0f, 12.0f}});
            floor.setShadow(Shadow::NoReceive);
        }
        else
            ground = plane({.size = {12.0f, 1.0f, 12.0f}});
        const Entity box = cube({.position = {0.0f, 2.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}});
        const Entity sun = sunLight({-0.5f, -1.0f, 0.0f}); // the shadow falls beside the box, on the left
        ambientLight(0.2f);
        placeCamera({0.0f, 10.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
        if ((v & kFloorNoReceive) != 0)
            ground.setShadow(Shadow::NoReceive);
        if ((v & kBoxHero) != 0)
            box.setShadow(Shadow::Hero);
        if ((v & kTwoPictures) != 0)
        {
            box.setShadow(Shadow::Static);
            sun.setShadowResolution(ShadowResolution{.fixed = 1024, .moving = 512});
        }
    }
};
} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-24 NoReceive / Receive on shapes, models and groups : the object wins, inherit and unset give the group's back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows(ShadowQuality::Low);
            Entity box{}, arm{}, a{}, b{}, sun{};
            Group g;
            h.game.data<Hooks>().start = [&](Probe &s)
            {
                box = s.cube();
                arm = s.model(makeSimpleArm(), {.position = {0.0f, 0.0f, -5.0f}});
                sun = s.sunLight({-0.5f, -0.8f, -0.4f});
                g = s.group("g");
                a = g.cube();
                b = g.cube({.position = {3.0f, 0.0f, 0.0f}});
            };
            h.game.addScene<Probe>("probe");
            h.start("probe");
            CHECK(shapeOf(h, box)->receiveShadows); // the default
            CHECK(modelOf(h, arm)->receiveShadows);
            box.setShadow(Shadow::NoReceive);
            CHECK_FALSE(shapeOf(h, box)->receiveShadows);
            CHECK(shapeOf(h, box)->castShadows); // casting is another setting
            box.setShadow(Shadow::Static);       // not named : unchanged
            CHECK_FALSE(shapeOf(h, box)->receiveShadows);
            box.setShadow(Shadow::Receive);
            CHECK(shapeOf(h, box)->receiveShadows);
            arm.setShadow(Shadow::NoReceive | Shadow::Hero);
            CHECK_FALSE(modelOf(h, arm)->receiveShadows);
            CHECK(modelOf(h, arm)->dedicatedRadius > 0.0f);
            sun.setShadow(Shadow::Receive); // accepted on a light, nothing to change (as before API-24)

            // A group : common setting ; an object's own choice wins ; inherit takes the group's back.
            b.setShadow(Shadow::Receive);
            g.setShadow(Shadow::NoReceive);
            CHECK_FALSE(shapeOf(h, a)->receiveShadows);
            CHECK(shapeOf(h, b)->receiveShadows);
            b.inherit(GroupSetting::Receive);
            CHECK_FALSE(shapeOf(h, b)->receiveShadows);
            const Entity c = g.cube({.position = {6.0f, 0.0f, 0.0f}}); // a newcomer takes it at once
            CHECK_FALSE(shapeOf(h, c)->receiveShadows);
            g.unset(GroupSetting::Receive);
            const Entity d = g.cube({.position = {9.0f, 0.0f, 0.0f}});
            CHECK(shapeOf(h, d)->receiveShadows);       // nothing defined any more
            CHECK_FALSE(shapeOf(h, a)->receiveShadows); // the members keep what they had
            g.setShadow(Shadow::Receive);
            CHECK(shapeOf(h, a)->receiveShadows);
            h.frames(2);
            CHECK(h.game.error().empty());
            CHECK(h.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-24 shadow.receive of an object file and of a group's defaults, from the JSON and from the .asset")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"api24_gpu"};
        const std::filesystem::path root = dir.path / "assets";
        const std::filesystem::path out = dir.path / "bin" / "assets";
        std::filesystem::create_directories(root);
        const auto write = [&](const char *file, const char *text) { std::ofstream(root / file, std::ios::binary) << text; };
        write("floor.object.json", R"({"version":1,"shape":"plane","shadow":{"receive":false}})");
        write("crate.object.json", R"({"version":1,"shape":"cube"})");
        write("lit.object.json", R"({"version":1,"shape":"cube","shadow":{"receive":true}})");
        write("set.group.json",
              R"({"version":1,"defaults":{"shadow":{"receive":false}},"objects":["crate.object.json","lit.object.json"]})");
        orosmo::assets::BuildOptions options;
        options.root = root;
        options.out = out;
        options.compile.texture.uastcLevel = 0;
        options.compile.texture.zstd = false;
        REQUIRE(tests::valueOf(orosmo::assets::buildAssets(options)).ok());
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const AssetFiles files : {AssetFiles::Sources, AssetFiles::Compiled})
            {
                CAPTURE(rhi::toString(backend));
                CAPTURE(static_cast<int>(files));
                Harness h(backend);
                h.game.enableShadows(ShadowQuality::Low);
                h.game.setAssetFiles(files).setAssetDirectory(files == AssetFiles::Sources ? root : out);
                Entity floor{}, crate{};
                Group set;
                h.game.data<Hooks>().start = [&](Probe &s)
                {
                    floor = s.object("floor");
                    crate = s.object("crate");
                    set = s.loadGroup("set");
                };
                h.game.addScene<Probe>("probe");
                h.start("probe");
                REQUIRE(h.game.error().empty());
                CHECK_FALSE(shapeOf(h, floor)->receiveShadows);
                CHECK(shapeOf(h, crate)->receiveShadows); // a file that does not say : receives
                const std::vector<Entity> members = set.members();
                REQUIRE(members.size() == 2);
                CHECK_FALSE(shapeOf(h, members[0])->receiveShadows); // the group's defaults
                CHECK(shapeOf(h, members[1])->receiveShadows);       // its own value wins
                members[1].inherit(GroupSetting::Receive);
                CHECK_FALSE(shapeOf(h, members[1])->receiveShadows);
            }
    }

    TEST_CASE("API-24 a floor with NoReceive shows no shadow (cascades, dedicated, two pictures) ; with Receive it does")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            const auto picture = [&](bool shadows, int variant)
            {
                orosmo::core::ManualClock clock;
                auto settings = testSettings(backend, &clock);
                settings.width = settings.height = 128;
                Game game(settings);
                game.addScene<ReceiveScene>("floor");
                game.data<ReceiveCase>().variant = variant;
                if (shadows)
                    game.enableShadows();
                auto created = app::Application::create(game.settings());
                REQUIRE(created.has_value());
                auto attached = game.attach(**created, "floor");
                INFO((attached ? std::string() : attached.error().message));
                REQUIRE(attached.has_value());
                for (int i = 0; i < 4; ++i)
                {
                    clock.advance(std::chrono::microseconds(16667));
                    REQUIRE((*created)->frame().has_value());
                }
                auto image = (*created)->readOutput();
                REQUIRE(image.has_value());
                CHECK((*created)->device().validationErrorCount() == 0);
                CHECK(game.error().empty());
                game.detach();
                return *image;
            };
            const auto unlit = picture(false, 0); // no shadow at all
            const auto darker = [&](const orosmo::renderer::Image &image)
            {
                REQUIRE(image.rgba.size() == unlit.rgba.size());
                std::size_t count = 0;
                for (std::size_t i = 0; i < image.rgba.size(); i += 4)
                    count += image.rgba[i] + 20 < unlit.rgba[i] ? 1u : 0u;
                return count;
            };
            for (const int extra : {0, kBoxHero, kTwoPictures})
            {
                CAPTURE(extra);
                const std::size_t received = darker(picture(true, extra));
                const std::size_t refused = darker(picture(true, extra | kFloorNoReceive));
                CAPTURE(received);
                CAPTURE(refused);
                CHECK(received > 100); // the shadow beside the box, on a 128 x 128 picture
                CHECK(refused < 5);    // the floor stays lit ; the box still casts (the Receive picture proves it)
            }
            CHECK(darker(picture(true, kFloorInGroup)) < 5); // from the group
        }
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10bis-L3 material.glow.emissiveLighting of an object file (A133) : JSON and .asset ; absent : no")
    {
        REQUIRE_GPU_ALLOWED();
        tests::TempDir dir{"m10bis_l3_gpu"};
        const std::filesystem::path root = dir.path / "assets";
        const std::filesystem::path out = dir.path / "bin" / "assets";
        std::filesystem::create_directories(root / "props");
        const auto write = [&](const char *file, const char *text) { std::ofstream(root / file, std::ios::binary) << text; };
        write("props/lamp.object.json",
              R"({"version":1,"shape":"cube","material":{"glow":{"color":[1,0.5,0],"strength":3,"emissiveLighting":true}}})");
        write("props/coat.object.json", R"({"version":1,"shape":"cube","material":{"clearcoat":{"factor":1},"ior":1.4}})");
        orosmo::assets::BuildOptions options;
        options.root = root;
        options.out = out;
        options.compile.texture.uastcLevel = 0;
        options.compile.texture.zstd = false;
        REQUIRE(tests::valueOf(orosmo::assets::buildAssets(options)).ok());
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const AssetFiles files : {AssetFiles::Sources, AssetFiles::Compiled})
            {
                CAPTURE(rhi::toString(backend));
                CAPTURE(static_cast<int>(files));
                Harness h(backend);
                h.game.setAssetFiles(files).setAssetDirectory(files == AssetFiles::Sources ? root : out);
                Entity lamp{}, coat{};
                h.game.data<Hooks>().start = [&](Probe &s)
                {
                    lamp = s.object("props/lamp");
                    coat = s.object("props/coat"); // material settings : data only, nothing drawn differently yet (G1020)
                };
                h.game.addScene<Probe>("probe");
                h.start("probe");
                REQUIRE(h.game.error().empty());
                REQUIRE(lamp.exists());
                REQUIRE(coat.exists());
                CHECK(lamp.emissiveLighting());
                CHECK_FALSE(coat.emissiveLighting());
                CHECK(h.application->device().validationErrorCount() == 0);
            }
    }
}
