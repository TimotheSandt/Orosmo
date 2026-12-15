// M10 bis L5 (REN-40) : `Game::setTransparencyMode` règle le renderer de l'application (`SceneRenderer::setTransparencyMode`) :
// `Sorted` par défaut, gardé jusqu'à `attach`, appliqué à tout moment ensuite, rendu au défaut par `detach`. Une scène sans
// transparent de `TransparentFeature` donne la même image dans les deux modes (règle 2). GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/oit.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
namespace rd = orosmo::renderer;

namespace
{

struct StepsL5
{
    std::function<void(Scene &)> start;
};

struct ProbeL5 : Scene
{
    void start() override
    {
        if (data<StepsL5>().start)
            data<StepsL5>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::cube;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::sunLight;
};

app::ApplicationSettings settingsL5(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "m10bis-l5 test";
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
    s.maxFrameDelta = std::chrono::seconds(2);
    return s;
}

struct DrivenL5
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit DrivenL5(rhi::Backend backend) : game(settingsL5(backend, &clock)) { game.addScene<ProbeL5>("probe"); }
    ~DrivenL5() { game.detach(); }
    DrivenL5(const DrivenL5 &) = delete;
    DrivenL5 &operator=(const DrivenL5 &) = delete;

    void start()
    {
        game.data<StepsL5>().start = [](Scene &scene)
        {
            ProbeL5 &s = static_cast<ProbeL5 &>(scene);
            s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::grey});
            s.cube({.position = {0.0f, 0.5f, 0.0f}, .color = Color::red});
            s.sunLight({-0.3f, -1.0f, -0.4f}, Color::white, 1.0f);
            s.ambientLight(0.3f);
            s.placeCamera({0.0f, 2.0f, 4.0f}, {0.0f, 0.5f, 0.0f});
        };
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "probe");
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    rd::Image picture()
    {
        for (int i = 0; i < 3; ++i)
        {
            clock.advance(std::chrono::microseconds(16667));
            auto frame = application->frame();
            INFO((frame ? std::string() : frame.error().message));
            REQUIRE(frame.has_value());
        }
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
    rd::TransparencyMode rendererMode() { return application->scene().transparencyMode(); }
};

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE(
        "M10bis-L5 setTransparencyMode : Sorted by default ; kept until attach, applied at once after ; detach gives the default back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            rd::Image sorted;
            {
                DrivenL5 d(backend);
                CHECK((d.game.transparencyMode() == TransparencyMode::Sorted));
                d.start();
                CHECK((d.rendererMode() == rd::TransparencyMode::kSorted));
                sorted = d.picture();
            }
            DrivenL5 d(backend);
            d.game.setTransparencyMode(TransparencyMode::WeightedBlended); // before attach : kept
            CHECK((d.game.transparencyMode() == TransparencyMode::WeightedBlended));
            d.start();
            CHECK((d.rendererMode() == rd::TransparencyMode::kWeightedBlended));
            const rd::Image weighted = d.picture();
            CHECK(weighted.rgba == sorted.rgba); // nothing transparent : the same picture (rule 2)
            d.game.setTransparencyMode(TransparencyMode::Sorted);
            CHECK((d.rendererMode() == rd::TransparencyMode::kSorted));
            d.game.setTransparencyMode(TransparencyMode::WeightedBlended);
            CHECK((d.rendererMode() == rd::TransparencyMode::kWeightedBlended));
            app::Application &application = *d.application;
            d.game.detach();
            CHECK((application.scene().transparencyMode() == rd::TransparencyMode::kSorted));
            CHECK(application.device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
