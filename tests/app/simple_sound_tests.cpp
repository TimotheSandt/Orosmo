// Sound of the simple API, on the samples of the mixer : no sound card (headless). GPU tests, skipped without a device.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/assets/model.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

// The files of the tests, and what the scenes keep for the test.
struct Files
{
    std::string tone; // 0.5, one tenth of a second
    std::string theme;
};

struct Room : Scene
{
    Entity car{};
    Entity wall{};
    void start() override
    {
        placeCamera({0, 0, 0}, {0, 0, -1});
        car = cube({.position = {0, 0, -8}});
        wall = cube({.position = {0, 0, -40}, .size = {20, 20, 0.4f}}); // out of the way at first
    }
};

struct Other : Scene
{
};

struct Jukebox : Scene
{
    void start() override { playMusic(data<Files>().theme); }
};

// Whatever of `Scene` the test needs is protected there.
struct Open : Room
{
    using Scene::app;
    using Scene::changeScene;
    using Scene::createSoundCategory;
    using Scene::destroy;
    using Scene::listenWithCamera;
    using Scene::pauseSounds;
    using Scene::pauseSoundsOf;
    using Scene::playingSounds;
    using Scene::playingSoundsOf;
    using Scene::playMusic;
    using Scene::playSound;
    using Scene::playSoundAt;
    using Scene::playSoundOn;
    using Scene::position;
    using Scene::removeAcoustic;
    using Scene::resumeSounds;
    using Scene::setAcoustic;
    using Scene::setAcousticShape;
    using Scene::setListener;
    using Scene::setSoundsAfterDestroy;
    using Scene::setSoundsVolumeOf;
    using Scene::setVolume;
    using Scene::startThread;
    using Scene::stopSounds;
    using Scene::stopSoundsOf;
    using Scene::volumeOf;
};

app::ApplicationSettings soundSettings(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "simple sound test";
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

struct SoundHarness
{
    tests::TempDir directory{"sound"};
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit SoundHarness(rhi::Backend backend) : game(soundSettings(backend, &clock))
    {
        Files &files = game.data<Files>();
        files.tone = (directory.path / "tone.wav").string();
        files.theme = (directory.path / "theme.wav").string();
        tests::writeConstantWav(files.tone, 0.5f);
        tests::writeConstantWav(files.theme, 0.25f);
        game.addScene<Open>("room").addScene<Other>("other").addScene<Jukebox>("jukebox");
    }
    ~SoundHarness() { game.detach(); }

    Open &start()
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        REQUIRE(game.attach(*application, "room").has_value());
        return room();
    }
    Open &room() { return *static_cast<Open *>(game.scene()); }
    void frames(int count = 1)
    {
        for (int i = 0; i < count; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            REQUIRE(application->frame().has_value());
        }
    }
    // Pictures until the thread of the obstacles has computed again (while there are obstacles).
    void obstacles()
    {
        const std::uint64_t before = game.occlusionsComputed();
        for (int i = 0; i < 2000 && game.occlusionsComputed() < before + 2; ++i)
        {
            frames();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        REQUIRE(game.occlusionsComputed() >= before + 2);
    }
    // Pictures until that thread has told the mixer : the left ear then hears `level`.
    void hears(float level)
    {
        for (int i = 0; i < 2000 && std::abs(heard().first - level) > 0.001f; ++i)
        {
            frames();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(heard().first == doctest::Approx(level).epsilon(0.001));
    }
    // The level of each ear, once any change of volume is over.
    std::pair<float, float> heard()
    {
        const auto out = tests::rendered(game.mixer(), 1000);
        return {out[out.size() - 2], out[out.size() - 1]};
    }
};

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-15 sounds are played, placed, followed, listed by category and object, paused and stopped")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            SoundHarness h(backend);
            Open &room = h.start();
            const std::string tone = h.game.data<Files>().tone;
            h.game.setVolume(Mix::Master, 0.8f);
            room.createSoundCategory("steps");
            room.setVolume("steps", 0.5f);
            CHECK(room.volumeOf(Mix::Master) == doctest::Approx(0.8f));
            CHECK(room.volumeOf("steps") == doctest::Approx(0.5f));

            Sound plain = room.playSound(tone, {.category = "steps", .loop = true});
            CHECK(plain.playing());
            CHECK(plain.category() == "steps");
            CHECK(plain.file() == tone);
            CHECK(h.heard().first == doctest::Approx(0.5f * 0.8f * 0.5f).epsilon(0.01));
            plain.setVolume(0.5f);
            CHECK(h.heard().first == doctest::Approx(0.1f * 1.0f).epsilon(0.01));
            plain.pause();
            CHECK(plain.paused());
            CHECK(h.heard().first == 0.0f);
            room.stopSounds("steps");
            CHECK_FALSE(plain.playing());
            h.game.setVolume(Mix::Master, 1.0f);

            // 8 m ahead of the camera : 2 / 8 of it, in both ears ; moved to the right, in the right one.
            Sound engine = room.playSoundOn(tone, room.car, Loop);
            CHECK(engine.object() == room.car);
            CHECK(h.heard().first == doctest::Approx(0.125f).epsilon(0.01));
            room.position(room.car) = {8, 0, 0};
            h.frames();
            auto ears = h.heard();
            CHECK(ears.second == doctest::Approx(0.125f).epsilon(0.01));
            CHECK(ears.first == doctest::Approx(0.025f).epsilon(0.01));
            // The listener elsewhere, then the camera again.
            room.setListener({8, 0, 1}, {0, 0, -1});
            h.frames();
            CHECK(h.heard().first == doctest::Approx(0.5f).epsilon(0.01));
            room.listenWithCamera();
            h.frames();
            CHECK(h.heard().second == doctest::Approx(0.125f).epsilon(0.01));

            room.setSoundsVolumeOf(room.car, 0.5f);
            CHECK(h.heard().second == doctest::Approx(0.0625f).epsilon(0.01));
            Sound far = room.playSoundAt(tone, {0, 0, -16}, Loop);
            Sound music = room.playMusic(h.game.data<Files>().theme);
            CHECK(room.playingSounds().size() == 3);
            CHECK(room.playingSounds(Mix::Music).size() == 1);
            CHECK(room.playingSounds(Mix::Effects).size() == 2);
            CHECK(room.playingSounds(Mix::Master).size() == 3);
            CHECK(room.playingSoundsOf(room.car).size() == 1);
            for (Sound &sound : room.playingSounds(Mix::Effects))
                sound.setVolume(0.0f);
            CHECK(h.heard().first == doctest::Approx(0.25f).epsilon(0.01)); // the music alone, not placed
            room.pauseSoundsOf(room.car);
            CHECK(engine.paused());
            CHECK_FALSE(music.paused());
            room.pauseSounds();
            CHECK(music.paused());
            room.resumeSounds(Mix::Music);
            CHECK_FALSE(music.paused());
            CHECK(far.paused());
            room.stopSoundsOf(room.car);
            CHECK_FALSE(engine.playing());
            music.fadeOut(0.05f);
            h.frames(8);
            CHECK_FALSE(music.playing());
            CHECK(room.playingSounds().size() == 1);

            // Once : gone by itself, time going by without a sound card.
            Sound once = room.playSound(tone);
            h.frames(3);
            CHECK(once.playing());
            h.frames(8);
            CHECK_FALSE(once.playing());
            CHECK(once.volume() == 0.0f);
            Sound none;
            none.stop();
            CHECK_FALSE(none.playing());
            CHECK_FALSE(room.playSoundOn(tone, Entity{}).playing());
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-15 a declared obstacle muffles what it is in the way of, as set, until it is removed")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            SoundHarness h(backend);
            Open &room = h.start();
            const std::string tone = h.game.data<Files>().tone;
            Sound engine = room.playSoundOn(tone, room.car, Loop);
            const float clear = h.heard().first;
            CHECK(clear == doctest::Approx(0.125f).epsilon(0.01));

            room.position(room.wall) = {0, 0, -4}; // in the way, but not declared : it does not count
            h.frames(3);
            CHECK(h.heard().first == doctest::Approx(clear).epsilon(0.01));
            room.setAcoustic(room.wall, {.transmission = 0.4f});
            h.hears(0.4f * clear);
            // A sound started behind it is muffled from its first instant.
            engine.stop();
            h.heard();
            engine = room.playSoundOn(tone, room.car, Loop);
            CHECK(tests::rendered(h.game.mixer(), 4)[0] == doctest::Approx(0.4f * clear).epsilon(0.01));
            room.position(room.wall) = {0, 0, -40}; // out of the way
            h.hears(clear);
            room.position(room.wall) = {0, 0, -4};
            room.setAcoustic(room.wall, Acoustic::Concrete);
            h.hears(Acoustic::Concrete.transmission * clear);
            room.removeAcoustic(room.wall);
            h.hears(clear);

            // The shape : a ball does not fill the corners of the box ; a mesh given replaces both.
            room.setAcoustic(room.wall, {.transmission = 0.0f});
            room.position(room.wall) = {9, 9, -4};
            h.hears(0.0f); // the box (20 x 20) still covers the way
            room.setAcousticShape(room.wall, AcousticShape::Sphere);
            h.hears(clear);
            orosmo::assets::Model panel; // a small triangle around (-9, -9, 0) of the wall : in the way again
            orosmo::assets::MeshPrimitive triangle;
            triangle.positions = {{-12, -12, 0}, {-6, -12, 0}, {-9, -3, 0}};
            triangle.indices = {0, 1, 2};
            panel.meshes.push_back({"panel", {triangle}});
            panel.nodes.resize(1);
            panel.nodes[0].mesh = 0;
            room.setAcousticShape(room.wall, mesh(std::move(panel)));
            h.hears(0.0f);
            // The object that sounds is not in its own way.
            room.removeAcoustic(room.wall);
            room.setAcoustic(room.car, {.transmission = 0.0f});
            h.obstacles();
            h.hears(clear);
            room.destroy(room.wall); // an obstacle destroyed is forgotten
            h.frames(2);
            CHECK(h.game.error().empty());
        }
    }

    TEST_CASE("API-15 the sounds of a destroyed object : the game, the object and the sound say, the most precise wins")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            SoundHarness h(backend);
            Open &room = h.start();
            const std::string tone = h.game.data<Files>().tone;
            // Default : they go on, without limit.
            Sound kept = room.playSoundOn(tone, room.car, Loop);
            room.destroy(room.car);
            h.frames(120);
            CHECK(kept.playing());
            CHECK(kept.object() == Entity{});
            CHECK(room.playingSoundsOf(room.car).size() == 1); // still named after it
            kept.stop();

            h.game.setSoundsAfterDestroy({.keep = false});
            const Entity first = room.wall;
            Sound cut = room.playSoundOn(tone, first, Loop);
            Sound own = room.playSoundOn(tone, first, {.loop = true, .afterDestroy = {{.keep = true, .maxSeconds = 0.2f}}});
            room.destroy(first);
            h.frames(2);
            CHECK_FALSE(cut.playing()); // the game
            CHECK(own.playing());       // the sound
            h.frames(20);
            CHECK_FALSE(own.playing()); // for 0.2 s only
        }
    }

    TEST_CASE("API-15 an object may decide for its sounds ; a change of scene stops everything and keeps the volumes")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            SoundHarness h(backend);
            Open &room = h.start();
            const std::string tone = h.game.data<Files>().tone;
            room.setSoundsAfterDestroy(room.car, {.keep = false});
            Sound cut = room.playSoundOn(tone, room.car, Loop);
            Sound own = room.playSoundOn(tone, room.car, {.loop = true, .afterDestroy = {{.keep = true}}});
            Sound other = room.playSoundOn(tone, room.wall, Loop);
            room.destroy(room.car);
            room.destroy(room.wall);
            h.frames(2);
            CHECK_FALSE(cut.playing()); // the object, over the game
            CHECK(own.playing());       // the sound, over the object
            CHECK(other.playing());     // the game

            room.createSoundCategory("steps");
            room.setVolume("steps", 0.25f);
            room.setVolume(Mix::Music, 0.5f);
            Sound music = room.playMusic(tone);
            room.changeScene("jukebox");
            h.frames();
            CHECK_FALSE(own.playing());
            CHECK_FALSE(other.playing());
            CHECK_FALSE(music.playing());
            CHECK(h.game.volumeOf("steps") == doctest::Approx(0.25f));
            CHECK(h.game.volumeOf(Mix::Music) == doctest::Approx(0.5f));
            h.heard();
            CHECK(h.heard().first == doctest::Approx(0.125f).epsilon(0.01)); // the music of the new scene
            CHECK(h.game.mixer().ids().size() == 1);
            h.game.detach();
            CHECK(h.game.mixer().ids().empty());
            CHECK(h.game.error().empty());
        }
    }

    // API-28 : a file that does not exist (and is no declared name) is logged once and plays nothing ; one that exists but
    // cannot be played still stops the game (simple_declared_sound_tests.cpp).
    TEST_CASE("API-15 a missing file plays nothing and is logged ; a sound call from another thread is refused")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            SoundHarness h(backend);
            h.game.setStrictThreads(false);
            Open &room = h.start();
            const std::string tone = h.game.data<Files>().tone;
            Sound music = room.playMusic(tone);
            // Owned by the thread too : valid until it is joined, even if the wait gives up.
            struct Seen
            {
                std::atomic<bool> done{false};
                std::atomic<bool> refused{false};
            };
            const auto seen = std::make_shared<Seen>();
            room.startThread(
                [seen, &room, tone, music](const StopSignal &) mutable
                {
                    seen->refused = !room.playSound(tone).playing();
                    music.stop(); // refused too
                    seen->done = true;
                });
            for (int i = 0; i < 5000 && !seen->done; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            REQUIRE(seen->done);
            h.frames();
            CHECK(seen->refused);
            CHECK(music.playing());
            CHECK(h.game.mixer().ids().size() == 1);
            CHECK_FALSE(room.playSound("no_such_sound.wav").playing());
            CHECK(h.game.error().empty()); // API-28 : neither a declared name nor a file, the game goes on
        }
    }

    TEST_CASE("API review: a program that renders the sound itself is the only one to move it on")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            SoundHarness h(backend);
            h.game.setManualSoundRendering();
            Open &room = h.start();
            Sound tone = room.playSound(h.game.data<Files>().tone); // a tenth of a second
            h.frames(30);
            CHECK(tone.playing()); // the pictures took nothing of it
            (void)tests::rendered(h.game.mixer(), 6000);
            CHECK_FALSE(tone.playing());
            h.game.setManualSoundRendering(false); // back to going on in silence
            tone = room.playSound(h.game.data<Files>().tone);
            h.frames(30);
            CHECK_FALSE(tone.playing());
        }
    }
}
