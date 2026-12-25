// REN-20 (A162 point 10) : effets de caméra et mise à l'échelle dans l'API simple. `Game::setDepthOfField`, `setMotionBlur`,
// `setDynamicResolution` et `setUpscaler` (éteints par défaut, chaînables, bornés : refus journalisé) arrivent au renderer par
// `Application` (plugin ajouté et réglé, mode de mise à l'échelle actif, contrôleur de la résolution dynamique) ; la ligne de commande
// du jeu (`parseArguments` : --dof, --motion-blur, --dynamic-resolution, --upscale, --render-scale) l'emporte. GPU (headless) :
// OpenGL et Vulkan, couches de validation à 0.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/camera_effects.hpp>
#include <orosmo/renderer/dynamic_resolution.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/ssr.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
namespace rd = orosmo::renderer;

namespace
{

struct ProbeCam : Scene
{
    void start() override
    {
        // Un sol, un cube proche et un cube lointain : la mise au point sur le proche floute le lointain.
        plane({.size = {12.0f, 1.0f, 12.0f}, .color = Color::grey});
        cube({.position = {0.0f, 0.5f, 1.5f}, .color = Color::red});
        cube({.position = {1.5f, 0.5f, -4.0f}, .color = Color::blue});
        sunLight({-0.3f, -1.0f, -0.4f}, Color::white, 1.0f);
        ambientLight(0.3f);
        placeCamera({0.0f, 1.5f, 4.5f}, {0.0f, 0.5f, 0.0f});
    }
};

app::ApplicationSettings settingsCam(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "ren-20 test";
    s.width = 128;
    s.height = 96;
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

struct DrivenCam
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit DrivenCam(rhi::Backend backend, const std::function<void(app::ApplicationSettings &)> &tune = {})
        : game(tuned(settingsCam(backend, &clock), tune))
    {
        game.addScene<ProbeCam>("probe");
    }
    ~DrivenCam() { game.detach(); }
    DrivenCam(const DrivenCam &) = delete;
    DrivenCam &operator=(const DrivenCam &) = delete;

    static app::ApplicationSettings tuned(app::ApplicationSettings s, const std::function<void(app::ApplicationSettings &)> &tune)
    {
        if (tune)
            tune(s);
        return s;
    }
    void start()
    {
        auto created = app::Application::create(game.settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game.attach(*application, "probe");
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
    rd::Image picture()
    {
        frames(3);
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
    std::vector<std::string> names() { return application->scene().featureNames(); }
    bool has(const char *name)
    {
        const std::vector<std::string> all = names();
        return std::find(all.begin(), all.end(), name) != all.end();
    }
    std::ptrdiff_t indexOf(const char *name)
    {
        const std::vector<std::string> all = names();
        const auto found = std::find(all.begin(), all.end(), name);
        return found == all.end() ? -1 : found - all.begin();
    }
};

std::size_t differingBytes(const rd::Image &a, const rd::Image &b)
{
    if (a.rgba.size() != b.rgba.size())
        return a.rgba.size() + b.rgba.size();
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        count += a.rgba[i] != b.rgba[i] ? 1u : 0u;
    return count;
}

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("REN-20 parseArguments : --dof, --motion-blur, --dynamic-resolution, --upscale, --render-scale ; absent by default ; "
              "refused out of bounds, with the option named")
    {
        app::ApplicationSettings defaults;
        const char *none[] = {"game"};
        REQUIRE(app::parseArguments(defaults, 1, none).has_value());
        CHECK_FALSE(defaults.depthOfField.has_value());
        CHECK_FALSE(defaults.motionBlur.has_value());
        CHECK_FALSE(defaults.dynamicResolution.has_value());
        CHECK_FALSE(defaults.upscaler.has_value());
        CHECK_FALSE(defaults.renderScale.has_value());

        app::ApplicationSettings s;
        const char *all[] = {"game", "--dof",     "8,2.8,50", "--motion-blur",  "0.25", "--dynamic-resolution",
                             "12.5", "--upscale", "fsr1",     "--render-scale", "0.75"};
        auto parsed = app::parseArguments(s, 11, all);
        INFO((parsed ? std::string() : parsed.error().message));
        REQUIRE(parsed.has_value());
        REQUIRE(s.depthOfField.has_value());
        CHECK(s.depthOfField->focusDistance == doctest::Approx(8.0f));
        CHECK(s.depthOfField->aperture == doctest::Approx(2.8f));
        CHECK(s.depthOfField->focalLength == doctest::Approx(50.0f));
        CHECK(*s.motionBlur == doctest::Approx(0.25f));
        CHECK(*s.dynamicResolution == doctest::Approx(12.5f));
        CHECK((*s.upscaler == app::Upscaler::kFsr1));
        CHECK(*s.renderScale == doctest::Approx(0.75f));

        app::ApplicationSettings twoValues; // la focale est facultative : déduite du champ de vision (0)
        const char *dof[] = {"game", "--dof", "3,1.4", "--upscale", "taau"};
        REQUIRE(app::parseArguments(twoValues, 5, dof).has_value());
        CHECK(twoValues.depthOfField->focalLength == 0.0f);
        CHECK((*twoValues.upscaler == app::Upscaler::kTaau));

        const auto refused = [](std::vector<const char *> args, const char *expected)
        {
            app::ApplicationSettings r;
            auto result = app::parseArguments(r, static_cast<int>(args.size()), args.data());
            REQUIRE_FALSE(result.has_value());
            CAPTURE(result.error().message);
            CHECK((result.error().code == orosmo::core::ErrorCode::kInvalidArgument));
            CHECK(result.error().message.find(expected) != std::string::npos);
        };
        refused({"g", "--dof"}, "--dof");
        refused({"g", "--dof", "8"}, "--dof");          // l'ouverture manque
        refused({"g", "--dof", "8,2.8,50,1"}, "--dof"); // trop de valeurs
        refused({"g", "--dof", "0,2.8"}, "focus distance");
        refused({"g", "--dof", "8,0.5"}, "aperture");
        refused({"g", "--dof", "8,2.8,0.5"}, "focal length");
        refused({"g", "--dof", "8,f"}, "--dof");
        refused({"g", "--motion-blur", "1.5"}, "--motion-blur");
        refused({"g", "--motion-blur", "-0.1"}, "--motion-blur");
        refused({"g", "--motion-blur", "nan"}, "--motion-blur");
        refused({"g", "--dynamic-resolution", "0"}, "--dynamic-resolution");
        refused({"g", "--dynamic-resolution", "2000"}, "--dynamic-resolution");
        refused({"g", "--render-scale", "0.2"}, "--render-scale");
        refused({"g", "--render-scale", "1.5"}, "--render-scale");
        refused({"g", "--upscale", "dlss"}, "--upscale");
        refused({"g", "--upscale"}, "--upscale");
        const std::string help = app::usage("game");
        for (const char *option : {"--dof", "--motion-blur", "--dynamic-resolution", "--upscale", "--render-scale"})
            CHECK(help.find(option) != std::string::npos);
    }

    TEST_CASE("REN-20 Game camera effects : off by default ; chained setters ; out of bounds refused, nothing changed")
    {
        Game game(app::ApplicationSettings{});
        CHECK_FALSE(game.depthOfField());
        CHECK_FALSE(game.motionBlur());
        CHECK_FALSE(game.dynamicResolution());
        CHECK((game.upscaler() == Upscaler::Bilinear));
        CHECK(game.renderScale() == 1.0f);

        CHECK(&game.setDepthOfField(6.0f, 1.8f, 35.0f) == &game);
        CHECK(game.depthOfField());
        CHECK(game.focusDistance() == 6.0f);
        CHECK(game.aperture() == 1.8f);
        CHECK(game.focalLength() == 35.0f);
        game.setDepthOfField(-1.0f, 1.8f).setDepthOfField(6.0f, 64.0f).setDepthOfField(6.0f, 2.0f, 5000.0f); // refusés
        CHECK(game.focusDistance() == 6.0f);
        CHECK(game.aperture() == 1.8f);
        CHECK(game.focalLength() == 35.0f);
        game.setDepthOfField(2.0f); // ouverture 2.8 et focale du champ de vision par défaut
        CHECK(game.aperture() == 2.8f);
        CHECK(game.focalLength() == 0.0f);
        CHECK(&game.disableDepthOfField() == &game);
        CHECK_FALSE(game.depthOfField());
        CHECK(game.focusDistance() == 2.0f); // gardée pour un prochain allumage

        CHECK(&game.setMotionBlur() == &game);
        CHECK(game.motionBlur());
        CHECK(game.motionBlurIntensity() == 0.5f);
        game.setMotionBlur(1.2f).setMotionBlur(-0.5f);
        CHECK(game.motionBlurIntensity() == 0.5f);
        game.setMotionBlur(0.3f).disableMotionBlur();
        CHECK_FALSE(game.motionBlur());
        CHECK(game.motionBlurIntensity() == 0.3f);

        CHECK(&game.setDynamicResolution(8.0f) == &game);
        CHECK(game.dynamicResolution());
        CHECK(game.targetFrameMs() == 8.0f);
        CHECK(game.minRenderScale() == 0.5f);
        game.setDynamicResolution(0.0f).setDynamicResolution(8.0f, 0.1f).setDynamicResolution(5000.0f);
        CHECK(game.targetFrameMs() == 8.0f);
        CHECK(game.minRenderScale() == 0.5f);
        game.setDynamicResolution(20.0f, 0.7f).disableDynamicResolution();
        CHECK_FALSE(game.dynamicResolution());
        CHECK(game.minRenderScale() == 0.7f);

        CHECK(&game.setUpscaler(Upscaler::Fsr1, 0.5f) == &game);
        CHECK((game.upscaler() == Upscaler::Fsr1));
        CHECK(game.renderScale() == 0.5f);
        game.setUpscaler(Upscaler::Taau, 0.1f).setUpscaler(Upscaler::Taau, 1.5f);
        CHECK((game.upscaler() == Upscaler::Fsr1));
        CHECK(game.renderScale() == 0.5f);
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("REN-20 Game camera effects reach the renderer : nothing by default ; given before attach, changed after ; detach gives "
              "the application back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            {
                DrivenCam d(backend); // rien demandé : aucun plugin, aucun mode, aucun contrôleur
                d.start();
                d.frames(2);
                CHECK_FALSE(d.has(rd::DepthOfFieldFeature::kName));
                CHECK_FALSE(d.has(rd::MotionBlurFeature::kName));
                CHECK(d.application->depthOfField() == nullptr);
                CHECK(d.application->motionBlur() == nullptr);
                CHECK(d.application->dynamicResolution() == nullptr);
                CHECK(d.application->scene().activeUpscaleMode() == "bilinear-blit");
                CHECK(d.application->scene().renderScale() == 1.0f);
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            DrivenCam d(backend, [](app::ApplicationSettings &s) { s.hdr = true; });
            d.game.setDepthOfField(1.5f, 1.4f, 50.0f).setMotionBlur(0.25f).setUpscaler(Upscaler::Fsr1, 0.75f);
            d.start();
            app::Application &application = *d.application;
            rd::DepthOfFieldFeature *dof = application.depthOfField();
            rd::MotionBlurFeature *blur = application.motionBlur();
            REQUIRE(dof != nullptr);
            REQUIRE(blur != nullptr);
            CHECK(dof->enabled());
            CHECK(dof->settings().focusDistance == 1.5f);
            CHECK(dof->settings().aperture == 1.4f);
            CHECK(dof->settings().focalLength == 50.0f);
            CHECK(blur->enabled());
            CHECK(blur->settings().shutter == 0.25f);
            // Ordre du graphe : profondeur de champ, flou, puis le tonemapping de `hdr` (refait après eux).
            CHECK(d.indexOf(rd::DepthOfFieldFeature::kName) >= 0);
            CHECK(d.indexOf(rd::DepthOfFieldFeature::kName) < d.indexOf(rd::MotionBlurFeature::kName));
            CHECK(d.indexOf(rd::MotionBlurFeature::kName) < d.indexOf(rd::TonemapFeature::kName));
            CHECK(application.scene().activeUpscaleMode() == "fsr1");
            CHECK(application.scene().renderScale() == 0.75f);
            CHECK((application.upscaler() == app::Upscaler::kFsr1));
            d.frames(3);
            CHECK(dof->lastCoc().focalLength == doctest::Approx(50.0f));
            CHECK(dof->lastCoc().scale > 0.0f);

            // Après `attach` : appliqué tout de suite.
            d.game.setDepthOfField(4.0f, 8.0f);
            CHECK(dof->settings().focusDistance == 4.0f);
            CHECK(dof->settings().aperture == 8.0f);
            CHECK(dof->settings().focalLength == 0.0f);
            d.game.disableDepthOfField().setMotionBlur(0.75f);
            CHECK_FALSE(dof->enabled());
            CHECK(blur->settings().shutter == 0.75f);
            d.game.disableMotionBlur().setUpscaler(Upscaler::Bilinear, 0.5f);
            CHECK_FALSE(blur->enabled());
            CHECK(application.scene().activeUpscaleMode() == "bilinear-blit");
            CHECK(application.scene().renderScale() == 0.5f);
            d.game.setDynamicResolution(10.0f, 0.6f);
            const rd::DynamicResolution *dynamic = application.dynamicResolution();
            REQUIRE(dynamic != nullptr);
            CHECK(dynamic->enabled());
            CHECK(dynamic->settings().targetFrameTimeMs == 10.0f);
            CHECK(dynamic->settings().minScale == 0.6f);
            d.frames(2);
            CHECK(d.game.error().empty());
            CHECK(application.device().validationErrorCount() == 0);

            d.game.detach(); // rien n'était allumé avant le jeu : tout est éteint, mise à l'échelle par défaut
            CHECK_FALSE(dof->enabled());
            CHECK_FALSE(blur->enabled());
            CHECK_FALSE(application.dynamicResolution()->enabled());
            CHECK(application.scene().activeUpscaleMode() == "bilinear-blit");
            CHECK(application.renderScale() == 1.0f);
            CHECK(application.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("REN-20 Game::detach gives back the settings and the state of each camera effect of the application, on or off")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            DrivenCam d(backend);
            auto created = app::Application::create(d.game.settings());
            INFO((created ? std::string() : created.error().message));
            REQUIRE(created.has_value());
            d.application = std::move(*created);
            app::Application &application = *d.application;

            // L'application règle ses effets avant le jeu : profondeur de champ et résolution dynamique réglées puis éteintes, flou
            // allumé.
            REQUIRE(application.setDepthOfField(app::depthOfFieldSettings(2.0f, 5.6f, 35.0f).value()).has_value());
            REQUIRE(application.setDepthOfField(std::nullopt).has_value());
            REQUIRE(application.setMotionBlur(app::motionBlurSettings(0.3f).value()).has_value());
            REQUIRE(application.setDynamicResolution(app::dynamicResolutionSettings(12.0f, 0.7f).value()).has_value());
            REQUIRE(application.setDynamicResolution(std::nullopt).has_value());

            d.game.setDepthOfField(6.0f, 2.0f, 85.0f).disableMotionBlur().setDynamicResolution(20.0f, 0.4f);
            auto attached = d.game.attach(application, "probe");
            INFO((attached ? std::string() : attached.error().message));
            REQUIRE(attached.has_value());
            REQUIRE(application.depthOfField() != nullptr);
            REQUIRE(application.motionBlur() != nullptr);
            REQUIRE(application.dynamicResolution() != nullptr);
            CHECK(application.depthOfField()->enabled());
            CHECK(application.depthOfField()->settings().focusDistance == 6.0f);
            CHECK_FALSE(application.motionBlur()->enabled());
            CHECK(application.dynamicResolution()->enabled());
            CHECK(application.dynamicResolution()->settings().targetFrameTimeMs == 20.0f);
            d.frames(2);

            d.game.detach(); // réglages d'origine d'abord, puis l'état d'avant
            const rd::DepthOfFieldFeature *dof = application.depthOfField();
            const rd::MotionBlurFeature *blur = application.motionBlur();
            const rd::DynamicResolution *dynamic = application.dynamicResolution();
            REQUIRE(dof != nullptr);
            REQUIRE(blur != nullptr);
            REQUIRE(dynamic != nullptr);
            CHECK_FALSE(dof->enabled());
            CHECK(dof->settings().focusDistance == 2.0f);
            CHECK(dof->settings().aperture == 5.6f);
            CHECK(dof->settings().focalLength == 35.0f);
            CHECK(blur->enabled());
            CHECK(blur->settings().shutter == 0.3f);
            CHECK_FALSE(dynamic->enabled());
            CHECK(dynamic->settings().targetFrameTimeMs == 12.0f);
            CHECK(dynamic->settings().minScale == 0.7f);
            d.frames(2);
            CHECK(application.scene().renderScale() == 1.0f); // éteinte : l'échelle de `setUpscaler` revient
            CHECK(application.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("REN-20 Game::setDepthOfField changes the picture ; turned off, the picture is the one without it, to the byte")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            rd::Image plain;
            {
                DrivenCam d(backend);
                d.start();
                plain = d.picture();
            }
            DrivenCam d(backend);
            d.game.setDepthOfField(1.2f, 0.7f, 50.0f); // mise au point près du cube proche, grande ouverture : le fond flou
            d.start();
            const rd::Image blurred = d.picture();
            CHECK(differingBytes(plain, blurred) > plain.rgba.size() / 20); // plus d'un octet sur vingt change
            d.game.disableDepthOfField();
            const rd::Image off = d.picture();
            CHECK(differingBytes(plain, off) == 0); // éteinte : aucune passe (règle 2)
            CHECK(d.game.error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("REN-20 Game::setDynamicResolution lowers the render scale under a tiny budget ; off, the scale of setUpscaler comes back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            DrivenCam d(backend);
            d.game.setUpscaler(Upscaler::Bilinear, 0.8f).setDynamicResolution(0.001f, 0.5f); // aucune image ne tient dans le budget
            d.start();
            app::Application &application = *d.application;
            CHECK(application.scene().renderScale() == 0.8f);
            for (int i = 0; i < 120 && application.scene().renderScale() > 0.5f; ++i)
                d.frames(1);
            CHECK(application.scene().renderScale() == doctest::Approx(0.5f)); // descendue jusqu'à la plus petite échelle
            CHECK(application.dynamicResolution()->stats().decreases > 0);
            d.game.disableDynamicResolution();
            d.frames(1);
            CHECK(application.scene().renderScale() == 0.8f); // celle de setUpscaler
            CHECK(d.game.error().empty());
            CHECK(application.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("REN-20 the command line of the game wins : --dof, --motion-blur, --dynamic-resolution, --upscale, --render-scale applied at "
              "creation, kept against the game's settings ; registered before the reflections added later stay after them")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            DrivenCam d(backend,
                        [](app::ApplicationSettings &s)
                        {
                            s.hdr = true;
                            s.depthOfField = app::depthOfFieldSettings(3.0f, 2.0f, 40.0f).value();
                            s.motionBlur = 0.4f;
                            s.dynamicResolution = 25.0f;
                            s.upscaler = app::Upscaler::kFsr1;
                            s.renderScale = 0.6f;
                        });
            d.game.enableReflections(); // ajoutées par `attach`, après les effets de caméra de la création
            d.game.setDepthOfField(9.0f, 16.0f).setMotionBlur(0.9f).setUpscaler(Upscaler::Bilinear, 1.0f).setDynamicResolution(5.0f, 0.75f);
            d.start();
            app::Application &application = *d.application;
            rd::DepthOfFieldFeature *dof = application.depthOfField();
            rd::MotionBlurFeature *blur = application.motionBlur();
            REQUIRE(dof != nullptr);
            REQUIRE(blur != nullptr);
            CHECK(dof->settings().focusDistance == 3.0f);
            CHECK(dof->settings().aperture == 2.0f);
            CHECK(dof->settings().focalLength == 40.0f);
            CHECK(blur->settings().shutter == 0.4f);
            CHECK(application.scene().activeUpscaleMode() == "fsr1");
            CHECK(application.renderScale() == 0.6f);
            REQUIRE(application.dynamicResolution() != nullptr);
            CHECK(application.dynamicResolution()->settings().targetFrameTimeMs == 25.0f); // le budget de l'option
            CHECK(application.dynamicResolution()->settings().minScale == 0.75f);          // le reste, du jeu
            d.game.disableDepthOfField().disableMotionBlur().disableDynamicResolution();   // l'option garde l'effet allumé
            CHECK(dof->enabled());
            CHECK(blur->enabled());
            CHECK(application.dynamicResolution()->enabled());
            // Réflexions ajoutées après : les effets de caméra sont refaits après elles, avant le tonemapping (mêmes réglages).
            if (application.reflections() != nullptr)
            {
                dof = application.depthOfField();
                blur = application.motionBlur();
                CHECK(d.indexOf(rd::SsrFeature::kName) < d.indexOf(rd::DepthOfFieldFeature::kName));
                CHECK(dof->settings().focusDistance == 3.0f);
                CHECK(blur->settings().shutter == 0.4f);
            }
            CHECK(d.indexOf(rd::DepthOfFieldFeature::kName) < d.indexOf(rd::MotionBlurFeature::kName));
            CHECK(d.indexOf(rd::MotionBlurFeature::kName) < d.indexOf(rd::TonemapFeature::kName));
            d.frames(3);
            CHECK(d.game.error().empty());
            CHECK(application.device().validationErrorCount() == 0);
        }
    }
}
