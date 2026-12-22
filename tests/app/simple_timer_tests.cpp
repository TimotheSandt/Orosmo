// API-31 : numbers at random (`oro::random`), waiting in the game (`Scene::after`) and the end of a sound (`Sound::onEnd`).
// API-35 : sequences of their own (`oro::Random`) and waits again and again (`Scene::repeat`). API-38 : their `Timer` (`stop`).
// `random` and `Random` without a GPU (also under the sanitizers) ; `after`, `repeat` and `onEnd` on a headless application,
// without a sound card : the pictures move the sounds on (GPU tests, skipped without a device).
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

// The sequence of a seed : whole numbers, reals and colours mixed, as a game draws them.
std::vector<double> sequence(Game &game, std::uint64_t seed)
{
    game.setRandomSeed(seed);
    std::vector<double> out;
    for (int i = 0; i < 20; ++i)
    {
        out.push_back(random(1, 6));
        out.push_back(random(20.0f, 60.0f));
        out.push_back(random(-1.0, 1.0));
        out.push_back(static_cast<double>(random(std::int64_t{-5}, std::int64_t{5})));
        out.push_back(Color::random().r);
    }
    return out;
}

// API-35 : the same mix drawn from an object of its own.
std::vector<double> sequence(Random &generator)
{
    std::vector<double> out;
    for (int i = 0; i < 20; ++i)
    {
        out.push_back(generator.random(1, 6));
        out.push_back(generator.random(20.0f, 60.0f));
        out.push_back(generator.random(-1.0, 1.0));
        out.push_back(static_cast<double>(generator.random(std::int64_t{-5}, std::int64_t{5})));
        out.push_back(generator.color().r);
    }
    return out;
}

// What the scenes write for the test : copied by `data<T>()`, it outlives them.
struct Seen
{
    std::string tone; // 0.5, a tenth of a second
    int steps = 0;    // `fixedUpdate` of the scene
    int updates = 0;
    std::vector<std::string> events;
    std::vector<int> atStep; // the step at which each event came
    std::vector<int> atUpdate;
    std::thread::id thread{};
    int plays = 0; // the music at random times
    std::vector<double> waited;
};

void record(Seen &seen, std::string event)
{
    seen.events.push_back(std::move(event));
    seen.atStep.push_back(seen.steps);
    seen.atUpdate.push_back(seen.updates);
    if (seen.thread != std::this_thread::get_id())
        seen.events.push_back("not on the main thread");
}

// `after` : the step at which each wait runs.
struct Timed : Scene
{
    void start() override
    {
        after(0.5f, [this] { record(data<Seen>(), "half"); });
        after(0.0f, [this] { record(data<Seen>(), "zero"); });
        after(-3.0f, [this] { record(data<Seen>(), "negative"); }); // as 0, after "zero" : the order of the calls
        after(0.25f,
              [this]
              {
                  record(data<Seen>(), "quarter");
                  after(0.25f, [this] { record(data<Seen>(), "chained"); }); // from the code of a wait
              });
    }
    void fixedUpdate(float) override
    {
        if (++data<Seen>().steps == 10)
            after(0.0f, [this] { record(data<Seen>(), "same step"); });
    }
    void update(float) override { ++data<Seen>().updates; }
};

// API-35 : `repeat` on its grid, shorter than a step, every step, and with `after` at the same step.
struct Repeating : Scene
{
    void start() override
    {
        after(0.5f, [this] { record(data<Seen>(), "after before"); });
        repeat(0.25f, [this] { record(data<Seen>(), "quarter"); });
        after(0.5f, [this] { record(data<Seen>(), "after after"); });
        repeat(0.001f, [this] { record(data<Seen>(), "short"); }); // shorter than a step : once per step
        repeat(-1.0f, [this] { record(data<Seen>(), "zero"); });   // as 0 : each step
        repeat(0.04f, [this] { record(data<Seen>(), "odd"); });    // 2.4 steps : steps 3, 5, 8, 10, 12, 15...
    }
    void fixedUpdate(float) override
    {
        if (++data<Seen>().steps == 10)
            repeat(0.0f, [this] { record(data<Seen>(), "from step 10"); }); // the end of this step, then each step
    }
    void update(float) override { ++data<Seen>().updates; }
};

// Left before its repeats are due ; a monitor's go on.
struct LeavingRepeat : Scene
{
    using Scene::changeScene;
    void start() override
    {
        repeat(0.1f, [this] { record(data<Seen>(), "scene repeat"); });
        every(0.001f, [this] { repeat(0.0f, [this] { record(data<Seen>(), "from a thread"); }); }); // refused there
    }
    void fixedUpdate(float) override { ++data<Seen>().steps; }
    void stop() override
    {
        repeat(0.0f, [this] { record(data<Seen>(), "from stop"); });
    }
};

struct Ticker : Monitor
{
    void start() override
    {
        repeat(0.5f, [this] { record(data<Seen>(), "monitor repeat"); });
    }
};

// Left before its waits are due ; a monitor's go on.
struct Leaving : Scene
{
    using Scene::changeScene;
    void start() override
    {
        after(0.5f, [this] { record(data<Seen>(), "left behind"); });
        every(0.001f, [this] { after(0.0f, [this] { record(data<Seen>(), "from a thread"); }); }); // refused there
    }
    void fixedUpdate(float) override { ++data<Seen>().steps; }
    void stop() override
    {
        after(0.0f, [this] { record(data<Seen>(), "from stop"); });
    }
};

// API-38 : the `Timer` of `after`, `repeat` and `every` : stopped from outside, from its own code, after its end, from a thread.
struct Stopping : Scene
{
    using Scene::changeScene;
    Timer stoppedAfter;  // stopped at step 10, before its time (step 30)
    Timer endedAfter;    // runs at step 15, `stop()` after does nothing
    Timer stoppedRepeat; // every 0.1 s, stopped at step 20 before the waits of that step
    Timer selfRepeat;    // stops itself at its third run (member form)
    Timer selfForm;      // stops itself at its second run (the form that gives the code its `Timer`)
    Timer sameStep;      // due at step 30 with `stoppedAfter`, stopped by a wait of the same step that runs before it
    Timer tick;          // `every`, stopped by the test
    Timer selfTick;      // `every` that stops itself at its third call
    int selfRuns = 0;
    std::atomic<int> ticks{0};
    std::atomic<int> selfTicks{0};
    std::atomic<bool> threadTimerEmpty{false}; // `after` from a thread : refused, an empty `Timer`

    void start() override
    {
        stoppedAfter = after(0.5f, [this] { record(data<Seen>(), "stopped after"); });
        endedAfter = after(0.25f, [this] { record(data<Seen>(), "ended after"); });
        after(1.0f, [this] { record(data<Seen>(), "ignored"); }); // the value may be dropped : no warning
        stoppedRepeat = repeat(0.1f, [this] { record(data<Seen>(), "stopped repeat"); });
        selfRepeat = repeat(0.05f,
                            [this]
                            {
                                record(data<Seen>(), "self repeat");
                                if (++selfRuns == 3)
                                {
                                    selfRepeat.stop();
                                    record(data<Seen>(), selfRepeat.done() ? "done inside" : "running inside"); // its call goes on
                                }
                            });
        selfForm = repeat(0.0f,
                          [this](const Timer &self)
                          {
                              record(data<Seen>(), "self form");
                              if (data<Seen>().steps == 2)
                                  self.stop();
                          });
        after(0.5f, [this] { sameStep.stop(); }); // called before `sameStep` : same time, earlier call
        sameStep = after(0.5f, [this] { record(data<Seen>(), "same step"); });
        tick = every(0.001f, [this] { ++ticks; });
        selfTick = every(0.001f,
                         [this](const Timer &self)
                         {
                             if (++selfTicks == 3)
                                 self.stop();
                         });
        every(0.001f,
              [this]
              {
                  if (!threadTimerEmpty.load())
                      threadTimerEmpty = !after(0.0f, [] {}) && after(0.0f, [] {}).done();
              });
    }
    void fixedUpdate(float) override
    {
        const int step = ++data<Seen>().steps;
        if (step == 10)
        {
            stoppedAfter.stop();
            record(data<Seen>(), stoppedAfter.done() && stoppedAfter.stopped() && !stoppedAfter ? "stopped ok" : "stopped wrong");
        }
        if (step == 20)
            stoppedRepeat.stop();
    }
};

struct Other : Scene
{
    void fixedUpdate(float) override { ++data<Seen>().steps; }
};

struct Watch : Monitor
{
    void start() override
    {
        after(1.0f, [this] { record(data<Seen>(), "monitor"); });
        if (!data<Seen>().tone.empty()) // a monitor's sound stops at a change of scene too : its `onEnd` is dropped
            playSound(data<Seen>().tone, Loop).onEnd([this](SoundEnd) { record(data<Seen>(), "monitor sound"); });
    }
};

// Whatever of `Scene` the test needs is protected there.
struct Player : Scene
{
    using Scene::changeScene;
    using Scene::cube;
    using Scene::destroy;
    using Scene::playMusic;
    using Scene::playSound;
    using Scene::playSoundOn;
    using Scene::stopSounds;
    void fixedUpdate(float) override { ++data<Seen>().steps; }
    void update(float) override { ++data<Seen>().updates; }
};

// The example of the guide : a music, then a silence of 50 to 100 ms at random, and again.
struct Radio : Scene
{
    void start() override { playTheme(); }
    void playTheme()
    {
        ++data<Seen>().plays;
        playMusic(data<Seen>().tone, {.loop = false})
            .onEnd(
                [this]
                {
                    const float wait = random(0.05f, 0.1f);
                    data<Seen>().waited.push_back(wait);
                    after(wait, [this] { playTheme(); });
                });
    }
};

app::ApplicationSettings timerSettings(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-31 test";
    s.width = 64;
    s.height = 64;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 100000;
    s.clock = clock;
    return s;
}

struct Driven
{
    tests::TempDir directory{"api31"};
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven(rhi::Backend backend, bool tone = true) : game(timerSettings(backend, &clock))
    {
        Seen &seen = game.data<Seen>();
        seen.thread = std::this_thread::get_id();
        if (tone)
        {
            seen.tone = (directory.path / "tone.wav").string();
            tests::writeConstantWav(seen.tone, 0.5f); // 4800 samples at 48 kHz : six pictures of 1/60 s
        }
        game.setStrictThreads(false);
        game.addScene<Timed>("timed").addScene<Leaving>("leaving").addScene<Other>("other");
        game.addScene<Player>("player").addScene<Radio>("radio");
        game.addScene<Repeating>("repeating").addScene<LeavingRepeat>("leaving repeat");
        game.addScene<Stopping>("stopping");
    }
    ~Driven() { game.detach(); }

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
    void frames(int count = 1)
    {
        for (int i = 0; i < count; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
        }
    }
    Seen &seen() { return game.data<Seen>(); }
    Player &player() { return *static_cast<Player *>(game.scene()); }
    // The steps at which `event` came, in order.
    std::vector<int> stepsOf(const std::string &event)
    {
        std::vector<int> out;
        for (std::size_t i = 0; i < seen().events.size(); ++i)
            if (seen().events[i] == event)
                out.push_back(seen().atStep[i]);
        return out;
    }
    // How many times `event` came, and the step of the first.
    int count(const std::string &event) { return static_cast<int>(std::count(seen().events.begin(), seen().events.end(), event)); }
    int stepOf(const std::string &event)
    {
        for (std::size_t i = 0; i < seen().events.size(); ++i)
            if (seen().events[i] == event)
                return seen().atStep[i];
        return -1;
    }
};

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-31 random: the same seed gives the same sequence, another seed another one")
    {
        Game game("random");
        const std::vector<double> first = sequence(game, 7);
        CHECK(first == sequence(game, 7));
        CHECK(first != sequence(game, 8));
        // Colours and numbers share the generator : a colour drawn in between shifts what follows.
        game.setRandomSeed(7);
        const int a = random(0, 1'000'000);
        game.setRandomSeed(7);
        (void)Color::random();
        CHECK(random(0, 1'000'000) != a);
    }

    TEST_CASE("API-31 random: the first numbers of a seed are the same on every platform")
    {
        // Frozen : fixed-width integers and exact conversions only. A change here changes every game's sequence.
        Game game("random");
        game.setRandomSeed(42);
        const int dice[] = {random(1, 6), random(1, 6), random(1, 6), random(1, 6)};
        const float reals[] = {random(0.0f, 1.0f), random(20.0f, 60.0f)};
        const double wide = random(-1000.0, 1000.0);
        const std::uint64_t bits = random(std::uint64_t{0}, std::numeric_limits<std::uint64_t>::max());
        CHECK(dice[0] == 4);
        CHECK(dice[1] == 4);
        CHECK(dice[2] == 3);
        CHECK(dice[3] == 6);
        CHECK(reals[0] == 0x1.cc3e6p-1f);
        CHECK(reals[1] == 0x1.bf24dp+4f);
        CHECK(wide == 0x1.ab9e56d54b45cp+9);
        CHECK(bits == std::uint64_t{3143815829495972235u});
    }

    TEST_CASE("API-31 random: bounds kept, whole numbers include both, reals exclude max ; swapped, equal and odd bounds")
    {
        Game game("random");
        game.setRandomSeed(3);
        bool one = false;
        bool six = false;
        for (int i = 0; i < 2000; ++i)
        {
            const int d = random(1, 6);
            REQUIRE((d >= 1 && d <= 6));
            one = one || d == 1;
            six = six || d == 6;
            const float f = random(20.0f, 60.0f);
            REQUIRE((f >= 20.0f && f < 60.0f));
            const double x = random(-2.5, -2.0);
            REQUIRE((x >= -2.5 && x < -2.0));
            const auto small = random(std::uint8_t{250}, std::uint8_t{255});
            REQUIRE((small >= 250 && small <= 255));
            const auto negative = random(std::int64_t{-3}, std::int64_t{-1});
            REQUIRE((negative >= -3 && negative <= -1));
        }
        CHECK(one);
        CHECK(six);
        // `max` excluded even when the rounding to a float would land on it : the float just above `min` and nothing else.
        const float next = std::nextafter(1.0f, 2.0f);
        for (int i = 0; i < 200; ++i)
            REQUIRE(random(1.0f, next) == 1.0f);
        CHECK(random(4, 4) == 4);
        CHECK(random(2.5f, 2.5f) == 2.5f);
        const int swapped = random(6, 1);
        CHECK((swapped >= 1 && swapped <= 6));
        const double back = random(1.0, -1.0);
        CHECK((back >= -1.0 && back < 1.0));
        CHECK(random(0.0f, std::numeric_limits<float>::infinity()) == 0.0f);
        CHECK(std::isnan(random(std::numeric_limits<double>::quiet_NaN(), 1.0)));
        const double huge = random(-std::numeric_limits<double>::max(), std::numeric_limits<double>::max());
        CHECK(std::isfinite(huge));
        const auto all = random(std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max());
        (void)all; // the whole range : one draw, no overflow (UBSan)
        CHECK(random(std::numeric_limits<int>::min(), std::numeric_limits<int>::min() + 1) <= std::numeric_limits<int>::min() + 1);
    }

    TEST_CASE("API-31 random: safe from several threads at once")
    {
        Game game("random");
        game.setRandomSeed(11);
        std::atomic<int> outside{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t)
            threads.emplace_back(
                [&]
                {
                    for (int i = 0; i < 5000; ++i)
                    {
                        const int d = random(1, 6);
                        const float f = random(0.0f, 1.0f);
                        if (d < 1 || d > 6 || f < 0.0f || f >= 1.0f)
                            ++outside;
                        (void)Color::random();
                    }
                });
        for (std::thread &thread : threads)
            thread.join();
        CHECK(outside == 0);
    }
}

TEST_SUITE("app/simple")
{
    TEST_CASE("API-35 Random: the numbers of the shared sequence after setRandomSeed, without shifting it or being shifted")
    {
        Game game("random");
        for (const std::uint64_t seed : {std::uint64_t{1}, std::uint64_t{7}, std::uint64_t{42}, std::uint64_t{0xdeadbeefcafeull}})
        {
            CAPTURE(seed);
            Random own(seed);
            CHECK(sequence(own) == sequence(game, seed)); // same conversions, colours included
        }
        // Frozen as the free function : a change here changes every game's sequence.
        Random dice(42);
        CHECK(dice.random(1, 6) == 4);
        CHECK(dice.random(1, 6) == 4);
        CHECK(dice.random(1, 6) == 3);
        CHECK(dice.random(1, 6) == 6);
        CHECK(dice.random(0.0f, 1.0f) == 0x1.cc3e6p-1f);
        CHECK(dice.random(20.0f, 60.0f) == 0x1.bf24dp+4f);
        CHECK(dice.random(-1000.0, 1000.0) == 0x1.ab9e56d54b45cp+9);
        CHECK(dice.random(std::uint64_t{0}, std::numeric_limits<std::uint64_t>::max()) == std::uint64_t{3143815829495972235u});

        // Separate sequences : the level drawn from its seed stays the same, whatever the loot and the shared one drew.
        Random level(5);
        const std::vector<double> alone = sequence(level);
        Random levelAgain(5);
        Random loot(6);
        std::vector<double> mixed;
        for (int i = 0; i < 20; ++i)
        {
            (void)loot.random(0, 100);
            (void)random(0, 100);
            (void)Color::random();
            mixed.push_back(levelAgain.random(1, 6));
            mixed.push_back(levelAgain.random(20.0f, 60.0f));
            mixed.push_back(levelAgain.random(-1.0, 1.0));
            mixed.push_back(static_cast<double>(levelAgain.random(std::int64_t{-5}, std::int64_t{5})));
            mixed.push_back(levelAgain.color().r);
        }
        CHECK(mixed == alone);
        // And the shared sequence is not shifted by the objects.
        game.setRandomSeed(9);
        const int a = random(0, 1'000'000);
        game.setRandomSeed(9);
        Random other(9);
        for (int i = 0; i < 10; ++i)
            (void)other.random(0, 1'000'000);
        CHECK(random(0, 1'000'000) == a);
        // A value : a copy goes on the same way.
        Random copy = loot;
        CHECK(copy == loot);
        CHECK(copy.random(0.0, 1.0) == loot.random(0.0, 1.0));
        CHECK(copy == loot);
    }

    TEST_CASE("API-35 Random: bounds as the free function ; made without a seed, it takes one draw of the shared sequence")
    {
        Random r(3);
        bool one = false;
        bool six = false;
        for (int i = 0; i < 2000; ++i)
        {
            const int d = r.random(1, 6);
            REQUIRE((d >= 1 && d <= 6));
            one = one || d == 1;
            six = six || d == 6;
            const float f = r.random(20.0f, 60.0f);
            REQUIRE((f >= 20.0f && f < 60.0f));
            const auto small = r.random(std::uint8_t{250}, std::uint8_t{255});
            REQUIRE((small >= 250 && small <= 255));
        }
        CHECK(one);
        CHECK(six);
        const float next = std::nextafter(1.0f, 2.0f);
        for (int i = 0; i < 200; ++i)
            REQUIRE(r.random(1.0f, next) == 1.0f);
        CHECK(r.random(4, 4) == 4);
        const int swapped = r.random(6, 1);
        CHECK((swapped >= 1 && swapped <= 6));
        CHECK(r.random(0.0f, std::numeric_limits<float>::infinity()) == 0.0f);
        CHECK(std::isnan(r.random(std::numeric_limits<double>::quiet_NaN(), 1.0)));
        (void)r.random(std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max()); // UBSan

        // Without a seed : one draw of the shared sequence (the same at each run under `setRandomSeed`), two objects differ.
        Game game("random");
        game.setRandomSeed(12);
        const std::uint64_t firstSeed = random(std::uint64_t{0}, std::numeric_limits<std::uint64_t>::max());
        const int afterIt = random(0, 1'000'000);
        game.setRandomSeed(12);
        Random a;
        Random b;
        CHECK(a == Random(firstSeed));
        CHECK(a != b);
        game.setRandomSeed(12);
        (void)random(std::uint64_t{0}, std::numeric_limits<std::uint64_t>::max());
        Random c(firstSeed);
        CHECK(sequence(c) == sequence(a));
        game.setRandomSeed(12);
        Random d;
        (void)d;
        CHECK(random(0, 1'000'000) == afterIt); // the shared sequence moved on by that draw
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-31 after runs once, on the main thread, at the end of the step that reaches its time")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend, false);
            d.start("timed");
            d.frames(40);
            CHECK(d.stepOf("zero") == 1); // set in `start` : the end of the next step
            CHECK(d.stepOf("negative") == 1);
            CHECK(d.stepOf("same step") == 10); // set in `fixedUpdate` : the end of this step
            CHECK(d.stepOf("quarter") == 15);   // 0.25 s at 60 steps per second
            CHECK(d.stepOf("half") == 30);
            CHECK(d.stepOf("chained") == 30);
            const std::vector<std::string> first(d.seen().events.begin(), d.seen().events.begin() + 3);
            CHECK(first == std::vector<std::string>{"zero", "negative", "same step"});
            d.frames(60);
            for (const char *event : {"zero", "negative", "same step", "quarter", "half", "chained"})
            {
                CAPTURE(event);
                CHECK(d.count(event) == 1);
            }
            CHECK(d.count("not on the main thread") == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-31 after: dropped when the scene is left (stop() included), refused from a thread ; a monitor's go on")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend, false);
            d.game.addMonitor<Watch>();
            d.start("leaving");
            d.frames(10);
            static_cast<Leaving *>(d.game.scene())->changeScene("other");
            d.frames(80); // well past 0.5 s and 1 s
            CHECK(d.count("left behind") == 0);
            CHECK(d.count("from stop") == 0);
            CHECK(d.count("from a thread") == 0);
            CHECK(d.count("monitor") == 1);
            CHECK(d.stepOf("monitor") == 60); // its time, whatever the scenes did meanwhile
            CHECK(d.game.error().empty());    // a lenient game : the call from the thread is only logged
        }
    }

    TEST_CASE("API-35 repeat: on its grid after fixedUpdate, once per step at most, ordered with after by time then call")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend, false);
            d.start("repeating");
            d.frames(61);
            REQUIRE(d.seen().steps >= 60);
            const int steps = d.seen().steps;
            CHECK(d.stepsOf("quarter") == std::vector<int>{15, 30, 45, 60}); // 0.25 s at 60 steps per second, no drift
            CHECK(d.stepOf("after before") == 30);
            CHECK(d.count("after before") == 1);
            // At step 30 : the time of the three is the same, so the order of the calls (the repeat keeps the place of its call).
            std::vector<std::string> at30;
            for (std::size_t i = 0; i < d.seen().events.size(); ++i)
                if (d.seen().atStep[i] == 30 && (d.seen().events[i].starts_with("after") || d.seen().events[i] == "quarter"))
                    at30.push_back(d.seen().events[i]);
            CHECK(at30 == std::vector<std::string>{"after before", "quarter", "after after"});
            // Shorter than a step, and 0 : once at each step from the first, never caught up.
            std::vector<int> each(static_cast<std::size_t>(steps));
            for (int i = 0; i < steps; ++i)
                each[static_cast<std::size_t>(i)] = i + 1;
            CHECK(d.stepsOf("short") == each);
            CHECK(d.stepsOf("zero") == each);
            // 0.04 s = 2.4 steps : the first step that reaches each time of the grid.
            const std::vector<int> odd = d.stepsOf("odd");
            REQUIRE(odd.size() >= 5);
            CHECK(std::vector<int>(odd.begin(), odd.begin() + 5) == std::vector<int>{3, 5, 8, 10, 12});
            CHECK(static_cast<int>(odd.size()) == steps * 10 / 24); // the k with ceil(2.4 k) <= steps
            // Set in `fixedUpdate` with 0 : the end of that step, then each step.
            const std::vector<int> late = d.stepsOf("from step 10");
            REQUIRE(!late.empty());
            CHECK(late.front() == 10);
            CHECK(static_cast<int>(late.size()) == steps - 9);
            CHECK(d.count("not on the main thread") == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-35 repeat: dropped when the scene is left (stop() included), refused from a thread ; a monitor's go on")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend, false);
            d.game.addMonitor<Ticker>();
            d.start("leaving repeat");
            d.frames(13); // steps 1 to 13 at least : the scene's ran at 6 and 12
            const int before = d.count("scene repeat");
            CHECK(before >= 2);
            static_cast<LeavingRepeat *>(d.game.scene())->changeScene("other");
            d.frames(80);
            CHECK(d.count("scene repeat") == before);
            CHECK(d.count("from stop") == 0);
            CHECK(d.count("from a thread") == 0);
            const std::vector<int> monitor = d.stepsOf("monitor repeat");
            REQUIRE(monitor.size() >= 2);
            CHECK(monitor[0] == 30); // its grid, whatever the scenes did meanwhile
            CHECK(monitor[1] == 60);
            CHECK(d.game.error().empty()); // a lenient game : the call from the thread is only logged
        }
    }

    TEST_CASE("API-38 Timer: stop() before the time, after the end, from its own code, at the same step ; never from a thread")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend, false);
            d.start("stopping");
            auto &scene = *static_cast<Stopping *>(d.game.scene());
            CHECK(static_cast<bool>(scene.stoppedAfter));
            CHECK_FALSE(scene.stoppedAfter.done());
            d.frames(17);
            REQUIRE(d.seen().steps >= 15);
            // Ran at its time : done, not stopped ; `stop()` after the end changes nothing.
            CHECK(d.stepsOf("ended after") == std::vector<int>{15});
            CHECK(scene.endedAfter.done());
            CHECK_FALSE(scene.endedAfter.stopped());
            scene.endedAfter.stop();
            CHECK_FALSE(scene.endedAfter.stopped());
            CHECK(scene.endedAfter.done());
            // Stopped at step 10 : done and stopped at once.
            CHECK(d.count("stopped ok") == 1);
            CHECK(d.count("stopped wrong") == 0);
            // Its own code : the third run (steps 3, 6, 9), not done inside its call, nothing after.
            CHECK(d.stepsOf("self repeat") == std::vector<int>{3, 6, 9});
            CHECK(d.count("running inside") == 1);
            CHECK(scene.selfRepeat.done());
            CHECK(scene.selfRepeat.stopped());
            CHECK(d.stepsOf("self form") == std::vector<int>{1, 2});
            CHECK(scene.selfForm.done());
            d.frames(70); // past 1 s
            CHECK(d.count("stopped after") == 0);
            CHECK(d.stepsOf("stopped repeat") == std::vector<int>{6, 12, 18});
            CHECK(scene.stoppedRepeat.done());
            CHECK(d.count("same step") == 0); // stopped by a wait that ran before it in the same step
            CHECK(scene.sameStep.done());
            CHECK(d.count("ignored") == 1);
            CHECK(d.stepsOf("self repeat") == std::vector<int>{3, 6, 9});
            CHECK(d.stepsOf("self form") == std::vector<int>{1, 2});
            CHECK(scene.threadTimerEmpty.load()); // `after` from a thread : refused, an empty `Timer` (done)
            // An empty `Timer` : done, `stop()` does nothing.
            const Timer empty;
            CHECK(empty.done());
            CHECK_FALSE(static_cast<bool>(empty));
            empty.stop();
            CHECK_FALSE(empty.stopped());
            CHECK(d.count("not on the main thread") == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-38 Timer of every: no call starts after stop() ; the call running ends, then done ; stop() from its own code")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend, false);
            d.start("stopping");
            d.frames(1);
            auto &scene = *static_cast<Stopping *>(d.game.scene());
            const auto waitFor = [](const auto &ready)
            {
                for (int i = 0; i < 2000 && !ready(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return ready();
            };
            REQUIRE(waitFor([&] { return scene.ticks.load() >= 5; }));
            CHECK(static_cast<bool>(scene.tick));
            scene.tick.stop();
            const bool doneAtOnce = scene.tick.done(); // false only if a call was running
            const int atStop = scene.ticks.load();
            CHECK(scene.tick.stopped());
            REQUIRE(waitFor([&] { return scene.tick.done(); }));
            const int atDone = scene.ticks.load();
            CHECK(atDone <= atStop + (doneAtOnce ? 0 : 1));             // at most the call that was running
            std::this_thread::sleep_for(std::chrono::milliseconds(30)); // 30 periods
            CHECK(scene.ticks.load() == atDone);
            // Its own code : the third call, none after.
            REQUIRE(waitFor([&] { return scene.selfTick.done(); }));
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            CHECK(scene.selfTicks.load() == 3);
            CHECK(scene.selfTick.stopped());
            d.frames(2); // `every` again : the thread of the stopped one is joined and dropped
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-38 Timer after its scene is left : done, stop() does nothing ; a monitor's goes on")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend, false);
            d.start("stopping");
            d.frames(5);
            auto &scene = *static_cast<Stopping *>(d.game.scene());
            const Timer kept = scene.stoppedRepeat; // a copy names the same timer
            const Timer keptTick = scene.tick;
            const Timer keptAfter = scene.stoppedAfter;
            CHECK_FALSE(kept.done());
            CHECK_FALSE(keptTick.done());
            static_cast<Stopping *>(d.game.scene())->changeScene("other");
            d.frames(3);
            REQUIRE(d.game.sceneName() == "other");
            CHECK(kept.done()); // its scene left : dropped, never run again
            CHECK(keptTick.done());
            CHECK(keptAfter.done());
            CHECK_FALSE(kept.stopped());
            kept.stop(); // no effect, no crash : the scene is gone
            keptTick.stop();
            CHECK_FALSE(kept.stopped());
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-31 onEnd runs once when the sound has played out, in the picture that sees it, after update")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend);
            d.start("player");
            Player &p = d.player();
            std::vector<SoundEnd> whys;
            Sound once = p.playSound(d.seen().tone);
            CHECK(&once.onEnd([&] { record(d.seen(), "finished"); }) == &once); // chains
            Sound told = p.playSound(d.seen().tone).onEnd([&](SoundEnd why) { whys.push_back(why); });
            int pictures = 0;
            while (once.playing() && pictures < 30)
            {
                CHECK(d.count("finished") == 0);
                d.frames();
                ++pictures;
            }
            CHECK((pictures == 6 || pictures == 7));             // a tenth of a second (the first picture may count no time)
            CHECK(d.count("finished") == 1);                     // in the picture where it is over
            CHECK(d.seen().atUpdate.back() == d.seen().updates); // after `update` of that picture
            CHECK(whys == std::vector<SoundEnd>{SoundEnd::Finished});
            d.frames(30);
            CHECK(d.count("finished") == 1);
            CHECK(whys.size() == 1);

            // Replaced : the last one runs. On an empty sound or one already seen over : nothing.
            Sound twice = p.playSound(d.seen().tone);
            twice.onEnd([&] { record(d.seen(), "first"); }).onEnd([&] { record(d.seen(), "second"); });
            Sound none;
            none.onEnd([&] { record(d.seen(), "none"); });
            once.onEnd([&] { record(d.seen(), "too late"); });
            d.frames(10);
            CHECK(d.count("first") == 0);
            CHECK(d.count("second") == 1);
            CHECK(d.count("none") == 0);
            CHECK(d.count("too late") == 0);
            CHECK(d.count("not on the main thread") == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-31 onEnd: a sound stopped is not finished ; the second form is told why ; a loop never finishes")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend);
            d.start("player");
            Player &p = d.player();
            const std::string tone = d.seen().tone;
            std::vector<std::string> whys;
            const auto told = [&](std::string name)
            { return [&whys, name](SoundEnd why) { whys.push_back(name + (why == SoundEnd::Finished ? " finished" : " stopped")); }; };
            Sound loop = p.playSound(tone, Loop).onEnd([&] { record(d.seen(), "loop finished"); });
            Sound stopped = p.playSound(tone, Loop).onEnd(told("stop"));
            Sound faded = p.playSound(tone, Loop).onEnd(told("fadeOut"));
            Sound all = p.playMusic(tone).onEnd(told("stopSounds")); // loops : music
            const Entity car = p.cube({.position = {0, 0, -4}});
            d.game.setSoundsAfterDestroy({.keep = false});
            Sound engine = p.playSoundOn(tone, car, Loop).onEnd(told("afterDestroy"));
            d.frames(20);
            CHECK(whys.empty()); // loops : never over by themselves
            stopped.stop();
            faded.fadeOut(0.05f);
            p.destroy(car);
            d.frames(8);
            std::sort(whys.begin(), whys.end());
            CHECK(whys == std::vector<std::string>{"afterDestroy stopped", "fadeOut stopped", "stop stopped"});
            p.stopSounds();
            d.frames();
            CHECK(whys.back() == "stopSounds stopped");
            CHECK(d.count("loop finished") == 0); // stopped too : the first form says nothing
            CHECK_FALSE(loop.playing());
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-31 onEnd is dropped at a change of scene (a monitor's sound too) and at detach : never after its scene")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven d(backend);
            d.game.addMonitor<Watch>();
            d.start("player");
            Player &p = d.player();
            p.playSound(d.seen().tone, Loop).onEnd([&](SoundEnd) { record(d.seen(), "changed"); });
            // Over in the same picture as the change : dropped as well (the scene is gone before the sounds are looked at).
            p.playSound(d.seen().tone).onEnd([&] { record(d.seen(), "finished while leaving"); });
            d.frames(5);
            p.changeScene("player");
            d.frames(20);
            CHECK(d.count("changed") == 0);
            CHECK(d.count("finished while leaving") == 0);
            CHECK(d.count("monitor sound") == 0);
            d.player().playSound(d.seen().tone, Loop).onEnd([&](SoundEnd) { record(d.seen(), "detached"); });
            d.game.detach();
            CHECK(d.count("detached") == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-31 a music at random times : onEnd, random and after together, the same at each run")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            const auto run = [backend]
            {
                Driven d(backend);
                d.game.setRandomSeed(2026);
                d.start("radio");
                d.frames(90); // 1.5 s : a tenth of a second of music, then 50 to 100 ms of silence, and again
                CHECK(d.game.error().empty());
                return std::pair{d.seen().plays, d.seen().waited};
            };
            const auto first = run();
            CHECK(first.first >= 6);
            CHECK(first.second.size() + 1 >= static_cast<std::size_t>(first.first));
            for (const double wait : first.second)
                CHECK((wait >= 0.05 && wait < 0.1));
            CHECK(run() == first);
        }
    }
}
