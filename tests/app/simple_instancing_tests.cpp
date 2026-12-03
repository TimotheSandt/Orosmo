// API-26 : plus de gel quand une forme est ajoutée, une forme = un appel de dessin. Programmes récepteurs partagés (aucune
// compilation de shader ni création de pipeline pour une forme d'un genre déjà vu), formes de l'API simple instanciées (un appel
// par (genre, matériau), ombres comprises), compteurs d'appels de dessin, préchauffage. GPU (headless), OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"

#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/renderer/shadow_feature.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

app::ApplicationSettings settings26(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-26 test";
    s.width = 160;
    s.height = 120;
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

struct Steps26
{
    std::function<void(Scene &)> start;
    std::function<void(Scene &)> update;
};

struct Probe26 : Scene
{
    void start() override
    {
        if (data<Steps26>().start)
            data<Steps26>().start(*this);
    }
    void update(float) override
    {
        if (data<Steps26>().update)
            data<Steps26>().update(*this);
    }
    using Scene::ambientLight;
    using Scene::cube;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::sphere;
    using Scene::sunLight;
};

struct Driven26
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven26(rhi::Backend backend) : game(settings26(backend, &clock)) {}
    ~Driven26() { game.detach(); }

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
    // One picture ; its duration (milliseconds, wall clock).
    double frame()
    {
        clock.advance(std::chrono::microseconds(16667));
        const auto begin = std::chrono::steady_clock::now();
        auto frame = application->frame();
        const auto end = std::chrono::steady_clock::now();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
        return std::chrono::duration<double, std::milli>(end - begin).count();
    }
    std::size_t programs() const { return application->renderContext().library().programCount(); }
    std::size_t pipelines() const { return application->renderContext().pipelines().size(); }
};

// A ground, a sun that casts shadows (`cached` : what does not move is kept), an ambient light, the camera.
void lightScene(Probe26 &s, bool cached = true)
{
    s.plane({.size = {30.0f, 1.0f, 30.0f}, .color = Color::green});
    s.sunLight({-0.5f, -0.8f, -0.4f}).setShadow(cached ? Shadow::Cached : Shadow::Uncached);
    s.ambientLight(0.3f);
    s.placeCamera({0.0f, 6.0f, 14.0f}, {0.0f, 1.0f, 0.0f});
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-26 adding shadowed shapes compiles no shader and builds no pipeline once a kind was seen")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven26 d(backend);
            int wanted = 0; // balls to add in the next update
            d.game.data<Steps26>().start = [](Scene &scene) {
                auto &s = static_cast<Probe26 &>(scene);
                lightScene(s);
                s.sphere({.position = {0.0f, 4.0f, 0.0f}, .color = Color::orange}).setShadow(Shadow::Dynamic);
            };
            d.game.data<Steps26>().update = [&](Scene &scene) {
                auto &s = static_cast<Probe26 &>(scene);
                for (; wanted > 0; --wanted)
                {
                    const float x = static_cast<float>(s.objectCount() % 9) - 4.0f;
                    s.sphere({.position = {x, 4.0f, 0.0f}, .color = Color::random()}).setShadow(Shadow::Dynamic);
                }
            };
            d.game.enableShadows();
            d.game.addScene<Probe26>("probe");
            d.start("probe");
            for (int i = 0; i < 4; ++i)
                d.frame();
            const std::size_t programs = d.programs();
            const std::size_t pipelines = d.pipelines();
            std::vector<double> added; // duration of the picture that added ball n (n = 2, 3 ...)
            for (int n = 0; n < 50; ++n)
            {
                wanted = 1;
                added.push_back(d.frame());
            }
            const double worst = *std::max_element(added.begin(), added.end());
            std::printf("API-26 [%s] picture adding ball 2: %.2f ms, ball 3: %.2f ms, ball 51: %.2f ms, worst: %.2f ms; programs %zu -> %zu, "
                        "pipelines %zu -> %zu\n",
                        rhi::toString(backend), added[0], added[1], added[49], worst, programs, d.programs(), pipelines, d.pipelines());
            CHECK(d.programs() == programs);
            CHECK(d.pipelines() == pipelines);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-26 a hundred shadowed balls: draw calls of the picture and of the shadows")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven26 d(backend);
            d.game.data<Steps26>().start = [](Scene &scene) {
                auto &s = static_cast<Probe26 &>(scene);
                lightScene(s, false); // every cascade redrawn when due : the draw calls of the shadows are counted
                for (int i = 0; i < 100; ++i)
                    s.sphere({.position = {static_cast<float>(i % 10) - 4.5f, 0.5f, static_cast<float>(i / 10) - 4.5f},
                              .size = Vec3{0.8f},
                              .color = Color::random()})
                        .setShadow(Shadow::Dynamic);
            };
            d.game.enableShadows();
            d.game.addScene<Probe26>("probe");
            d.start("probe");
            const auto *shadows = d.application->shadows();
            REQUIRE(shadows != nullptr);
            std::uint32_t shadowDraws = 0; // the most in one picture : cascades are redrawn one picture in 1, 2 or 4
            std::uint32_t casterInstances = 0;
            for (int i = 0; i < 6; ++i)
            {
                d.frame();
                shadowDraws = std::max(shadowDraws, shadows->stats().drawCalls);
                casterInstances = std::max(casterInstances, shadows->stats().casterInstances);
            }
            const app::SceneRenderStats &stats = d.application->sceneSystem().stats();
            std::printf("API-26 [%s] 100 balls and a ground: %u single draws, %u instanced draws (%u instances), %u shadow draws (%u caster "
                        "instances)\n",
                        rhi::toString(backend), stats.meshDraws, stats.instancedBatches, stats.instances, shadowDraws, casterInstances);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
