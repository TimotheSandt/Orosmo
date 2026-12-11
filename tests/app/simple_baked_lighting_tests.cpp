// M10 L7 : éclairage précalculé dans l'API simple (`Game::enableBakedLighting`, `Scene::bakedLighting`, `Entity::setLightMode`,
// option --bake-lighting). Le programme lancé avec --bake-lighting cuit la première scène, écrit son fichier et s'arrête ; relancé
// avec `enableBakedLighting`, il le lit sans capture : le sol près du mur rouge rosit comme avec l'éclairage global dynamique, une
// lumière Baked n'éclaire plus en temps réel (son apport vient du fichier). Sans `enableBakedLighting`, rien ne change (règle 2) ;
// fichier absent : comme sans lui. GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/image.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
namespace rd = orosmo::renderer;
namespace fs = std::filesystem;

namespace
{

struct StepsL7
{
    std::function<void(Scene &)> start;
};

struct ProbeL7 : Scene
{
    void start() override
    {
        if (data<StepsL7>().start)
            data<StepsL7>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::bakedLighting;
    using Scene::cube;
    using Scene::irradianceVolume;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::sunLight;
};

app::ApplicationSettings settingsL7(rhi::Backend backend, const orosmo::core::IClock *clock, bool bake)
{
    app::ApplicationSettings s;
    s.title = "m10-l7 test";
    s.width = 128;
    s.height = 128;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = bake ? 0 : 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    s.bakeLighting = bake;
    return s;
}

struct DrivenL7
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    DrivenL7(rhi::Backend backend, bool bake, int argc = 0, char **argv = nullptr)
        : game(settingsL7(backend, &clock, bake), argc, argv)
    {
        game.addScene<ProbeL7>("probe");
    }
    ~DrivenL7() { game.detach(); }
    DrivenL7(const DrivenL7 &) = delete;
    DrivenL7 &operator=(const DrivenL7 &) = delete;

    StepsL7 &steps() { return game.data<StepsL7>(); }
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
    // Une image ; faux quand l'application s'arrête (fin de la cuisson).
    bool step()
    {
        clock.advance(std::chrono::microseconds(16667));
        auto frame = application->frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
        return *frame;
    }
    orosmo::renderer::Image picture(int frames = 3)
    {
        for (int i = 0; i < frames; ++i)
            step();
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
};

int largestDifferenceL7(const orosmo::renderer::Image &a, const orosmo::renderer::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    return largest;
}

long long rednessL7(const orosmo::renderer::Image &image)
{
    long long sum = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
        sum += static_cast<int>(image.rgba[i]) - static_cast<int>(image.rgba[i + 1]);
    return sum;
}

long long brightnessL7(const orosmo::renderer::Image &image)
{
    long long sum = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
        sum += static_cast<int>(image.rgba[i]) + static_cast<int>(image.rgba[i + 1]) + static_cast<int>(image.rgba[i + 2]);
    return sum;
}

// Le sol blanc et le mur rouge de L6, le soleil dans le mode donné, une grille, le fichier d'éclairage cuit.
void bakedScene(Scene &scene, LightMode sun, const std::string &file)
{
    ProbeL7 &s = static_cast<ProbeL7 &>(scene);
    s.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
    s.cube({.position = {-1.5f, 1.5f, 0.0f}, .size = {0.6f, 3.0f, 6.0f}, .color = Color::red});
    s.sunLight({-0.6f, -1.0f, -0.2f}, Color::white, 1.0f).setLightMode(sun);
    s.ambientLight(0.2f);
    s.placeCamera({1.5f, 2.0f, 3.0f}, {-0.6f, 0.3f, 0.0f});
    s.irradianceVolume({-3.0f, 0.0f, -3.0f}, {3.0f, 3.0f, 3.0f}, 1.5f);
    if (!file.empty())
        s.bakedLighting(file);
}

fs::path bakedFileFor(rhi::Backend backend, const char *name)
{
    return fs::temp_directory_path() / "orosmo_l7_simple" / (std::string(rhi::toString(backend)) + "_" + name + ".oglight");
}

// Programme lancé avec --bake-lighting : il tourne jusqu'à l'écriture du fichier, puis s'arrête.
void bakeWithProgram(rhi::Backend backend, LightMode sun, const fs::path &file)
{
    std::error_code ec;
    fs::remove(file, ec);
    DrivenL7 d(backend, true);
    d.game.enableBakedLighting();
    d.steps().start = [sun, file](Scene &scene) { bakedScene(scene, sun, file.string()); };
    d.start();
    rd::GiFeature *gi = d.application->globalIllumination();
    REQUIRE(gi != nullptr); // ajouté avec captures pour la cuisson
    CHECK(gi->settings().dynamicUpdates);
    int frames = 0;
    while (d.step() && frames < 300)
        ++frames;
    INFO("frames ", frames);
    CHECK(frames < 300);
    CHECK_FALSE(d.application->bakingLighting());
    CHECK(fs::is_regular_file(file));
    CHECK(d.application->device().validationErrorCount() == 0);
    CHECK(d.game.error().empty());
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10-L7 without enableBakedLighting a declared baked file changes nothing ; a missing file : the same picture as without")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            orosmo::renderer::Image plain, declared, missing;
            {
                DrivenL7 d(backend, false);
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Realtime, ""); };
                d.start();
                plain = d.picture();
            }
            {
                DrivenL7 d(backend, false);
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Baked, "nowhere/none.oglight"); };
                d.start();
                CHECK(d.application->globalIllumination() == nullptr); // rien n'est ajouté sans la demande
                declared = d.picture();
            }
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Baked, "nowhere/none.oglight"); };
                d.start();
                rd::GiFeature *gi = d.application->globalIllumination();
                REQUIRE(gi != nullptr);
                CHECK_FALSE(gi->settings().dynamicUpdates); // jamais de capture pour le seul éclairage cuit
                missing = d.picture();
                CHECK(gi->stats().probesCaptured == 0);
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kNone));
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            CHECK(largestDifferenceL7(plain, declared) == 0); // la lumière Baked sans données : en temps réel, comme avant
            CHECK(largestDifferenceL7(plain, missing) <= 1);  // grille vide : l'ambiante
        }
    }

    TEST_CASE("M10-L7 --bake-lighting writes the baked file and stops ; enableBakedLighting reads it without any capture : the floor "
              "beside the red wall turns pink ; a Baked sun no longer lights in real time, its light comes from the file")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path mixedFile = bakedFileFor(backend, "mixed");
            const fs::path bakedFile = bakedFileFor(backend, "baked");
            bakeWithProgram(backend, LightMode::Mixed, mixedFile);
            bakeWithProgram(backend, LightMode::Baked, bakedFile);
            auto data = rd::loadBakedLighting(bakedFile);
            REQUIRE(data.has_value());
            REQUIRE(data->volume.has_value());
            CHECK(data->volume->layout.counts() == glm::uvec3(5, 3, 5));

            orosmo::renderer::Image without;
            {
                DrivenL7 d(backend, false);
                d.steps().start = [](Scene &scene) { bakedScene(scene, LightMode::Realtime, ""); };
                d.start();
                without = d.picture();
            }
            // Soleil Mixed : direct en temps réel, rebonds lus dans le fichier.
            orosmo::renderer::Image mixed;
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [mixedFile](Scene &scene) { bakedScene(scene, LightMode::Mixed, mixedFile.string()); };
                d.start();
                mixed = d.picture();
                rd::GiFeature *gi = d.application->globalIllumination();
                REQUIRE(gi != nullptr);
                CHECK(gi->stats().probesCaptured == 0);
                CHECK(gi->stats().probeUpdates == 0); // jamais capturé : tout vient du fichier
                CHECK((d.application->sceneSystem().lights().bakedLighting() == rd::BakedLightingState::kLoaded));
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            INFO("redness mixed " << rednessL7(mixed) << ", without " << rednessL7(without));
            CHECK(rednessL7(mixed) > rednessL7(without) + 50000);

            // Soleil Baked : plus rien en temps réel, mais la scène reste éclairée par le fichier.
            orosmo::renderer::Image baked;
            {
                DrivenL7 d(backend, false);
                d.game.enableBakedLighting();
                d.steps().start = [bakedFile](Scene &scene) { bakedScene(scene, LightMode::Baked, bakedFile.string()); };
                d.start();
                baked = d.picture();
                const rd::LightManager &lights = d.application->sceneSystem().lights();
                CHECK((lights.bakedLighting() == rd::BakedLightingState::kLoaded));
                // Le soleil est envoyé comme une lumière vide.
                std::size_t emptyLights = 0;
                for (std::size_t i = 0; i < lights.lights().size(); ++i)
                {
                    const rd::Light &l = lights.lights()[i];
                    if (l.type == rd::LightType::kDirectional)
                    {
                        CHECK((l.shadowMode == rd::ShadowMode::kBaked));
                        CHECK_FALSE(rd::resolveShadowBehavior(l.mobility, l.shadowMode, lights.bakedLighting()).lights);
                        ++emptyLights;
                    }
                }
                CHECK(emptyLights == 1);
                // Grille éteinte : seule l'ambiante reste (le soleil n'éclaire plus du tout en temps réel).
                d.game.setGlobalIllumination(false);
                const auto off = d.picture();
                INFO("brightness baked " << brightnessL7(baked) << ", grid off " << brightnessL7(off) << ", without "
                                         << brightnessL7(without));
                CHECK(brightnessL7(off) < brightnessL7(without) * 2 / 3);
                CHECK(brightnessL7(baked) > brightnessL7(off) + brightnessL7(off) / 4);
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            CHECK(rednessL7(baked) > rednessL7(without) + 50000);
            std::error_code ec;
            fs::remove_all(mixedFile.parent_path(), ec);
        }
    }

    TEST_CASE("M10-L7b --bake-scene NAME bakes NAME instead of the first scene ; a scene that declares no file fails at once ; an "
              "unknown scene is refused")
    {
        REQUIRE_GPU_ALLOWED();
        struct Other : ProbeL7
        {
        };
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            const fs::path file = bakedFileFor(backend, "scene");
            std::error_code ec;
            fs::remove(file, ec);
            // `run` gives --bake-lighting to the application in place of --bake-scene (Keeper::takeOptions) : here, the settings.
            {
                char program[] = "game", option[] = "--bake-scene", scene[] = "lit";
                char *argv[] = {program, option, scene, nullptr};
                DrivenL7 d(backend, true, 3, argv);
                d.game.enableBakedLighting();
                d.game.addScene<Other>("lit");
                d.steps().start = [file](Scene &s)
                { bakedScene(s, LightMode::Baked, dynamic_cast<Other *>(&s) != nullptr ? file.string() : ""); };
                d.start(); // "probe" asked : "lit" started
                CHECK(d.game.sceneName() == "lit");
                int frames = 0;
                while (d.step() && frames < 300)
                    ++frames;
                CHECK(frames < 300);
                CHECK(fs::is_regular_file(file));
                CHECK(d.game.error().empty());
            }
            {
                char program[] = "game", option[] = "--bake-scene", scene[] = "probe";
                char *argv[] = {program, option, scene, nullptr};
                DrivenL7 d(backend, true, 3, argv);
                d.game.enableBakedLighting();
                d.steps().start = [](Scene &s) { bakedScene(s, LightMode::Baked, ""); }; // no file
                d.start();
                int frames = 0;
                while (d.step() && frames < 300)
                    ++frames;
                INFO("frames ", frames);
                CHECK(frames < 5); // not the 60 frames of the time limit of --bake-lighting
                CHECK(d.game.error().find("declares no baked lighting file") != std::string::npos);
            }
            {
                char program[] = "game", option[] = "--bake-scene", scene[] = "cave";
                char *argv[] = {program, option, scene, nullptr};
                DrivenL7 d(backend, true, 3, argv);
                auto created = app::Application::create(d.game.settings());
                REQUIRE(created.has_value());
                d.application = std::move(*created);
                auto attached = d.game.attach(*d.application, "probe");
                REQUIRE_FALSE(attached.has_value());
                CHECK((attached.error().code == orosmo::core::ErrorCode::kNotFound));
                CHECK(attached.error().message.find("cave") != std::string::npos);
            }
            fs::remove(file, ec);
        }
    }
}
