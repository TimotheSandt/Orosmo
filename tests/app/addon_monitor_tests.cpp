// A169 : the simple API in an addon (`ModuleContext::addMonitor`) : a monitor given by a module lives beside the scenes of the game,
// which writes nothing. GPU tests, skipped without a device.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/app/module.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace oro;

namespace app = orosmo::app;
namespace core = orosmo::core;
namespace rhi = orosmo::rhi;

namespace
{

std::vector<std::string> gLog;
std::function<core::Result<>(app::ModuleContext &)> gEntry;
core::Result<> entry(app::ModuleContext &module) { return gEntry(module); }
constexpr app::ModuleEntry kModules[] = {{"rain", &entry}};

struct Modules
{
    explicit Modules(std::function<core::Result<>(app::ModuleContext &)> code)
    {
        gLog.clear();
        gEntry = std::move(code);
        app::detail::setProjectModules(kModules);
    }
    ~Modules()
    {
        app::detail::setProjectModules({});
        gEntry = nullptr;
    }
    Modules(const Modules &) = delete;
    Modules &operator=(const Modules &) = delete;
};

struct Level : Scene
{
    void start() override
    {
        gLog.push_back("level.start");
        cube().setName("box");
    }
    void stop() override { gLog.push_back("level.stop"); }
};
struct Next : Scene
{
    void start() override { gLog.push_back("next.start"); }
};
struct Own : Monitor // of the game
{
    void start() override { gLog.push_back("own.start"); }
};

// Of the addon : makes, reads, changes and removes objects.
struct Rain : Monitor
{
    explicit Rain(app::ModuleContext &module) : file(module.resourcePath("drop.glb").generic_string()) {}
    std::string file;
    Entity drop{};
    static void actions(Actions &a) { a.add("rain", {Key::R}); }
    void start() override
    {
        gLog.push_back("rain.start");
        drop = sphere({.position = {0.0f, 5.0f, 0.0f}});
        drop.setName("drop");
    }
    void update(float) override
    {
        if (Scene *scene = currentScene())
            if (Entity box = scene->find("box"); box != Entity{})
                box.setPosition({3.0, 0.0, 0.0});
        if (pressed("rain"))
        {
            gLog.push_back("rain.pressed");
            destroy(drop);
        }
    }
    void stop() override { gLog.push_back("rain.stop"); }
};
struct Plain : Monitor // without the module
{
    void start() override { gLog.push_back("plain.start"); }
};

struct Leaver : Monitor // leaves the application from its own start
{
    static inline Game *game = nullptr;
    void start() override
    {
        gLog.push_back("leaver.start");
        game->detach();
    }
};

app::ApplicationSettings headless(rhi::Backend backend, core::ManualClock *clock)
{
    app::ApplicationSettings s;
    s.title = "addon monitor test";
    s.width = s.height = 32;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.clock = clock;
    return s;
}

struct Harness
{
    core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Harness(app::ApplicationSettings settings) : game(std::move(settings)) {}
    explicit Harness(rhi::Backend backend) : game(headless(backend, &clock)) {}
    ~Harness() { game.detach(); }

    void start(const std::string &scene)
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        attach(scene);
    }
    void attach(const std::string &scene)
    {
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

TEST_SUITE("app/addon_monitor/gpu")
{
    TEST_CASE("A169 a monitor given by an addon makes, reads, changes and removes objects, whatever the scene")
    {
        for (rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Modules modules([](app::ModuleContext &module) { return module.addMonitor<Rain>(); });
            Harness h(backend);
            h.game.addScene<Level>("level").addScene<Next>("next").addMonitor<Own>();
            h.start("level");
            CHECK(gLog == std::vector<std::string>{"own.start", "rain.start", "level.start"});
            h.frames(2);
            REQUIRE(h.game.scene() != nullptr);
            CHECK(h.game.scene()->find("box").position().x == doctest::Approx(3.0)); // the object of the game, moved by the addon
            CHECK(h.game.scene()->objectCount() == 1);                               // its own are not those of the scene
            CHECK(h.application->world().entityCount() == 2);

            h.game.simulateKey(Key::R, true); // its own action
            h.frames(1);
            CHECK(gLog.back() == "rain.pressed");
            CHECK(h.application->world().entityCount() == 1);

            h.game.detach();
            CHECK(h.application->world().entityCount() == 0);
            gLog.clear();
            h.attach("next"); // the same application again : started again, once
            CHECK(gLog == std::vector<std::string>{"own.start", "rain.start", "next.start"});
            h.frames(1);
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("A169 a monitor that detaches the game while it starts : attach refuses, no scene is made")
    {
        for (rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Modules modules(
                [](app::ModuleContext &module)
                {
                    (void)module.addMonitor<Leaver>();
                    return module.addMonitor<Plain>();
                });
            core::ManualClock clock;
            Game game(headless(backend, &clock));
            Leaver::game = &game;
            game.addScene<Level>("level");
            auto application = app::Application::create(game.settings());
            REQUIRE(application.has_value());
            CHECK_FALSE(game.attach(**application, "level").has_value());
            CHECK(gLog == std::vector<std::string>{"leaver.start"});
            CHECK((*application)->frame().has_value());
            CHECK(gLog == std::vector<std::string>{"leaver.start"});
        }
    }

    TEST_CASE("A169 a monitor added while the game runs starts at the next picture, and gets its module when it asks for it")
    {
        for (rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Modules modules(
                [](app::ModuleContext &module)
                {
                    module.onUpdate(
                        [&module](app::Application &, const app::FrameTime &time)
                        {
                            if (time.frame == 1)
                                (void)module.addMonitor<Plain>();
                        });
                    return core::Result<>();
                });
            Harness h(backend);
            h.game.addScene<Level>("level");
            h.start("level");
            h.frames(2);
            CHECK(gLog == std::vector<std::string>{"level.start"});
            h.frames(3);
            CHECK(gLog == std::vector<std::string>{"level.start", "plain.start"});
        }
        // Started by the program itself (`manualModules`), from a scene that already plays.
        for (rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            std::string file;
            Modules modules(
                [&file](app::ModuleContext &module)
                {
                    file = Rain(module).file;
                    return module.addMonitor<Rain>();
                });
            core::ManualClock clock;
            app::ApplicationSettings settings = headless(backend, &clock);
            settings.manualModules = {"rain"};
            Harness h(settings);
            h.game.addScene<Level>("level");
            h.start("level");
            CHECK(h.application->frame().has_value());
            CHECK(gLog == std::vector<std::string>{"level.start"});
            REQUIRE(h.application->startModule("rain").has_value());
            CHECK(h.application->frame().has_value());
            CHECK(gLog == std::vector<std::string>{"level.start", "rain.start"});
            CHECK(file.ends_with("addons/rain/res/drop.glb"));
        }
    }

    TEST_CASE("A169 without oro::Game the monitor of an addon is never started, and the application runs")
    {
        for (rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Modules modules([](app::ModuleContext &module) { return module.addMonitor<Plain>(); });
            core::ManualClock clock;
            for (const bool late : {false, true}) // started with the application, then by the program while it runs
            {
                CAPTURE(late);
                app::ApplicationSettings settings = headless(backend, &clock);
                if (late)
                    settings.manualModules = {"rain"};
                auto application = app::Application::create(settings);
                REQUIRE(application.has_value());
                core::Logger::Clear(); // a message said again within 3 seconds is counted in the first one
                for (int i = 0; i < 6; ++i)
                {
                    if (late && i == 2)
                        CHECK((*application)->startModule("rain").has_value());
                    CHECK((*application)->frame().has_value());
                }
                int said = 0;
                for (const core::Logger::Record &record : core::Logger::RecordsSince(0))
                    if (record.message.find("its monitors need the simple API") != std::string::npos)
                        said += static_cast<int>(record.repetition);
                CHECK(said == 1);
                CHECK(gLog.empty());
            }
        }
    }

    TEST_CASE("A169 a module that fails after addMonitor leaves nothing behind")
    {
        for (rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Modules modules(
                [](app::ModuleContext &module) -> core::Result<>
                {
                    (void)module.addMonitor<Plain>();
                    return core::makeError(core::ErrorCode::kUnsupported, "no");
                });
            Harness h(backend);
            h.game.addScene<Level>("level");
            h.start("level");
            h.frames(1);
            CHECK(gLog == std::vector<std::string>{"level.start"});
        }
    }
}
