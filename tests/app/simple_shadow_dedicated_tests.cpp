// M10 L8 : ombres dédiées de l'API simple (`setShadow(Shadow::Dedicated)`) : sous un projecteur et une ponctuelle (G620), réglage par
// entité quand deux formes partagent un maillage (G620), cadre qui suit la pose d'un modèle animé (G621). GPU (headless) : OpenGL
// et Vulkan.
#include <doctest/doctest.h>

#include "app/animated_arm.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/assets/model.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/scene/world.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

struct StepsL8
{
    std::function<void(Scene &)> start;
};

struct ProbeL8 : Scene
{
    void start() override
    {
        if (data<StepsL8>().start)
            data<StepsL8>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::cube;
    using Scene::model;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::play;
    using Scene::pointLight;
    using Scene::setShadow;
    using Scene::spotLight;
    using Scene::sunLight;
};

app::ApplicationSettings settingsL8(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "m10-l8 test";
    s.width = 128;
    s.height = 128;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    return s;
}

// Un jeu, une scène dont `start` est donné, une image lue après quelques images.
struct DrivenL8
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    DrivenL8(rhi::Backend backend, bool shadows, std::function<void(Scene &)> start) : game(settingsL8(backend, &clock))
    {
        game.addScene<ProbeL8>("probe");
        if (shadows)
            game.enableShadows();
        game.data<StepsL8>().start = std::move(start);
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "probe");
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    ~DrivenL8() { game.detach(); }
    DrivenL8(const DrivenL8 &) = delete;
    DrivenL8 &operator=(const DrivenL8 &) = delete;

    orosmo::renderer::Image picture()
    {
        for (int i = 0; i < 4; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
        }
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        CHECK(application->device().validationErrorCount() == 0);
        CHECK(game.error().empty());
        return *image;
    }
    const orosmo::renderer::ShadowStats &stats() { return application->shadows()->stats(); }
};

// Débogage : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dumpL8(const orosmo::renderer::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        (void)orosmo::renderer::savePng(image, std::filesystem::path(folder) / (name + ".png"));
}

// Pixels nettement plus sombres dans `with` que dans `without`, colonnes [x0, x1).
std::size_t darker(const orosmo::renderer::Image &with, const orosmo::renderer::Image &without, std::uint32_t x0, std::uint32_t x1)
{
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < with.height; ++y)
        for (std::uint32_t x = x0; x < x1; ++x)
        {
            const std::size_t i = (static_cast<std::size_t>(y) * with.width + x) * 4;
            count += with.rgba[i] + 20 < without.rgba[i] ? 1u : 0u;
        }
    return count;
}

// Le bras de tests/app/animated_arm.hpp, avec un clip « reach » qui porte le coude à 3 m sur le côté (hors de la sphère au repos).
orosmo::assets::Model makeReachingArm()
{
    namespace as = orosmo::assets;
    as::Model m = tests::makeArm39();
    as::AnimationData reach;
    reach.name = "reach";
    reach.duration = 1.0f;
    as::AnimationChannel channel;
    channel.node = 2;
    channel.path = as::AnimationPath::kTranslation;
    channel.interpolation = as::Interpolation::kLinear;
    channel.componentCount = 3;
    channel.times = {0.0f, 1.0f};
    channel.values = {3.0f, 0.75f, 0.0f, 3.0f, 0.75f, 0.0f};
    reach.channels.push_back(std::move(channel));
    m.animations.push_back(std::move(reach));
    return m;
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10-L8 two alike shapes keep their own shadow setting : one dedicated, the other ordinary, both cast (G620)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            for (const int hero : {-1, 0, 1})
            {
                CAPTURE(hero);
                Entity boxes[2]{};
                const auto start = [&](Scene &scene)
                {
                    ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                    s.plane({.size = {20.0f, 1.0f, 20.0f}});
                    for (int i = 0; i < 2; ++i)
                    {
                        const float x = i == 0 ? -3.0f : 3.0f;
                        boxes[i] = s.cube({.position = {x, 1.2f, 0.0f}, .size = {0.5f, 2.0f, 0.5f}, .color = Color::grey});
                        boxes[i].setInstanced(false); // drawn alone, same size and colour
                    }
                    if (hero >= 0)
                        s.setShadow(boxes[hero], Shadow::Dedicated);
                    s.sunLight({0.6f, -1.0f, 0.3f});
                    s.ambientLight(0.2f);
                    s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
                };
                DrivenL8 lit(backend, false, start);
                const auto unshadowed = lit.picture();
                DrivenL8 d(backend, true, start);
                const auto shadowed = d.picture();
                dumpL8(shadowed, "l8-shared-" + std::to_string(hero));
                CHECK(d.stats().dedicatedViews == (hero >= 0 ? 1u : 0u));
                // Each cube casts its shadow where it is, dedicated or not (a mesh shared between entities : application_tests).
                CHECK(darker(shadowed, unshadowed, 0, 64) > 30);
                CHECK(darker(shadowed, unshadowed, 64, 128) > 30);
            }
        }
    }

    TEST_CASE("M10-L8 a dedicated shadow under a spot light and under a point light (G620)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            for (const bool dedicated : {false, true})
            {
                CAPTURE(dedicated);
                const auto start = [dedicated](Scene &scene)
                {
                    ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                    s.plane({.size = {20.0f, 1.0f, 20.0f}});
                    const Entity post = s.cube({.position = {0.0f, 1.5f, 0.0f}, .size = {1.0f, 3.0f, 1.0f}, .color = Color::grey});
                    if (dedicated)
                        s.setShadow(post, Shadow::Dedicated);
                    s.spotLight({-3.0f, 5.0f, 0.0f}, {0.5f, -1.0f, 0.0f}, 60.0f, Color::white, 1.0f, 100.0f);
                    s.pointLight({3.0f, 5.0f, 0.0f}, Color::white, 1.0f, 100.0f).setShadow(Shadow::Cast);
                    s.ambientLight(0.0f);
                    s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
                };
                DrivenL8 lit(backend, false, start);
                const auto unshadowed = lit.picture();
                DrivenL8 d(backend, true, start);
                const auto shadowed = d.picture();
                dumpL8(shadowed, std::string("l8-local-") + (dedicated ? "dedicated" : "ordinary"));
                CHECK(d.stats().dedicatedViews == (dedicated ? 2u : 0u)); // one under each light
                CHECK(d.application->shadows()->gpuData().points.y == (dedicated ? 2.0f : 0.0f));
                CHECK(d.application->shadows()->gpuData().atlas.w == 0.0f); // no sun
                CHECK(darker(shadowed, unshadowed, 64, 128) > 300);         // the spot (left) casts to the right (about 650 pixels)
                CHECK(darker(shadowed, unshadowed, 0, 64) > 300);           // the point light (right) to the left
            }
        }
    }

    TEST_CASE("M10-L8 an animated model's dedicated shadow is framed on its pose : a part that leaves the rest frame is not cut (G621)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            const auto start = [](bool dedicated)
            {
                return [dedicated](Scene &scene)
                {
                    ProbeL8 &s = static_cast<ProbeL8 &>(scene);
                    s.plane({.size = {20.0f, 1.0f, 20.0f}});
                    const Entity arm = s.model(makeReachingArm(), {.position = {0.0f, 0.5f, 0.0f}});
                    s.play(arm, "reach");
                    if (dedicated)
                        s.setShadow(arm, Shadow::Dedicated);
                    s.sunLight({0.0f, -1.0f, 0.8f}); // across the arm (a quad in the x-y plane) : its shadow goes to +z
                    s.ambientLight(0.2f);
                    s.placeCamera({1.5f, 6.0f, 0.01f}, {1.5f, 0.0f, 0.0f}); // about 12 pixels a metre, x = 1.5 m in the middle
                };
            };
            DrivenL8 lit(backend, false, start(false));
            const auto unshadowed = lit.picture();
            DrivenL8 ordinary(backend, true, start(false));
            const auto cascades = ordinary.picture();
            DrivenL8 d(backend, true, start(true));
            const auto dedicated = d.picture();
            dumpL8(cascades, "l8-reach-ordinary");
            dumpL8(dedicated, "l8-reach-dedicated");
            CHECK(d.stats().dedicatedViews == 1);
            // The frame holds the elbow, 3 m aside : radius of the view = texel × (side - 10) / 2.
            const auto &shadows = *d.application->shadows();
            const float side = static_cast<float>(shadows.settings().dedicatedResolution - 10u);
            const float radius = shadows.gpuData().dedicated[0].params.x * side * 0.5f;
            CHECK(radius > 1.5f);
            // The shadow of the moved part (x from 2.75 to 3.25 m), out of the rest frame : there with the cascades, there with the
            // dedicated shadow (columns from x = 2 m).
            const std::size_t far = darker(cascades, unshadowed, 70, 128);
            const std::size_t seen = darker(dedicated, unshadowed, 70, 128);
            CAPTURE(far);
            CAPTURE(seen);
            CHECK(far > 30);
            CHECK(seen * 2 > far);
        }
    }
}
