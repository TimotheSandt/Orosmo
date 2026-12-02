// The audio module on the samples it produces : volumes, places, obstacles, formats. No sound card : the mixer renders into memory.
#include <doctest/doctest.h>

#include "support/test_support.hpp"
#include "support/temp_dir.hpp"
#include "test_sounds.hpp"

#include <orosmo/audio/clip.hpp>
#include <orosmo/audio/device.hpp>
#include <orosmo/audio/mixer.hpp>
#include <orosmo/audio/occlusion.hpp>

#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <thread>
#include <vector>

#include "sample_files.inc"

using namespace orosmo;
using audio::Mix;
using audio::Mixer;
using audio::Occlusion;
using tests::rendered;
using tests::rms;

namespace
{
std::shared_ptr<const audio::Clip> constant(float value, std::size_t frames = 48000, std::uint32_t channels = 1)
{
    auto clip = std::make_shared<audio::Clip>();
    clip->channels = channels;
    clip->samples.assign(frames * channels, value);
    return clip;
}

std::shared_ptr<const audio::Clip> sine(float hertz, float amplitude = 0.5f, std::size_t frames = 48000)
{
    auto clip = std::make_shared<audio::Clip>();
    for (std::size_t i = 0; i < frames; ++i)
        clip->samples.push_back(amplitude * std::sin(6.2831853f * hertz * static_cast<float>(i) / audio::kSampleRate));
    return clip;
}

std::span<const std::byte> bytesOf(std::span<const unsigned char> data) { return std::as_bytes(data); }

audio::Occluder wallAt(double x, float transmission, float muffle, float half = 20.0f)
{
    audio::Occluder wall;
    wall.position = {x, 0.0, 0.0};
    wall.halfExtents = {0.2f, half, half};
    wall.transmission = transmission;
    wall.muffle = muffle;
    return wall;
}
} // namespace

TEST_SUITE("audio/mixer")
{
    TEST_CASE("API-15 the volumes of the game, of a category, of an owner and of a sound multiply")
    {
        Mixer mixer;
        mixer.createCategory("steps", Mix::Effects);
        const auto id = mixer.play(constant(0.8f), {.category = "steps", .owner = 7, .volume = 0.5f});
        REQUIRE(id != 0);
        CHECK(rendered(mixer, 100).back() == doctest::Approx(0.4f));
        mixer.setVolume(Mix::Master, 0.5f);
        mixer.setVolume(Mix::Effects, 0.5f);
        CHECK(mixer.setCategoryVolume("steps", 0.5f));
        mixer.setOwnerVolume(7, 0.5f);
        mixer.setVolume(Mix::Music, 0.0f); // not its mix
        mixer.setVolume(Mix::Voice, 0.0f);
        CHECK(rendered(mixer, 1000).back() == doctest::Approx(0.8f * 0.5f / 16.0f));
        CHECK_FALSE(mixer.setCategoryVolume("unknown", 1.0f));
        mixer.createCategory("steps", Mix::Voice); // the parent changes, the volume stays
        CHECK(mixer.categoryVolume("steps") == doctest::Approx(0.5f));
        CHECK(rendered(mixer, 1000).back() == doctest::Approx(0.0f));
    }

    TEST_CASE("API-15 a change of volume is spread over 10 ms, without a jump")
    {
        Mixer mixer;
        const auto id = mixer.play(constant(1.0f), {});
        rendered(mixer, 10);
        mixer.setVolume(id, 0.0f);
        const auto out = rendered(mixer, 1000);
        CHECK(out[0] > 0.99f);
        CHECK(out[2 * 240] == doctest::Approx(0.5f).epsilon(0.02));
        CHECK(out[2 * 480] == doctest::Approx(0.0f));
    }

    TEST_CASE("API-15 a placed sound gets weaker with distance, goes to the ear on its side, and is silent beyond its range")
    {
        const auto at = [](const core::DVec3 &where, float range = 0.0f)
        {
            Mixer mixer; // listener at the origin, looking along -z : +x is on the right
            mixer.play(constant(0.8f), {.position = where, .distance = 2.0f, .range = range});
            const auto out = rendered(mixer, 8);
            return std::pair{out[0], out[1]};
        };
        CHECK(at({0, 0, -1}).first == doctest::Approx(0.8f));
        CHECK(at({0, 0, -1}).second == doctest::Approx(0.8f));
        CHECK(at({0, 0, -8}).first == doctest::Approx(0.2f)); // 2 / 8
        const auto right = at({2, 0, 0});
        CHECK(right.second == doctest::Approx(0.8f));
        CHECK(right.first == doctest::Approx(0.8f * 0.2f));
        const auto left = at({-2, 0, 0});
        CHECK(left.first == doctest::Approx(0.8f));
        CHECK(left.second == doctest::Approx(0.8f * 0.2f));
        CHECK(at({0, 0, -30}, 20.0f).first == 0.0f);
    }

    TEST_CASE("API-15 an obstacle lowers the whole sound by its transmission and takes the treble away by its muffle")
    {
        const auto level = [](float hertz, const Occlusion &occlusion)
        {
            Mixer mixer;
            mixer.play(sine(hertz), {.loop = true, .occlusion = occlusion});
            rendered(mixer, 4800);
            return rms(rendered(mixer, 4800));
        };
        const float low = level(60.0f, {});
        const float high = level(8000.0f, {});
        CHECK(low == doctest::Approx(0.3535f).epsilon(0.02));
        CHECK(level(60.0f, {.transmission = 0.25f}) == doctest::Approx(0.25f * low).epsilon(0.02));
        CHECK(level(60.0f, {.muffle = 1.0f}) > 0.95f * low);     // the bass goes through
        CHECK(level(8000.0f, {.muffle = 1.0f}) < 0.2f * high);   // the treble does not
        CHECK(level(8000.0f, {.muffle = 0.5f}) < 0.65f * high);  // half of it
        CHECK(level(8000.0f, {.muffle = 0.5f}) > 0.4f * high);
    }

    TEST_CASE("API-15 pause, stop, fades, loops, limits and ends")
    {
        Mixer mixer;
        const auto once = mixer.play(constant(0.5f, 100), {});
        const auto loop = mixer.play(constant(0.25f, 100), {.loop = true});
        CHECK(mixer.ids().size() == 2);
        const auto out = rendered(mixer, 300);
        CHECK(out[2 * 50] == doctest::Approx(0.75f));
        CHECK(out[2 * 200] == doctest::Approx(0.25f));
        CHECK_FALSE(mixer.alive(once));
        CHECK(mixer.alive(loop));
        mixer.setPaused(loop, true);
        CHECK(mixer.paused(loop));
        CHECK(rms(rendered(mixer, 100)) == 0.0f);
        mixer.setPaused(loop, false);
        mixer.fadeOut(loop, 0.01f);
        const auto fading = rendered(mixer, 480);
        CHECK(fading[2 * 240] == doctest::Approx(0.125f).epsilon(0.02));
        rendered(mixer, 8);
        CHECK_FALSE(mixer.alive(loop));

        const auto in = mixer.play(constant(1.0f), {.fadeIn = 0.01f});
        const auto rising = rendered(mixer, 960);
        CHECK(rising[0] < 0.01f);
        CHECK(rising[2 * 240] == doctest::Approx(0.5f).epsilon(0.02));
        CHECK(rising[2 * 900] == doctest::Approx(1.0f));
        mixer.stop(in);
        CHECK_FALSE(mixer.alive(in)); // at once for the caller, in 10 ms for the ear

        const auto limited = mixer.play(constant(0.5f), {.loop = true});
        mixer.stopAfter(limited, 0.5f);
        mixer.advance(0.4);
        CHECK(mixer.alive(limited));
        mixer.advance(0.2);
        CHECK_FALSE(mixer.alive(limited));

        const auto paused = mixer.play(constant(0.5f), {});
        mixer.setPaused(paused, true);
        mixer.fadeOut(paused, 2.0f); // would never end : stopped
        CHECK_FALSE(mixer.alive(paused));
        mixer.play(constant(0.9f), {});
        mixer.play(constant(0.9f), {});
        CHECK(rendered(mixer, 4)[0] == 1.0f); // never beyond full scale
        mixer.stopAll();
        rendered(mixer, 480);
        CHECK(mixer.ids().empty());
        CHECK(mixer.play(nullptr) == 0);
    }

    TEST_CASE("API-15 review: a very long fade still ends, at the right rate")
    {
        Mixer mixer;
        const auto id = mixer.play(constant(0.8f, 4800), {.loop = true});
        rendered(mixer, 8);
        mixer.fadeOut(id, 800.0f); // a step per frame below what a float next to 1 holds
        for (int i = 0; i < 40; ++i)
            mixer.advance(10.0);
        CHECK(rendered(mixer, 8).back() == doctest::Approx(0.4f).epsilon(0.01));
        for (int i = 0; i < 41; ++i)
            mixer.advance(10.0);
        CHECK_FALSE(mixer.alive(id));
    }

    TEST_CASE("API-15 WAV, FLAC, MP3 and Ogg Vorbis are read, at the rate of the mixer ; the rest is refused")
    {
        tests::TempDir directory("audio");
        const auto wav = directory.path / "stereo.wav";
        tests::writeWav(wav, std::vector<float>(2 * 2205, 0.5f), 2, 22050);
        auto loaded = audio::loadClip(wav);
        REQUIRE(loaded.has_value());
        CHECK((*loaded)->channels == 2);
        CHECK((*loaded)->seconds() == doctest::Approx(0.1).epsilon(0.02));
        CHECK((*loaded)->samples[1000] == doctest::Approx(0.5f).epsilon(0.02));
        for (const auto &[name, data] : {std::pair{"a.flac", bytesOf(kFlac)}, std::pair{"a.mp3", bytesOf(kMp3)},
                                         std::pair{"a.ogg", bytesOf(kOgg)}})
        {
            INFO(name);
            auto clip = audio::decodeClip(data, name);
            REQUIRE(clip.has_value());
            CHECK((*clip)->channels == 1);
            CHECK((*clip)->seconds() > 0.015);
            CHECK((*clip)->seconds() < 0.25); // MP3 pads to whole blocks
            CHECK(rms((*clip)->samples) > 0.02f);
        }
        const std::array<unsigned char, 12> garbage{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
        CHECK((audio::decodeClip(bytesOf(garbage), "garbage").error().code == core::ErrorCode::kParse));
        const std::array<unsigned char, 8> notOgg{'O', 'g', 'g', 'S', 0, 0, 0, 0};
        CHECK_FALSE(audio::decodeClip(bytesOf(notOgg), "short").has_value());
        CHECK_FALSE(audio::decodeClip({}, "empty").has_value());
        CHECK((audio::loadClip(directory.path / "missing.wav").error().code == core::ErrorCode::kIo));
    }

    TEST_CASE("API-15 obstacles : box, ball and mesh, turned and scaled ; round a corner the change is gradual")
    {
        const core::DVec3 from(-5, 0, 0);
        const core::DVec3 to(5, 0, 0);
        audio::Occluder box;
        box.halfExtents = {0.5f, 0.5f, 0.5f};
        CHECK(audio::crosses(box, from, to));
        CHECK_FALSE(audio::crosses(box, from + core::DVec3(0, 2, 0), to + core::DVec3(0, 2, 0)));
        CHECK_FALSE(audio::crosses(box, from, core::DVec3(-2, 0, 0))); // stops before
        box.linear = core::DMat3(1.0);
        box.linear[1][1] = 6.0; // six times taller
        CHECK(audio::crosses(box, from + core::DVec3(0, 2, 0), to + core::DVec3(0, 2, 0)));
        box.linear[1][1] = 0.0; // flat : still there
        CHECK(audio::crosses(box, core::DVec3(0, -1, 0), core::DVec3(0, 1, 0)));

        // Flattened after a turn : the null column does not fall on another one, the shape stays, turned.
        audio::Occluder flat;
        flat.linear = core::DMat3(core::DVec3(0, 0, 0), core::DVec3(0, 1, 0), core::DVec3(1, 0, 0));
        CHECK(audio::crosses(flat, core::DVec3(0, 0, -5), core::DVec3(0, 0, 5)));
        CHECK_FALSE(audio::crosses(flat, core::DVec3(2, 0, -5), core::DVec3(2, 0, 5)));

        audio::Occluder ball;
        ball.shape = audio::OccluderShape::Sphere;
        ball.halfExtents = {1.0f, 1.0f, 1.0f};
        const core::DVec3 corner(0, 0.9, 0.9); // inside the box of that size, outside the ball
        CHECK_FALSE(audio::crosses(ball, from + corner, to + corner));
        CHECK(audio::crosses(ball, from, to));

        auto triangle = std::make_shared<audio::AcousticMesh>();
        triangle->vertices = {{0, -1, -1}, {0, 1, -1}, {0, 0, 1}};
        triangle->indices = {0, 1, 2};
        audio::Occluder mesh;
        mesh.shape = audio::OccluderShape::Mesh;
        mesh.mesh = triangle;
        mesh.position = {1, 0, 0};
        CHECK(audio::crosses(mesh, from, to));
        CHECK_FALSE(audio::crosses(mesh, from + core::DVec3(0, 3, 0), to + core::DVec3(0, 3, 0)));
        CHECK_FALSE(audio::crosses(mesh, from, core::DVec3(0, 0, 0)));

        const std::vector<audio::Occluder> walls{wallAt(0.0, 0.4f, 0.5f), wallAt(2.0, 0.5f, 0.5f)};
        const Occlusion both = audio::occlusionBetween(from, to, walls);
        CHECK(both.transmission == doctest::Approx(0.2f));
        CHECK(both.muffle == doctest::Approx(0.75f));
        CHECK(audio::occlusionBetween(from, core::DVec3(-3, 0, 0), walls) == Occlusion{});
        // A wall ending at the height of the way : some rays pass.
        audio::Occluder low = wallAt(0.0, 0.0f, 1.0f, 2.0f);
        low.position.y = -2.0;
        const Occlusion edge = audio::occlusionBetween(from, to, std::vector{low});
        CHECK(edge.transmission > 0.1f);
        CHECK(edge.transmission < 0.9f);
        // The sound of an object is not muffled by that object.
        audio::Occluder own = wallAt(0.0, 0.0f, 1.0f);
        own.owner = 3;
        CHECK(audio::occlusionBetween(from, to, std::vector{own}, 3) == Occlusion{});
        CHECK(audio::occlusionBetween(from, to, std::vector{own}, 4).transmission == 0.0f);
    }

    TEST_CASE("API-15 the obstacles are computed on their own thread, a few tens of times per second at most")
    {
        auto mixer = std::make_shared<Mixer>();
        const auto id = mixer->play(constant(0.5f), {.loop = true, .position = core::DVec3(-5, 0, 0)});
        audio::OcclusionWorker worker(mixer, 20.0);
        audio::OcclusionScene scene;
        scene.listener = {5, 0, 0};
        scene.occluders = {wallAt(0.0, 0.25f, 0.5f)};
        scene.sources = {{id, core::DVec3(-5, 0, 0), 0}};
        const auto start = std::chrono::steady_clock::now();
        // Given far more often than computed.
        while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(300))
        {
            worker.submit(scene);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(worker.computed() >= 1);
        CHECK(worker.computed() <= 20); // 20 per second : about 7 in 300 ms, more only on a stalled machine
        CHECK(mixer->occlusion(id).transmission == doctest::Approx(0.25f));
        scene.occluders.clear(); // the wall goes : the sound comes back
        worker.submit(scene);
        for (int i = 0; i < 2000 && mixer->occlusion(id).transmission < 1.0f; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(mixer->occlusion(id) == Occlusion{});
    }
}
