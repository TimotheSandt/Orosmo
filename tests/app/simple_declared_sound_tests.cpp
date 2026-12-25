// API-23 : declared sounds (`static void sounds`, `game.sounds()`, played by `playSound` / `playSoundAt` / `playSoundOn` since
// API-28) and `physicsStats`. API-28 : a declared name first, else a file ; `maxPerCooldown`.
// Driven by a manual clock (no real time) ; no sound card (headless). GPU tests, skipped without a device.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/shadow_feature.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <cstdint>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

// Whatever of `Scene` the tests need is protected there.
struct Room : Scene
{
    using Scene::changeScene;
    using Scene::frameStats;
    using Scene::physicsStats;
    using Scene::playSound;
    using Scene::playSoundAt;
    using Scene::playSoundOn;
    using Scene::position;
    using Scene::soundStats;
    using Scene::stopSounds;

    Entity car{};
    void start() override
    {
        placeCamera({0, 0, 0}, {0, 0, -1});
        car = cube({.position = {0, 0, -8}});
    }
};

// Declared in the static function, as a game does it ; the file is known only when the test runs.
struct Declared : Room
{
    static inline std::string tone;
    static void sounds(Sounds &s)
    {
        s.add("tick", tone, {.volume = 0.8f, .cooldown = 0.05f, .radius = 1.0f});
        s.add("engine", tone, {.loop = true, .maxVoices = 2});
        s.add("alarm", tone, {.loop = true, .maxVoices = 1, .whenFull = WhenFull::Refuse});
        s.add("shared", tone, {.volume = 0.25f}); // hides the common one
        // API-28 : ten balls on the same spot, three heard.
        s.add("burst", tone, {.cooldown = 0.05f, .radius = 1.0f, .maxVoices = 8, .maxPerCooldown = 3});
    }
};

struct Plain : Room
{
};

struct Broken : Room
{
    static void sounds(Sounds &s) { s.add("gone", "no_such_declared_sound.wav"); }
};

struct Fast : Room
{
    void start() override
    {
        Room::start();
        setPhysicsRate(240);
    }
};

// A cached sun, a fixed rock, a moving ball (API-23, guide : what a `Static` object that moves costs).
struct Shadowed : Scene
{
    Entity rock{};
    Entity ball{};
    void start() override
    {
        placeCamera({0, 6, 10}, {0, 0, 0});
        plane({.size = {20, 1, 20}}).setShadow(Shadow::Static);
        rock = cube({.position = {-2, 0.5f, 0}}).setShadow(Shadow::Static);
        ball = sphere({.position = {2, 1, 0}});
        sunLight({-0.5f, -0.8f, -0.4f}).setShadow(Shadow::Cached);
    }
};

app::ApplicationSettings settings(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "declared sound test";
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
    s.maxFrameDelta = std::chrono::seconds(2); // a slow picture of one second is taken as it is
    return s;
}

struct Harness
{
    tests::TempDir directory{"declared-sound"};
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Harness(rhi::Backend backend) : game(settings(backend, &clock))
    {
        const std::string tone = (directory.path / "tone.wav").string(); // a tenth of a second
        tests::writeConstantWav(tone, 0.5f);
        Declared::tone = tone;
        game.sounds().add("shared", tone, {.volume = 0.5f}).add("common", tone, {.volume = 0.75f});
        game.addScene<Declared>("declared").addScene<Plain>("plain").addScene<Broken>("broken").addScene<Fast>("fast");
        game.addScene<Shadowed>("shadowed");
    }
    ~Harness() { game.detach(); }

    Room &start(const std::string &scene)
    {
        open(scene);
        return room();
    }
    // For a scene that is not a `Room` : `start` would cast it to one (UBSan : downcast to a wrong type).
    void open(const std::string &scene)
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, scene);
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    Room &room() { return *static_cast<Room *>(game.scene()); }
    void frames(int count, std::chrono::microseconds picture = std::chrono::microseconds(16667))
    {
        for (int i = 0; i < count; ++i)
        {
            clock.advance(picture);
            REQUIRE(application->frame().has_value());
        }
    }
};

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-23 a declared sound played again too soon and too near is ignored, by the clock of the game")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Room &room = h.start("declared");
            h.frames(1);
            Sound first = room.playSoundAt("tick", {0, 0, -8});
            CHECK(first.playing());
            CHECK(first.volume() == doctest::Approx(0.8f));
            CHECK_FALSE(room.playSoundAt("tick", {0.5, 0, -8}).playing()); // same picture, 0.5 m away : too near
            CHECK(room.playSoundAt("tick", {3, 0, -8}).playing());         // 3 m away : heard
            CHECK_FALSE(room.playSound("tick").playing());                 // not placed : near every other
            CHECK_FALSE(room.playSoundOn("tick", room.car).playing());     // the car is at (0, 0, -8)
            SoundStats stats = room.soundStats("tick");
            CHECK(stats.played == 2);
            CHECK(stats.tooSoon == 3);
            CHECK(stats.ignored() == 3);

            h.frames(2); // 33 ms of the game : still too soon
            CHECK_FALSE(room.playSoundAt("tick", {0.2, 0, -8}).playing());
            h.frames(2); // 67 ms : again
            CHECK(room.playSoundAt("tick", {0.2, 0, -8}).playing());
            CHECK(room.soundStats("tick").played == 3);
            CHECK(room.soundStats("tick").tooSoon == 4);
            // Real time does not count : many quick plays in one picture, one only is heard.
            h.frames(10);
            int heard = 0;
            for (int i = 0; i < 20; ++i)
                heard += room.playSoundAt("tick", {0, 0, -8}).playing() ? 1 : 0;
            CHECK(heard == 1);
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-23 at most maxVoices of a declared sound : the oldest is cut, or the new one refused")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Room &room = h.start("declared");
            Sound a = room.playSound("engine");
            Sound b = room.playSound("engine");
            Sound c = room.playSound("engine"); // a fades out in 10 ms
            CHECK(c.playing());
            CHECK(room.soundStats("engine").cut == 1);
            h.frames(2);
            CHECK_FALSE(a.playing());
            CHECK(b.playing());
            CHECK(c.playing());
            CHECK(room.soundStats("engine").played == 3);

            Sound alarm = room.playSound("alarm");
            CHECK(alarm.playing());
            CHECK_FALSE(room.playSound("alarm").playing());
            CHECK(room.soundStats("alarm").tooMany == 1);
            CHECK(alarm.playing());
            alarm.stop();
            CHECK(room.playSound("alarm").playing()); // room again
            CHECK(room.soundStats("alarm").played == 2);
        }
    }

    TEST_CASE("API-23 the scene's sound hides the common one ; an unknown name plays nothing ; a change of scene starts the count again")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Room &room = h.start("declared");
            CHECK(room.playSound("shared").volume() == doctest::Approx(0.25f)); // the scene's
            CHECK(room.playSound("common").volume() == doctest::Approx(0.75f)); // the game's
            CHECK_FALSE(room.playSound("nothing").playing());
            CHECK_FALSE(room.playSoundAt("nothing", {0, 0, 0}).playing());
            CHECK(room.soundStats("nothing").played == 0);
            CHECK(h.game.error().empty()); // logged, the game goes on
            CHECK(room.playSound("tick").playing());
            CHECK(room.soundStats("tick").played == 1);
            CHECK(room.soundStats("common").played == 1);

            room.changeScene("plain");
            h.frames(1);
            Room &plain = h.room();
            CHECK(plain.playSound("shared").volume() == doctest::Approx(0.5f)); // the common one now
            CHECK_FALSE(plain.playSound("tick").playing());                     // of the other scene
            CHECK(plain.soundStats("common").played == 1);                      // the game's count goes on
            CHECK(plain.soundStats("shared").played == 1);

            plain.changeScene("declared");
            h.frames(1);
            Room &again = h.room();
            CHECK(again.soundStats("tick").played == 0); // a new visit, a new count
            CHECK(again.soundStats("shared").played == 0);
            CHECK(again.playSound("tick").playing()); // the cooldown of the previous visit is gone too
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-23 the files of the declared sounds are read when the scene starts : a missing one stops the game then")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Room &room = h.start("plain");
            CHECK(h.game.error().empty());
            room.changeScene("broken");
            h.frames(1);
            CHECK(h.game.error().find("no_such_declared_sound.wav") != std::string::npos);
            CHECK(h.game.error().find("sound 'gone' of scene 'broken'") != std::string::npos);

            // A common one : at once, `attach` refuses.
            Harness other(backend);
            other.game.sounds().add("lost", "no_such_common_sound.wav");
            auto created = app::Application::create(other.game.settings());
            REQUIRE(created.has_value());
            other.application = std::move(*created);
            const auto attached = other.game.attach(*other.application, "plain");
            REQUIRE_FALSE(attached.has_value());
            CHECK(attached.error().message.find("no_such_common_sound.wav") != std::string::npos);
        }
    }

    TEST_CASE("API-28 playSound : a declared name first, else a file ; neither : nothing, the game goes on ; options given win")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            const std::string tone = Declared::tone;
            // A declared name that is also a file : the declaration wins (its volume).
            h.game.sounds().add(tone, tone, {.volume = 0.3f});
            const std::string other = (h.directory.path / "other.wav").string();
            tests::writeConstantWav(other, 0.25f);
            const std::string broken = (h.directory.path / "broken.wav").string();
            {
                std::ofstream out(broken, std::ios::binary);
                out << "not a sound";
            }
            Room &room = h.start("declared");
            h.frames(1);
            CHECK(room.playSound(tone).volume() == doctest::Approx(0.3f)); // declared
            CHECK(room.soundStats(tone).played == 1);
            Sound file = room.playSound(other); // not declared : the file, without rules
            CHECK(file.playing());
            CHECK(file.volume() == doctest::Approx(1.0f));
            CHECK(room.playSoundAt(other, {0, 0, -8}).playing());
            CHECK(room.playSoundOn(other, room.car, {.volume = 0.5f}).volume() == doctest::Approx(0.5f));
            CHECK(room.soundStats(other).played == 0); // a file has no count

            // Neither declared nor a file : nothing, logged once, the game goes on (as an unknown name before).
            CHECK_FALSE(room.playSound("sons/nowhere.ogg").playing());
            CHECK_FALSE(room.playSoundAt("nowhere", {0, 0, 0}).playing());
            CHECK_FALSE(room.playSound("").playing());
            CHECK(h.game.error().empty());

            // Options given with a declared name : what is not a default wins, the rules stay.
            Sound quiet = room.playSoundAt("tick", {0, 0, -8}, {.volume = 0.2f});
            CHECK(quiet.volume() == doctest::Approx(0.2f));
            CHECK_FALSE(room.playSoundAt("tick", {0, 0, -8}, {.volume = 0.2f}).playing()); // cooldown of the declaration
            CHECK(room.soundStats("tick").played == 1);
            CHECK(room.soundStats("tick").tooSoon == 1);
            CHECK(room.playSound("shared", {.loop = true}).volume() == doctest::Approx(0.25f)); // the declared volume stays

            // A file that exists but cannot be played : the game stops with its name, as before.
            CHECK_FALSE(room.playSound(broken).playing());
            CHECK(h.game.error().find("broken.wav") != std::string::npos);
        }
    }

    TEST_CASE("API-28 maxPerCooldown : so many plays together in the same place, the rest ignored and counted")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Room &room = h.start("declared");
            h.frames(1);
            // Ten at the same place in the same picture : three heard.
            int heard = 0;
            for (int i = 0; i < 10; ++i)
                heard += room.playSoundAt("burst", {0, 0, -8}).playing() ? 1 : 0;
            CHECK(heard == 3);
            CHECK(room.soundStats("burst").played == 3);
            CHECK(room.soundStats("burst").tooSoon == 7);
            CHECK(room.soundStats("burst").ignored() == 7);
            // Elsewhere (5 m away) : three more.
            heard = 0;
            for (int i = 0; i < 10; ++i)
                heard += room.playSoundAt("burst", {5, 0, -8}).playing() ? 1 : 0;
            CHECK(heard == 3);
            // The same spot later than `cooldown` (67 ms of the game) : three again.
            h.frames(4);
            heard = 0;
            for (int i = 0; i < 10; ++i)
                heard += room.playSoundAt("burst", {0, 0, -8}).playing() ? 1 : 0;
            CHECK(heard == 3);
            CHECK(room.soundStats("burst").tooSoon == 21);

            // Plays further apart than `cooldown` : all heard.
            h.frames(4);
            const std::uint64_t before = room.soundStats("burst").played;
            for (int i = 0; i < 6; ++i)
            {
                CHECK(room.playSoundAt("burst", {0, 0, -8}).playing());
                h.frames(4); // 67 ms
            }
            CHECK(room.soundStats("burst").played == before + 6);
            CHECK(room.soundStats("burst").tooSoon == 21);
            // The default (1) is the rule of API-23 : one per cooldown.
            CHECK(room.playSoundAt("tick", {0, 0, -8}).playing());
            CHECK_FALSE(room.playSoundAt("tick", {0, 0, -8}).playing());
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-28 Sounds::add : maxPerCooldown below 1 is 1")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.sounds().add("zero", Declared::tone, {.cooldown = 1.0f, .maxPerCooldown = 0});
            h.game.sounds().add("minus", Declared::tone, {.cooldown = 1.0f, .maxPerCooldown = -4});
            Room &room = h.start("plain");
            h.frames(1);
            CHECK(room.playSound("zero").playing());
            CHECK_FALSE(room.playSound("zero").playing());
            CHECK(room.playSound("minus").playing());
            CHECK_FALSE(room.playSound("minus").playing());
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-23 physicsStats : steps played per second, their duration, and the steps dropped by a slow picture")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            Room &room = h.start("plain");
            h.frames(1); // the first picture of an application lasts nothing
            h.frames(90);
            PhysicsStats p = room.physicsStats();
            CHECK(p.rate == 60);
            CHECK(p.stepsPerSecond == doctest::Approx(60.0).epsilon(0.03));
            CHECK(p.stepsPerFrame == doctest::Approx(1.0).epsilon(0.03));
            CHECK(p.droppedSteps == 0);
            CHECK(p.stepMilliseconds >= 0.0);
            CHECK(p.stepMaxMilliseconds >= p.stepMilliseconds);
            CHECK(p.physicsMilliseconds >= 0.0);
            CHECK(p.lagMilliseconds < 1000.0 / 60.0);
            const FrameStats f = room.frameStats();
            CHECK(f.updateMilliseconds >= 0.0);
            CHECK(f.drawMilliseconds > 0.0); // a picture was drawn between two updates

            // A picture of one second : 8 steps at most (max(8, 60 / 10)), the others dropped.
            h.frames(1, std::chrono::seconds(1));
            p = room.physicsStats();
            CHECK(p.stepsLastFrame == 8);
            CHECK(p.droppedSteps >= 51);
            CHECK(p.droppedSteps <= 53);
            CHECK(p.stepsPerSecond < 40.0); // the last second : 8 steps in it, with the end of the fast ones

            // A scene of its own rate : 240, 4 steps a picture.
            room.changeScene("fast");
            h.frames(70);
            p = h.room().physicsStats();
            CHECK(p.rate == 240);
            CHECK(p.stepsPerSecond == doctest::Approx(240.0).epsilon(0.03));
            CHECK(p.stepsPerFrame == doctest::Approx(4.0).epsilon(0.03));
            CHECK(p.droppedSteps >= 51); // since the game started
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-23 a Static object that moves : its shadow follows, the fixed geometry of the cached sun is redrawn, no warning")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Harness h(backend);
            h.game.enableShadows();
            h.open("shadowed");
            auto &scene = *static_cast<Shadowed *>(h.game.scene());
            const auto redraws = [&](int frames)
            {
                std::uint32_t fixed = 0;
                std::uint32_t moving = 0;
                for (int i = 0; i < frames; ++i)
                {
                    h.frames(1);
                    fixed += h.application->shadows()->stats().staticRedraws;
                    moving += h.application->shadows()->stats().movableRedraws;
                }
                return std::pair{fixed, moving};
            };
            (void)redraws(6); // drawn once, then kept
            CHECK(redraws(4).first == 0);
            scene.ball.setPosition({2, 1, 1}); // a moving object : drawn over the cache, the fixed geometry is kept
            auto moved = redraws(4);
            CHECK(moved.first == 0);
            CHECK(moved.second >= 1);
            scene.rock.setPosition({-2, 0.5f, 1}); // a fixed one : the cache is redrawn
            moved = redraws(4);
            CHECK(moved.first >= 1);
            CHECK(redraws(4).first == 0); // still again : kept again
            CHECK(h.application->shadows()->stats().mobilityViolations == 0);
            CHECK(h.application->device().validationErrorCount() == 0);
            CHECK(h.game.error().empty());
        }
    }
}
