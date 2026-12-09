// M10 L3 : réflexions écran dans l'API simple (`Game::enableReflections`, `setReflections`, `setReflectionStrength`,
// `Shape::roughness`, `Entity::setRoughness`). Sans `enableReflections`, rien n'est ajouté (règle 2) ; éteintes ou de force 0, la même
// image ; `detach` retire ce que le jeu a ajouté. GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/ssr.hpp>

#include <algorithm>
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

struct StepsL3
{
    std::function<void(Scene &)> start;
};

struct ProbeL3 : Scene
{
    void start() override
    {
        if (data<StepsL3>().start)
            data<StepsL3>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::cube;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::sunLight;
};

app::ApplicationSettings settingsL3(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "m10-l3 test";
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

struct DrivenL3
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit DrivenL3(rhi::Backend backend) : game(settingsL3(backend, &clock)) { game.addScene<ProbeL3>("probe"); }
    ~DrivenL3() { game.detach(); }
    DrivenL3(const DrivenL3 &) = delete;
    DrivenL3 &operator=(const DrivenL3 &) = delete;

    StepsL3 &steps() { return game.data<StepsL3>(); }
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
    orosmo::renderer::Image picture()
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
};

// Débogage : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dumpL3(const orosmo::renderer::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        (void)orosmo::renderer::savePng(image, std::filesystem::path(folder) / (name + ".png"));
}

int largestDifferenceL3(const orosmo::renderer::Image &a, const orosmo::renderer::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    return largest;
}

// Pixels dont le rouge passe au-dessus du vert de 40 de plus dans `with` que dans `without` : le reflet du cube rouge.
std::size_t redderPixels(const orosmo::renderer::Image &with, const orosmo::renderer::Image &without)
{
    std::size_t redder = 0;
    for (std::size_t i = 0; i < with.rgba.size(); i += 4)
    {
        const int a = static_cast<int>(with.rgba[i]) - static_cast<int>(with.rgba[i + 1]);
        const int b = static_cast<int>(without.rgba[i]) - static_cast<int>(without.rgba[i + 1]);
        redder += a > b + 40 ? 1u : 0u;
    }
    return redder;
}

// Un sol miroir gris (métal : le reflet prend sa couleur) sous un cube rouge, éclairés par le soleil. Blanc, le sol éclairé
// saturerait déjà l'image et le reflet, ajouté à l'éclairage de mesh.frag, ne s'y verrait pas (G919).
void mirrorScene(Scene &scene, float shine)
{
    ProbeL3 &s = static_cast<ProbeL3 &>(scene);
    s.plane({.size = {12.0f, 1.0f, 12.0f}, .color = Color::grey, .roughness = 1.0f - shine, .metallic = 1.0f});
    s.cube({.position = {0.0f, 1.0f, 0.0f}, .color = Color::red});
    s.sunLight({-0.3f, -1.0f, -0.4f}, Color::white, 1.0f);
    s.ambientLight(0.3f);
    s.placeCamera({0.0f, 2.0f, 5.0f}, {0.0f, 0.6f, 0.0f});
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("M10-L3 without enableReflections nothing is added ; a shine alone changes nothing")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            orosmo::renderer::Image matte, shiny;
            {
                DrivenL3 d(backend);
                d.steps().start = [](Scene &scene) { mirrorScene(scene, 0.0f); };
                d.start();
                CHECK(d.application->reflections() == nullptr);
                CHECK_FALSE(d.game.reflections());
                matte = d.picture();
            }
            {
                DrivenL3 d(backend);
                d.steps().start = [](Scene &scene) { mirrorScene(scene, 1.0f); };
                d.start();
                CHECK(d.application->reflections() == nullptr);
                shiny = d.picture();
                CHECK(d.application->device().validationErrorCount() == 0);
                CHECK(d.game.error().empty());
            }
            CHECK(largestDifferenceL3(matte, shiny) == 0); // rule 2 : no reflections asked, the same picture
        }
    }

    TEST_CASE(
        "M10-L3 enableReflections : a mirror floor reflects the red cube ; off or of strength 0 the same picture ; detach removes them")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(rhi::toString(backend)));
            DrivenL3 d(backend);
            d.game.enableReflections(ReflectionQuality::High);
            d.steps().start = [](Scene &scene) { mirrorScene(scene, 1.0f); };
            d.start();
            orosmo::renderer::SsrFeature *ssr = d.application->reflections();
            REQUIRE(ssr != nullptr);
            CHECK(ssr->enabled());
            CHECK(ssr->settings().steps == orosmo::renderer::ssrStepsFor(orosmo::renderer::SsrQuality::kHigh));
            CHECK(d.game.reflections());
            const auto on = d.picture();
            dumpL3(on, "l3-simple-on");

            d.game.setReflections(false);
            CHECK_FALSE(ssr->enabled());
            CHECK_FALSE(d.game.reflections());
            const auto off = d.picture();
            dumpL3(off, "l3-simple-off");
            CHECK(redderPixels(on, off) > 40); // the cube's reflection on the floor

            d.game.setReflections(true);
            d.game.setReflectionStrength(0.0f);
            CHECK(ssr->settings().intensity == 0.0f);
            CHECK(largestDifferenceL3(off, d.picture()) <= 1);
            d.game.setReflectionStrength(-1.0f); // refused
            CHECK(ssr->settings().intensity == 0.0f);
            d.game.setReflectionStrength(1.0f);
            CHECK(redderPixels(d.picture(), off) > 40);

            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
            d.game.detach();
            CHECK(d.application->reflections() == nullptr); // removed : the application's own again
        }
    }
}
