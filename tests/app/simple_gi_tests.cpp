// M10 L6 : éclairage global par sondes dans l'API simple (`Game::enableGlobalIllumination`, `setGlobalIllumination`,
// `Scene::irradianceVolume`, `Scene::reflectionProbe`). Sans `enableGlobalIllumination`, rien n'est ajouté (règle 2) ; activé
// sans grille ni sonde, la même image ; avec une grille, un sol blanc près d'un mur rouge rosit ; éteint, l'image d'avant ;
// `detach` retire ce que le jeu a ajouté. GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/render_graph.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <utility>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

struct StepsL6
{
    std::function<void(Scene &)> start;
};

struct ProbeL6 : Scene
{
    void start() override
    {
        if (data<StepsL6>().start)
            data<StepsL6>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::changeScene;
    using Scene::cube;
    using Scene::irradianceVolume;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::probeCascades;
    using Scene::reflectionProbe;
    using Scene::sunLight;
};

// M10 bis L12 (revue de la PR #148) : une scène de cascades seules, après une scène qui remplit la limite de sondes.
struct CascadesL6 : ProbeL6
{
    void start() override
    {
        plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
        sunLight({-0.6f, -1.0f, -0.2f}, Color::white, 1.0f);
        placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
        probeCascades();
    }
};

app::ApplicationSettings settingsL6(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "m10-l6 test";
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

struct DrivenL6
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit DrivenL6(rhi::Backend backend) : game(settingsL6(backend, &clock)) { game.addScene<ProbeL6>("probe"); }
    ~DrivenL6() { game.detach(); }
    DrivenL6(const DrivenL6 &) = delete;
    DrivenL6 &operator=(const DrivenL6 &) = delete;

    StepsL6 &steps() { return game.data<StepsL6>(); }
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
    // `frames` images (la grille se remplit à `probesPerFrame` sondes par image), puis l'image affichée.
    orosmo::renderer::Image picture(int frames = 3)
    {
        for (int i = 0; i < frames; ++i)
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
};

int largestDifferenceL6(const orosmo::renderer::Image &a, const orosmo::renderer::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    return largest;
}

// Somme de (rouge − vert) sur l'image : le rebond du mur rouge la fait monter.
long long rednessL6(const orosmo::renderer::Image &image)
{
    long long sum = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
        sum += static_cast<int>(image.rgba[i]) - static_cast<int>(image.rgba[i + 1]);
    return sum;
}

// Un sol blanc et un mur rouge épais éclairé par le soleil ; la caméra regarde le sol au pied du mur.
void wallScene(Scene &scene, bool volume, bool probe)
{
    ProbeL6 &s = static_cast<ProbeL6 &>(scene);
    s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
    s.cube({.position = {-1.5f, 1.5f, 0.0f}, .size = {0.6f, 3.0f, 6.0f}, .color = Color::red});
    s.sunLight({-0.6f, -1.0f, -0.2f}, Color::white, 1.0f);
    s.ambientLight(0.2f);
    s.placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
    if (volume)
        s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
    if (probe)
        s.reflectionProbe({0.0f, 1.0f, 0.0f}, {6.0f, 3.0f, 6.0f});
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10-L6 without enableGlobalIllumination nothing is added ; a volume alone changes nothing ; enabled without a volume "
              "the same picture")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            orosmo::renderer::Image plain, withVolume, enabledEmpty;
            {
                DrivenL6 d(backend);
                d.steps().start = [](Scene &scene) { wallScene(scene, false, false); };
                d.start();
                CHECK(d.application->globalIllumination() == nullptr);
                CHECK_FALSE(d.game.globalIllumination());
                plain = d.picture();
            }
            {
                DrivenL6 d(backend);
                d.steps().start = [](Scene &scene) { wallScene(scene, true, true); };
                d.start();
                CHECK(d.application->globalIllumination() == nullptr);
                withVolume = d.picture();
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            {
                DrivenL6 d(backend);
                d.game.enableGlobalIllumination();
                d.steps().start = [](Scene &scene) { wallScene(scene, false, false); };
                d.start();
                orosmo::renderer::GiFeature *gi = d.application->globalIllumination();
                REQUIRE(gi != nullptr);
                CHECK(gi->volume() == nullptr);
                CHECK(gi->reflectionProbeCount() == 0);
                enabledEmpty = d.picture(6);
                CHECK(gi->stats().probesCaptured == 0);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            CHECK(largestDifferenceL6(plain, withVolume) == 0);   // rule 2 : not asked, the same picture
            CHECK(largestDifferenceL6(plain, enabledEmpty) <= 1); // nothing to light from : the same picture
        }
    }

    TEST_CASE("M10-L6 enableGlobalIllumination : the floor beside a red wall turns pink ; off the picture without ; detach removes it")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            orosmo::renderer::Image without;
            {
                DrivenL6 d(backend);
                d.steps().start = [](Scene &scene) { wallScene(scene, true, true); };
                d.start();
                without = d.picture();
            }
            DrivenL6 d(backend);
            d.game.enableGlobalIllumination(GlobalIlluminationQuality::High);
            d.steps().start = [](Scene &scene) { wallScene(scene, true, true); };
            d.start();
            orosmo::renderer::GiFeature *gi = d.application->globalIllumination();
            REQUIRE(gi != nullptr);
            CHECK(gi->enabled());
            CHECK(gi->settings().probesPerFrame == 16);
            CHECK(d.game.globalIllumination());
            const auto on = d.picture(40);    // 75 probes, 16 per picture : several sweeps (bounces)
            REQUIRE(gi->volume() != nullptr); // given by the scene at its first picture
            CHECK(gi->volume()->counts() == glm::uvec3(5, 3, 5));
            CHECK(gi->reflectionProbeCount() == 1);
            CHECK(gi->stats().probeUpdates >= 75);
            INFO("redness with " << rednessL6(on) << ", without " << rednessL6(without));
            CHECK(rednessL6(on) > rednessL6(without) + 50000); // 186 000 measured (Intel Arc) : about 11 per pixel

            d.game.setGlobalIllumination(false);
            CHECK_FALSE(gi->enabled());
            CHECK_FALSE(d.game.globalIllumination());
            const auto off = d.picture();
            CHECK(largestDifferenceL6(off, without) <= 1);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());

            d.game.detach();
            CHECK(d.application->globalIllumination() == nullptr);
        }
    }

    TEST_CASE("G1312 setGlobalIlluminationHalfResolution : off by default ; asked before attach or while running, almost the same "
              "picture ; off again, the picture of before")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            DrivenL6 d(backend);
            d.game.enableGlobalIllumination();
            CHECK_FALSE(d.game.globalIlluminationHalfResolution());
            d.steps().start = [](Scene &scene) { wallScene(scene, true, false); };
            d.start();
            orosmo::renderer::GiFeature *gi = d.application->globalIllumination();
            REQUIRE(gi != nullptr);
            CHECK_FALSE(gi->settings().halfResolution);
            d.picture(1); // the scene gives its grid
            orosmo::renderer::GiSettings settings = gi->settings();
            settings.convergencePasses = 6; // a short phase for the test
            REQUIRE(gi->setSettings(settings).has_value());
            orosmo::renderer::Image whole = d.picture(1);
            for (int i = 0; i < 200 && gi->stats().updating; ++i)
                whole = d.picture(1);
            REQUIRE_FALSE(gi->stats().updating);

            d.game.setGlobalIlluminationHalfResolution(true);
            CHECK(d.game.globalIlluminationHalfResolution());
            CHECK(gi->settings().halfResolution);
            const orosmo::renderer::Image half = d.picture();
            CHECK_FALSE(gi->stats().updating); // the probes are the same : nothing to capture again
            CHECK(std::ranges::count(d.application->scene().renderGraph().executionOrder(), "gi.half") == 1);
            INFO("largest difference ", largestDifferenceL6(whole, half));
            CHECK(largestDifferenceL6(whole, half) <= 8);

            d.game.setGlobalIlluminationHalfResolution(false);
            CHECK(largestDifferenceL6(whole, d.picture()) == 0);
            CHECK(d.application->device().validationErrorCount() == 0);

            // Asked before `attach` : kept for it.
            DrivenL6 early(backend);
            early.game.enableGlobalIllumination().setGlobalIlluminationHalfResolution(true);
            early.steps().start = [](Scene &scene) { wallScene(scene, true, false); };
            early.start();
            REQUIRE(early.application->globalIllumination() != nullptr);
            CHECK(early.application->globalIllumination()->settings().halfResolution);
            CHECK(early.game.globalIlluminationHalfResolution());
            early.picture();
            CHECK(early.application->device().validationErrorCount() == 0);
            CHECK(early.game.error().empty());
        }
    }

    TEST_CASE("G1295 setGlobalIllumination with shadows : the shapes follow (off, the picture without it ; on again, the bounces back)")
    {
        // Avec les ombres, les formes ont un programme imposé (variante réceptrice) : compilé avec OROSMO_GI, il lisait après
        // l'arrêt la liaison 8 du groupe 0 que le plugin ne fournit plus (refusé sous Vulkan et, depuis G1296, sous OpenGL).
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            orosmo::renderer::Image without;
            {
                DrivenL6 d(backend);
                d.game.enableShadows();
                d.steps().start = [](Scene &scene) { wallScene(scene, true, true); };
                d.start();
                without = d.picture();
            }
            DrivenL6 d(backend);
            d.game.enableShadows();
            d.game.enableGlobalIllumination(GlobalIlluminationQuality::High);
            d.steps().start = [](Scene &scene) { wallScene(scene, true, true); };
            d.start();
            const auto on = d.picture(40);
            d.game.setGlobalIllumination(false);
            const auto off = d.picture();
            CHECK(largestDifferenceL6(off, without) <= 1);
            d.game.setGlobalIllumination(true);
            const auto again = d.picture(40);
            INFO("redness on " << rednessL6(on) << ", on again " << rednessL6(again) << ", without " << rednessL6(without));
            CHECK(rednessL6(again) > rednessL6(without) + 50000);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("M10-L6b enableGlobalIllumination : in a still scene the probes stop capturing once converged (on change, the default)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            DrivenL6 d(backend);
            d.game.enableGlobalIllumination(GlobalIlluminationQuality::High);
            d.steps().start = [](Scene &scene) { wallScene(scene, true, true); };
            d.start();
            orosmo::renderer::GiFeature *gi = d.application->globalIllumination();
            REQUIRE(gi != nullptr);
            CHECK((gi->settings().updateMode == orosmo::renderer::GiUpdateMode::kOnChange));
            d.picture(1); // la scène donne sa grille
            orosmo::renderer::GiSettings settings = gi->settings();
            settings.convergencePasses = 6; // phase courte pour le test (75 sondes, 16 par image)
            REQUIRE(gi->setSettings(settings).has_value());
            int frames = 0;
            do
            {
                d.picture(1);
                ++frames;
            } while (gi->stats().updating && frames < 200);
            INFO("asleep after " << frames << " pictures");
            CHECK_FALSE(gi->stats().updating); // le résumé de la scène de l'API simple est stable d'une image à l'autre
            const std::uint64_t updates = gi->stats().probeUpdates;
            const auto still = d.picture(5);
            CHECK(gi->stats().probesCaptured == 0);
            CHECK(gi->stats().reflectionsCaptured == 0);
            CHECK(gi->stats().probeUpdates == updates);
            CHECK(largestDifferenceL6(still, d.picture(1)) == 0);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
    TEST_CASE("M10bis-L12 irradianceVolume called with another box adds a volume (the same box changes its spacing, a ninth is "
              "refused) ; probeCascades turns on the cascades of the quality ; spacing 0 removes every volume")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            {
                DrivenL6 d(backend);
                d.game.enableGlobalIllumination(GlobalIlluminationQuality::High);
                d.steps().start = [](Scene &scene)
                {
                    wallScene(scene, true, false); // la pièce : boîte de -3 à 3, écart 1,5
                    ProbeL6 &s = static_cast<ProbeL6 &>(scene);
                    s.irradianceVolume({-1.0f, 0.0f, -1.0f}, {1.0f, 1.5f, 1.0f}, 0.5f); // une autre boîte : ajoutée
                    s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.0f); // la même boîte : son écart
                    for (int i = 0; i < 7; ++i)                                         // six de plus (8 en tout), la septième refusée
                    {
                        const float x = static_cast<float>(i) * 0.5f - 2.0f;
                        s.irradianceVolume({x, 0.0f, 1.5f}, {x + 0.4f, 0.4f, 1.9f}, 0.4f);
                    }
                    s.probeCascades();
                };
                d.start();
                (void)d.picture(3);
                orosmo::renderer::GiFeature *gi = d.application->globalIllumination();
                REQUIRE(gi != nullptr);
                CHECK(gi->volumeCount() == 8);
                REQUIRE(gi->volume() != nullptr);
                CHECK(gi->volume()->desc().spacing == 1.0f); // le premier volume, écart changé en place
                CHECK(gi->cascades().count == 4);            // High : 4 cascades de 8 sondes par axe
                CHECK(gi->cascades().probesPerAxis == 8);
                CHECK(gi->cascadesActive());
                CHECK(gi->stats().grids == 12);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            {
                DrivenL6 d(backend);
                d.game.enableGlobalIllumination(GlobalIlluminationQuality::Low);
                d.steps().start = [](Scene &scene)
                {
                    wallScene(scene, true, false);
                    ProbeL6 &s = static_cast<ProbeL6 &>(scene);
                    s.irradianceVolume({-1.0f, 0.0f, -1.0f}, {1.0f, 1.5f, 1.0f}, 0.5f);
                    s.irradianceVolume({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 0.0f); // écart 0 : tous retirés
                    s.irradianceVolume({-1.0f, 0.0f, -1.0f}, {1.0f, 1.5f, 1.0f}, 0.5f);
                    s.probeCascades();
                };
                d.start();
                (void)d.picture(3);
                orosmo::renderer::GiFeature *gi = d.application->globalIllumination();
                REQUIRE(gi != nullptr);
                CHECK(gi->volumeCount() == 1);
                CHECK(gi->cascades().count == 2); // Low : 2 cascades de 6 sondes par axe
                CHECK(gi->cascades().probesPerAxis == 6);
                CHECK(gi->stats().grids == 3);

                // Revue de la PR #148 : cascades coupées, le volume (même scène, même boîte) garde ses captures.
                const auto capturedProbes = [&]
                {
                    auto data = gi->readVolumeData();
                    REQUIRE(data.has_value());
                    return std::ranges::count_if(data->state, [](float state) { return state != orosmo::renderer::kProbeEmpty; });
                };
                int frames = 0;
                while (capturedProbes() <= static_cast<std::ptrdiff_t>(gi->settings().probesPerFrame) && frames < 60)
                {
                    (void)d.picture(1);
                    ++frames;
                }
                const auto before = capturedProbes();
                INFO("probes of the volume captured after " << frames << " more pictures: " << before);
                REQUIRE(before > static_cast<std::ptrdiff_t>(gi->settings().probesPerFrame));
                static_cast<ProbeL6 *>(d.game.scene())->probeCascades(false);
                (void)d.picture(1);
                CHECK(gi->cascades().count == 0);
                CHECK(gi->volumeCount() == 1);
                CHECK(capturedProbes() >= before); // pas renvoyé vide (au plus probesPerFrame capturées de nouveau)
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
        }
    }

    TEST_CASE("M10bis-L12 probeCascades after a scene that fills the probe limit (review of PR #148): the volume of the scene before "
              "no longer counts, the cascades of the new scene are on")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            DrivenL6 d(backend);
            d.game.addScene<CascadesL6>("cascades");
            d.game.enableGlobalIllumination(GlobalIlluminationQuality::Medium);
            d.steps().start = [](Scene &scene)
            {
                wallScene(scene, false, false);
                ProbeL6 &s = static_cast<ProbeL6 &>(scene);
                s.irradianceVolume({-3.1f, 0.0f, -3.1f}, {3.1f, 6.2f, 3.1f}, 0.2f); // 32 × 32 × 32 : la limite
                s.probeCascades();
            };
            d.start();
            (void)d.picture(1);
            orosmo::renderer::GiFeature *gi = d.application->globalIllumination();
            REQUIRE(gi != nullptr);
            CHECK(gi->volumeProbeCount() == orosmo::renderer::kMaxIrradianceProbes);
            CHECK(gi->cascades().count == 0); // refusées avec ce volume (averti)
            static_cast<ProbeL6 *>(d.game.scene())->changeScene("cascades");
            (void)d.picture(2);
            CHECK(gi->volumeCount() == 0);
            CHECK(gi->cascades().count == 3); // Medium : 3 cascades de 8 sondes par axe
            CHECK(gi->cascadesActive());
            CHECK(gi->stats().grids == 3);

            // Même règle quand seul le volume change (revue de la PR #148) : volume sans cascades, puis plus dense jusqu'à la limite ;
            // le volume est posé et les cascades refusées, comme au premier chargement.
            static_cast<ProbeL6 *>(d.game.scene())->irradianceVolume({-3.1f, 0.0f, -3.1f}, {3.1f, 6.2f, 3.1f}, 1.0f);
            (void)d.picture(1);
            CHECK(gi->volumeCount() == 1);
            CHECK(gi->cascades().count == 3); // 8³ sondes et 3 cascades : dans la limite
            static_cast<ProbeL6 *>(d.game.scene())->irradianceVolume({-3.1f, 0.0f, -3.1f}, {3.1f, 6.2f, 3.1f}, 0.2f);
            (void)d.picture(1);
            CHECK(gi->volumeProbeCount() == orosmo::renderer::kMaxIrradianceProbes);
            CHECK(gi->cascades().count == 0);
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }
}
