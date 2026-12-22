// API-29 : bibliothèque de scènes de test (OROSMO_SCENES), construite en plusieurs versions par apps/demo/Makefile
// (-DOROSMO_TEST_SCENES_<v>), chargée et rechargée par tests/app/simple_reload_tests.cpp :
//   v1 : la scène « level » et un moniteur ; compteur +1 par image ;
//   v2 : même classe, autre logique (+10), un champ nouveau (`extra`), un champ retiré (`name`), un champ d'un autre type
//        (`speed` : float -> double) ;
//   v3 : la même classe sans OROSMO_KEEP (+100) : la scène repart.
// API-31 : `start` attend (`after`) et joue un son court avec `onEnd` ; `reloaded()` attend de nouveau. API-35 : `repeat` aussi.
// API-37 : `start` lance un travail (`background`), annulé par un rechargement ; `reloaded()` en relance un.
// API-39 : `start` joue une fois le clip d'un modèle avec `Animation::onEnd`.
// API-38 : les `Timer` de `after`, `repeat` et `every` de `start` sont gardés dans la sonde (hors de la bibliothèque).
// API-42 : un `GpuBuffer` gardé (OROSMO_KEEP) ; v1 le lit à chaque image (lectures oubliées par le rechargement), v2 une fois dans
// `reloaded()`.
#include "probe.hpp"

#include <orosmo/orosmo.hpp>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <span>
#include <vector>

#if defined(OROSMO_TEST_SCENES_v1)
inline constexpr int kVersion = 1;
inline constexpr int kStep = 1;
#elif defined(OROSMO_TEST_SCENES_v2)
inline constexpr int kVersion = 2;
inline constexpr int kStep = 10;
#else
inline constexpr int kVersion = 3;
inline constexpr int kStep = 100;
#endif

struct Inner29
{
    int value = 0;
    std::vector<oro::Vec3> points;
    OROSMO_KEEP(value, points)
};

struct Level29 : oro::Scene
{
    oro::Entity ball{};
    int counter = 0;
#if defined(OROSMO_TEST_SCENES_v1)
    float speed = 0.0f;
    std::string name = "first";
#else
    double speed = 0.0;
#endif
#if !defined(OROSMO_TEST_SCENES_v1)
    int extra = 7;
#endif
    std::vector<int> hits;
    Inner29 inner;
    std::atomic<int> beats{0};
    oro::GpuBuffer cells;
#if defined(OROSMO_TEST_SCENES_v1)
    OROSMO_KEEP(ball, counter, speed, name, hits, inner, beats, cells)
#elif defined(OROSMO_TEST_SCENES_v2)
    OROSMO_KEEP(ball, counter, speed, hits, inner, extra, beats, cells)
#endif

    void readCells()
    {
        cells.read(
            [this](std::span<const float> values)
            {
                ++data<ReloadProbe29>().cellReads;
                data<ReloadProbe29>().cellValue = values.empty() ? -1.0f : values[0];
            });
    }

    void start() override
    {
        ++data<ReloadProbe29>().starts;
        sunLight({-0.5f, -0.8f, -0.4f});
        ball = cube({.position = {0.0f, 1.0f, 0.0f}, .color = oro::Color::orange});
        speed = 1.5;
        inner.points.push_back({1.0f, 2.0f, 3.0f});
        cells = gpuBuffer<float>(8);
        cells.write(std::vector<float>(8, 2.5f));
        // API-38 : their `Timer`s kept in the probe (the executable) : done after a reload.
        data<ReloadProbe29>().everyTimer = every(0.001f, [this] { onMainThread([this] { ++data<ReloadProbe29>().threadTicks; }); });
        // API-31 : code of this version of the library, run later : dropped by a reload.
        data<ReloadProbe29>().afterTimer = after(0.5f, [this] { ++data<ReloadProbe29>().waits; });
        data<ReloadProbe29>().repeatTimer = repeat(0.1f, [this] { ++data<ReloadProbe29>().repeats; }); // API-35 : the same
        // API-37 : a work of this version (`backgroundWorkMs`, 0.3 s by default ; it stops when cancelled) and its `then` :
        // cancelled by a reload.
        background(
            [steps = data<ReloadProbe29>().backgroundWorkMs / 10](oro::Loader &load)
            {
                for (int i = 0; i < steps && !load.stopRequested(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                return kVersion;
            })
            .then(
                [this](int version)
                {
                    ++data<ReloadProbe29>().backgroundThens;
                    data<ReloadProbe29>().backgroundVersion = version;
                });
        if (!data<ReloadProbe29>().tone.empty())
            playSound(data<ReloadProbe29>().tone).onEnd([this] { ++data<ReloadProbe29>().soundEnds; });
        if (!data<ReloadProbe29>().arm.empty())
            play(model(data<ReloadProbe29>().arm), "bend").onEnd([this] { ++data<ReloadProbe29>().animationEnds; });
    }
    void update(float) override
    {
        counter += kStep;
        hits.push_back(counter);
        inner.value += 1;
        ++beats;
        ball.setPosition({0.0f, 1.0f + static_cast<float>(counter) * 0.001f, 0.0f});
        ReloadProbe29 &probe = data<ReloadProbe29>();
        probe.version = kVersion;
        probe.counter = counter;
        probe.speed = static_cast<double>(speed);
#if defined(OROSMO_TEST_SCENES_v1)
        probe.name = name;
#else
        probe.extra = extra;
#endif
        probe.hits = static_cast<int>(hits.size());
        probe.inner = inner.value + static_cast<int>(inner.points.size()) * 1000;
        probe.beats = beats.load();
        probe.ball = ball.index;
        probe.ballExists = ball.exists();
        probe.sawReloadKey = probe.sawReloadKey || keyPressed(oro::Key::F5);
        probe.cellsAlive = static_cast<bool>(cells);
        probe.cellCount = cells.count();
#if defined(OROSMO_TEST_SCENES_v1)
        readCells(); // delivered 3 pictures later : those still waiting are dropped by a reload
#endif
    }
    void stop() override { ++data<ReloadProbe29>().stops; }
    void reloaded() override
    {
        ++data<ReloadProbe29>().reloaded;
        readCells();                                              // API-42 : the kept buffer, read by the new code
        after(0.0f, [this] { ++data<ReloadProbe29>().rearmed; }); // API-31 : set again by the new code
        background([] { return kVersion; }).then([this](int version) { data<ReloadProbe29>().backgroundRearmed = version; }); // API-37
    }
};

struct Monitor29 : oro::Monitor
{
    int ticks = 0;
    OROSMO_KEEP(ticks)

    void start() override { ++data<ReloadProbe29>().monitorStarts; }
    void update(float) override
    {
        ticks += kStep;
        data<ReloadProbe29>().monitorTicks = ticks;
        data<ReloadProbe29>().monitorVersion = kVersion;
    }
};

OROSMO_SCENES(scenes)
{
    scenes.addScene<Level29>("level");
    scenes.addMonitor<Monitor29>();
}
