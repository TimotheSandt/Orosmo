// API-26 : plus de gel quand une forme est ajoutée, une forme = un appel de dessin. Programmes récepteurs partagés (aucune
// compilation de shader ni création de pipeline pour une forme d'un genre déjà vu), formes de l'API simple instanciées (un appel
// par (genre, matériau), ombres comprises), compteurs d'appels de dessin, préchauffage. GPU (headless), OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"

#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/shader_library.hpp>
#include <orosmo/renderer/shadow_feature.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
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
    using Scene::destroy;
    using Scene::frameStats;
    using Scene::instancedOf;
    using Scene::model;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::setPosition;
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

// A one-mesh model (a box), for what concerns models.
orosmo::assets::Model boxModel()
{
    namespace as = orosmo::assets;
    orosmo::renderer::MeshBuilder builder;
    builder.addBox(glm::vec3(0.5f), glm::vec4(1.0f));
    as::MeshPrimitive primitive;
    for (const auto &vertex : builder.vertices())
    {
        primitive.positions.push_back(vertex.position);
        primitive.normals.push_back(vertex.normal);
        primitive.uv0.push_back(vertex.uv);
    }
    primitive.indices = builder.indices();
    as::Model model;
    model.meshes.push_back({"box", {primitive}});
    model.materials.push_back({});
    model.nodes.resize(1);
    model.nodes[0].mesh = 0;
    model.scenes.push_back({"scene", {0}});
    model.defaultScene = 0;
    return model;
}

// Shapes of every kind, sizes that are not uniform, a ground that receives : drawn instanced or each alone (`alone`).
orosmo::renderer::Image shapesPicture(rhi::Backend backend, bool alone, bool shadows)
{
    Driven26 d(backend);
    d.game.data<Steps26>().start = [alone](Scene &scene)
    {
        auto &s = static_cast<Probe26 &>(scene);
        std::vector<Entity> made;
        made.push_back(s.plane({.size = {12.0f, 1.0f, 9.0f}, .color = Color::green}));
        made.push_back(s.cube({.position = {-2.0f, 0.75f, 0.0f}, .size = {1.0f, 1.5f, 0.6f}, .color = Color::blue}));
        made.push_back(s.sphere({.position = {1.0f, 1.2f, 0.5f}, .size = {1.6f, 0.9f, 1.2f}, .color = Color::orange}));
        made.push_back(s.cube({.position = {2.5f, 0.5f, -1.5f}, .color = Color::red}).setShadow(Shadow::Static));
        made.push_back(
            s.sphere({.position = {-0.5f, 2.5f, -1.0f}, .size = Vec3{0.7f}, .color = Color::purple}).setShadow(Shadow::Dedicated));
        made.push_back(
            s.plane({.position = {0.0f, 0.01f, 3.0f}, .size = {2.0f, 1.0f, 2.0f}, .color = Color::yellow}).setShadow(Shadow::NoReceive));
        for (const Entity &e : made)
            if (alone)
                e.setInstanced(false);
        s.sunLight({-0.5f, -0.8f, -0.4f});
        s.ambientLight(0.25f);
        s.placeCamera({0.0f, 6.0f, 9.0f}, {0.0f, 0.5f, 0.0f});
    };
    if (shadows)
        d.game.enableShadows();
    d.game.addScene<Probe26>("probe");
    d.start("probe");
    for (int i = 0; i < 5; ++i)
        d.frame();
    auto image = d.application->readOutput();
    REQUIRE(image.has_value());
    CHECK(d.application->device().validationErrorCount() == 0);
    CHECK(d.game.error().empty());
    const app::SceneRenderStats &stats = d.application->sceneSystem().stats();
    if (alone)
    {
        CHECK(stats.meshDraws == 6);
        CHECK(stats.instancedBatches == 0);
    }
    else
    {
        CHECK(stats.meshDraws == 0);
        CHECK(stats.instancedBatches == 3); // planes, cubes, spheres
        CHECK(stats.instances == 6);
    }
    return *image;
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
            d.game.data<Steps26>().start = [](Scene &scene)
            {
                auto &s = static_cast<Probe26 &>(scene);
                lightScene(s);
                s.sphere({.position = {0.0f, 4.0f, 0.0f}, .color = Color::orange}).setShadow(Shadow::Dynamic);
            };
            d.game.data<Steps26>().update = [&](Scene &scene)
            {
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
            std::printf(
                "API-26 [%s] picture adding ball 2: %.2f ms, ball 3: %.2f ms, ball 51: %.2f ms, worst: %.2f ms; programs %zu -> %zu, "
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
            d.game.data<Steps26>().start = [](Scene &scene)
            {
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
            std::printf(
                "API-26 [%s] 100 balls and a ground: %u single draws, %u instanced draws (%u instances), %u shadow draws (%u caster "
                "instances)\n",
                rhi::toString(backend), stats.meshDraws, stats.instancedBatches, stats.instances, shadowDraws, casterInstances);
            // One call for the balls, one for the ground ; their shadows : one call per view (4 cascades at most in a picture).
            CHECK(stats.meshDraws == 0);
            CHECK(stats.instancedBatches == 2);
            CHECK(stats.instances == 101);
            CHECK(stats.instancedCasters == 100);
            CHECK(shadowDraws >= 1);
            CHECK(shadowDraws <= 4);
            CHECK(casterInstances >= 100);
            // The same counts, for the game : `frameStats()` (of the previous picture).
            d.frame();
            const FrameStats frame = static_cast<Probe26 &>(*d.game.scene()).frameStats();
            CHECK(frame.drawCalls == 2);
            CHECK(frame.instances == 101);
            CHECK(frame.shadowDrawCalls <= 4);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-26 warm-up: the first cube, sphere and plane of a scene compile nothing; without it they do")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const bool warm : {true, false})
            {
                CAPTURE(rhi::toString(backend));
                CAPTURE(warm);
                Driven26 d(backend);
                int step = 0;
                d.game.data<Steps26>().start = [](Scene &scene)
                {
                    auto &s = static_cast<Probe26 &>(scene);
                    s.sunLight({-0.5f, -0.8f, -0.4f});
                    s.placeCamera({0.0f, 4.0f, 8.0f}, {0.0f, 0.5f, 0.0f});
                };
                d.game.data<Steps26>().update = [&](Scene &scene)
                {
                    auto &s = static_cast<Probe26 &>(scene);
                    if (step == 1)
                        s.cube({.position = {-1.5f, 0.5f, 0.0f}});
                    else if (step == 2)
                        s.sphere({.position = {0.0f, 0.5f, 0.0f}}).setShadow(Shadow::Static);
                    else if (step == 3)
                        s.plane({.size = {6.0f, 1.0f, 6.0f}});
                    else if (step == 4)
                        s.sphere({.position = {1.5f, 0.5f, 0.0f}}).setShadow(Shadow::Dedicated);
                };
                d.game.enableShadows().setWarmUp(warm);
                CHECK(d.game.warmUp() == warm);
                d.game.addScene<Probe26>("probe");
                d.start("probe");
                d.frame();
                d.frame();
                const std::size_t programs = d.programs();
                const std::size_t pipelines = d.pipelines();
                for (step = 1; step <= 5; ++step)
                    d.frame();
                if (warm)
                {
                    CHECK(d.programs() == programs);
                    CHECK(d.pipelines() == pipelines);
                }
                else
                {
                    CHECK(d.programs() > programs);   // the receiving variants, at the first shape
                    CHECK(d.pipelines() > pipelines); // its pipelines, at its first picture
                }
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
    }

    TEST_CASE("API-26 instanced shapes look like shapes drawn alone, shadows included")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
            for (const bool shadows : {false, true})
            {
                CAPTURE(rhi::toString(backend));
                CAPTURE(shadows);
                const orosmo::renderer::Image together = shapesPicture(backend, false, shadows);
                const orosmo::renderer::Image alone = shapesPicture(backend, true, shadows);
                REQUIRE(together.rgba.size() == alone.rgba.size());
                std::size_t different = 0;
                int worst = 0;
                for (std::size_t i = 0; i < together.rgba.size(); ++i)
                {
                    const int gap = std::abs(int(together.rgba[i]) - int(alone.rgba[i]));
                    worst = std::max(worst, gap);
                    different += gap > 8 ? 1u : 0u;
                }
                std::printf("API-26 [%s] shapes instanced or alone (shadows %s): %zu channels differ by more than 8, worst %d\n",
                            rhi::toString(backend), shadows ? "on" : "off", different, worst);
                // Same meshes, same programs but for the source of the matrices : rounding only (a few pixels of edges).
                CHECK(different <= together.rgba.size() / 200);
            }
    }

    TEST_CASE("API-26 setInstanced: a shape drawn alone and back; models refused")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven26 d(backend);
            Entity ball, crate, statue;
            d.game.data<Steps26>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe26 &>(scene);
                lightScene(s);
                ball = s.sphere({.position = {0.0f, 1.0f, 0.0f}});
                crate = s.cube({.position = {2.0f, 0.5f, 0.0f}, .color = Color::red});
                statue = s.model(boxModel(), {.position = {-2.0f, 0.5f, 0.0f}});
            };
            d.game.enableShadows();
            d.game.addScene<Probe26>("probe");
            d.start("probe");
            d.frame();
            auto &scene = static_cast<Probe26 &>(*d.game.scene());
            CHECK(scene.instancedOf(ball));
            CHECK(scene.instancedOf(crate));
            CHECK_FALSE(scene.instancedOf(statue));
            const app::SceneRenderStats &stats = d.application->sceneSystem().stats();
            CHECK(stats.instancedBatches == 3); // ground, ball, crate : one call per kind
            CHECK(stats.meshDraws == 0);
            ball.setInstanced(false);
            CHECK_FALSE(scene.instancedOf(ball));
            d.frame();
            CHECK(stats.meshDraws == 1);
            CHECK(stats.instancedBatches == 2);
            CHECK(stats.instances == 2);
            ball.setInstanced(true);
            CHECK(scene.instancedOf(ball));
            statue.setInstanced(true); // a model : refused (logged), nothing changes
            CHECK_FALSE(scene.instancedOf(statue));
            d.frame();
            CHECK(stats.meshDraws == 0);
            CHECK(stats.instancedBatches == 3);
            // A shape destroyed while drawn alone : its mesh goes back for the next identical one.
            crate.setInstanced(false);
            d.frame();
            crate.destroy();
            d.frame();
            CHECK(stats.meshDraws == 0);
            CHECK(stats.instances == 2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-26 static shapes: one instanced batch kept in the shadow cache while a ball moves")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven26 d(backend);
            Entity ball;
            float y = 4.0f;
            d.game.data<Steps26>().start = [&](Scene &scene)
            {
                auto &s = static_cast<Probe26 &>(scene);
                lightScene(s); // a cached sun
                for (int i = 0; i < 30; ++i)
                    s.cube({.position = {static_cast<float>(i % 6) * 1.5f - 4.0f, 0.5f, static_cast<float>(i / 6) * 1.5f - 4.0f}})
                        .setShadow(Shadow::Static);
                ball = s.sphere({.position = {0.0f, y, 0.0f}});
            };
            d.game.data<Steps26>().update = [&](Scene &scene)
            {
                y -= 0.02f;
                static_cast<Probe26 &>(scene).setPosition(ball, {0.0, y, 0.0});
            };
            d.game.enableShadows();
            d.game.addScene<Probe26>("probe");
            d.start("probe");
            for (int i = 0; i < 8; ++i) // every cascade drawn once
                d.frame();
            const auto *shadows = d.application->shadows();
            REQUIRE(shadows != nullptr);
            std::uint32_t staticRedraws = 0;
            std::uint32_t movableRedraws = 0;
            for (int i = 0; i < 8; ++i)
            {
                d.frame();
                staticRedraws += shadows->stats().staticRedraws;
                movableRedraws += shadows->stats().movableRedraws;
            }
            CHECK(staticRedraws == 0); // the fixed cubes stay in the cache
            CHECK(movableRedraws > 0); // the ball is drawn over it
            CHECK(d.application->sceneSystem().stats().instancedCasters == 31);
            CHECK(d.application->sceneSystem().stats().instancedBatches == 3); // ground, cubes, ball
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
