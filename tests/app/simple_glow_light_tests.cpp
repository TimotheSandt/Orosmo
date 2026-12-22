// REN-43 (M10 L5) : un objet lumineux éclaire les autres si on le demande (`Entity::setEmissiveLighting`,
// `Glow::emissiveLighting`), un seul choix oui ou non (défaut : non, image inchangée). Plan lumineux au-dessus d'un sol, cube, panneau glTF
// qui émet ; suivi (déplacé, lueur retirée, caché, inactif) ; pas d'auto-éclairage ; budget ; l'ombre que le soleil donne d'un cube
// lumineux reçoit sa lumière (M10 bis). GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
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

// Un panneau carré de 2 m face à +z, un matériau double face qui émet `emissive`.
orosmo::assets::Model glowingPanel(orosmo::core::Vec3 emissive)
{
    namespace as = orosmo::assets;
    as::Model m;
    as::MeshPrimitive prim;
    for (int y = 0; y <= 1; ++y)
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 2.0f - 1.0f, static_cast<float>(y) * 2.0f - 1.0f, 0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y));
        }
    prim.indices = {0, 1, 3, 0, 3, 2};
    prim.material = 0;
    m.meshes.push_back({"panel", {prim}});
    m.materials.push_back({});
    m.materials.back().emissiveFactor = emissive;
    m.materials.back().doubleSided = true;
    m.nodes.resize(1);
    m.nodes[0].name = "panel";
    m.nodes[0].mesh = 0;
    m.scenes.push_back({"s", {0}});
    m.defaultScene = 0;
    return m;
}

struct Steps43
{
    std::function<void(Scene &)> start;
};

struct Probe43 : Scene
{
    void start() override
    {
        if (data<Steps43>().start)
            data<Steps43>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::cube;
    using Scene::model;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::sphere;
    using Scene::sunLight;
};

app::ApplicationSettings settings43(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "ren-43 test";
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

struct Driven43
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven43(rhi::Backend backend) : game(settings43(backend, &clock)) { game.addScene<Probe43>("probe"); }
    ~Driven43() { game.detach(); }
    Driven43(const Driven43 &) = delete;
    Driven43 &operator=(const Driven43 &) = delete;

    Steps43 &steps() { return game.data<Steps43>(); }
    Probe43 &scene() { return *static_cast<Probe43 *>(game.scene()); }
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
    orosmo::renderer::Image picture()
    {
        frames(3);
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return *image;
    }
    const app::SceneRenderStats &stats() { return application->sceneSystem().stats(); }
};

// Débogage : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dump(const orosmo::renderer::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        (void)orosmo::renderer::savePng(image, std::filesystem::path(folder) / (name + ".png"));
}

int channel(const orosmo::renderer::Image &image, std::uint32_t x, std::uint32_t y, int c)
{
    return image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4 + static_cast<std::size_t>(c)];
}

// Le sol tout autour du panneau vu d'en haut (à environ 2 m de son centre, hors de lui) : moyenne du vert de quatre pixels.
int around(const orosmo::renderer::Image &image)
{
    return (channel(image, 82, 64, 1) + channel(image, 46, 64, 1) + channel(image, 64, 82, 1) + channel(image, 64, 46, 1)) / 4;
}

// Pixels dont le rouge a monté d'au moins `by` entre deux images, le vert restant à 2 près.
std::size_t redder(const orosmo::renderer::Image &after, const orosmo::renderer::Image &before, int by)
{
    std::size_t count = 0;
    for (std::size_t i = 0; i < after.rgba.size(); i += 4)
        count += after.rgba[i] >= before.rgba[i] + by && std::abs(after.rgba[i + 1] - before.rgba[i + 1]) <= 2 ? 1u : 0u;
    return count;
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("REN-43 a glowing plane above a floor lights it only when asked ; the light follows it ; no glow, hidden, inactive : none")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven43 d(backend);
            d.game.setBloom(Bloom::Off); // a halo would light the floor around the panel too
            Entity panel{}, plain{};
            d.steps().start = [&](Scene &scene)
            {
                Probe43 &s = static_cast<Probe43 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                panel = s.plane(
                    {.position = {0.0f, 1.5f, 0.0f}, .size = {2.0f, 1.0f, 2.0f}, .color = Color::grey, .glow = {Color::white, 3.0f}});
                s.ambientLight(0.0f);
                s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto dark = d.picture();
            dump(dark, "glow-lights-off");
            CHECK_FALSE(panel.emissiveLighting()); // off by default : the floor stays black
            CHECK(around(dark) <= 2);
            CHECK(d.stats().emissiveLights == 0);
            CHECK(channel(dark, 64, 64, 1) > 200); // the panel glows

            panel.setEmissiveLighting(true);
            CHECK(panel.emissiveLighting());
            const auto lit = d.picture();
            dump(lit, "glow-lights-on");
            CHECK(around(lit) > 40);
            CHECK(d.stats().emissiveLights == 2);                                     // two faces : one light each, back to back
            CHECK(std::abs(channel(lit, 64, 64, 1) - channel(dark, 64, 64, 1)) <= 2); // it does not light itself

            // It follows : moved away, the floor here darkens ; back, the same picture.
            panel.setPosition({6.0f, 1.5f, 0.0f});
            const auto moved = d.picture();
            CHECK(around(moved) + 20 < around(lit));
            panel.setPosition({0.0f, 1.5f, 0.0f});
            CHECK(std::abs(around(d.picture()) - around(lit)) <= 2);

            // No glow, hidden, inactive, or the choice taken back : no light.
            panel.removeGlow();
            CHECK(around(d.picture()) <= 2);
            CHECK(d.stats().emissiveLights == 0);
            panel.setGlow(Color::white, 3.0f);
            CHECK(std::abs(around(d.picture()) - around(lit)) <= 2);
            panel.setVisible(false);
            CHECK(around(d.picture()) <= 2);
            panel.setVisible(true).setActive(false);
            CHECK(around(d.picture()) <= 2);
            panel.setActive(true);
            CHECK(std::abs(around(d.picture()) - around(lit)) <= 2);
            panel.setEmissiveLighting(false);
            CHECK(around(d.picture()) <= 2);

            // Asked at its making (`Glow::emissiveLighting`) ; refused on a light (logged, nothing changes).
            plain = d.scene().plane({.position = {0.0f, 1.5f, 0.0f}, .size = {2.0f, 1.0f, 2.0f}, .glow = {Color::white, 3.0f, true}});
            CHECK(plain.emissiveLighting());
            const auto made = d.picture();
            CHECK(std::abs(around(made) - around(lit)) <= 3);
            Entity sun = d.scene().sunLight({0.0f, -1.0f, 0.0f}).setActive(false);
            sun.setEmissiveLighting(true);
            CHECK_FALSE(sun.emissiveLighting());
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("REN-43 a glowing cube lights the floor red but not itself ; a glTF panel that gives off light ; the budget")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven43 d(backend);
            d.game.setBloom(Bloom::Off);
            Entity box{}, lamp{};
            d.steps().start = [&](Scene &scene)
            {
                Probe43 &s = static_cast<Probe43 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                box = s.cube({.position = {0.0f, 0.5f, 0.0f}, .color = Color::grey, .glow = {Color::red, 0.8f}});
                lamp = s.model(glowingPanel({1.0f, 0.5f, 0.0f}));
                lamp.setPosition({4.0f, 1.0f, -3.0f});
                s.ambientLight(0.2f);
                s.placeCamera({0.0f, 4.0f, 6.0f}, {0.0f, 0.5f, 0.0f});
            };
            d.start();
            const auto before = d.picture();
            box.setEmissiveLighting(true);
            const auto after = d.picture();
            dump(before, "glow-cube-before");
            dump(after, "glow-cube-after");
            CHECK(d.stats().emissiveLights == 6);                                         // one per face
            CHECK(redder(after, before, 6) > 250);                                        // the floor around it reddens
            CHECK(std::abs(channel(after, 64, 64, 0) - channel(before, 64, 64, 0)) <= 2); // the cube itself does not change
            CHECK(channel(after, 64, 64, 0) < 250);                                       // (not saturated : a change would show)

            lamp.setEmissiveLighting(true);
            d.frames(2);
            CHECK(d.stats().emissiveLights == 8); // a flat glTF panel : two faces
            // Budget : one light each first (the panel, brighter, before the cube), then the whole shapes ; beyond, none.
            d.application->sceneSystem().setEmissiveLightBudget(2);
            d.frames(2);
            CHECK(d.stats().emissiveLights == 2);
            CHECK(d.stats().emissiveReduced == 2);
            d.application->sceneSystem().setEmissiveLightBudget(1);
            d.frames(2);
            CHECK(d.stats().emissiveLights == 1);
            CHECK(d.stats().emissiveDropped == 1);
            d.application->sceneSystem().setEmissiveLightBudget(orosmo::renderer::kDefaultGlowLightBudget);
            d.frames(2);
            CHECK(d.stats().emissiveLights == 8);
            CHECK(d.stats().emissiveDropped == 0);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    // M10 bis (remarque de l'auteur sur la démo `--scene lighting`) : l'ombre que le soleil donne d'un objet lumineux, sur le sol
    // à côté de lui, reçoit sa lumière : ses lumières n'ont pas d'ombre (ni celle du soleil ni l'objet lui-même ne les arrêtent),
    // donc leur apport dans l'ombre est le même avec ou sans le soleil. Sans le choix, rien ne change.
    TEST_CASE("REN-43 a glowing cube lights the floor in its own sun shadow, as much as with no sun ; without the choice, nothing changes")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven43 d(backend);
            d.game.setBloom(Bloom::Off); // a halo of the cube would light the floor around it too
            d.game.enableShadows();
            Entity box{}, sun{};
            d.steps().start = [&](Scene &scene)
            {
                Probe43 &s = static_cast<Probe43 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                // A 1 m cube on the floor ; the sun (45 degrees, towards +x) casts its shadow on the floor from x = 0.5 to 1.5.
                box = s.cube({.position = {0.0f, 0.5f, 0.0f}, .color = Color::grey, .glow = {Color{1.0f, 0.45f, 0.12f, 1.0f}, 1.6f}});
                sun = s.sunLight({1.0f, -1.0f, 0.0f}, Color::white, 0.8f);
                s.ambientLight(0.0f);
                s.placeCamera({0.0f, 7.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            // Seen from above (x to the right, about 16 pixels a metre ; the cube from 56 to 71) : red of the floor in the shadow,
            // 0.3 m from the +x face (its middle), and in the sun on the other side, as far from the cube (3 × 3 pixels).
            const auto red = [](const orosmo::renderer::Image &image, std::uint32_t x)
            {
                int sum = 0;
                for (std::uint32_t y = 63; y <= 65; ++y)
                    for (std::uint32_t i = x - 1; i <= x + 1; ++i)
                        sum += channel(image, i, y, 0);
                return sum / 9;
            };
            const auto shaded = [&](const orosmo::renderer::Image &image) { return red(image, 76); };
            const auto sunny = [&](const orosmo::renderer::Image &image) { return red(image, 51); };
            const auto plain = d.picture();
            dump(plain, "glow-shadow-off");
            CHECK(shaded(plain) <= 3); // in the sun shadow, no other light : black
            CHECK(sunny(plain) > 60);  // the sun lights the other side
            CHECK(sunny(plain) < 250); // (not saturated : a change would show)

            box.setEmissiveLighting(true);
            const auto lit = d.picture();
            dump(lit, "glow-shadow-on");
            CHECK(shaded(lit) > shaded(plain) + 40); // the cube lights its own sun shadow
            CHECK(sunny(lit) > sunny(plain) + 2);    // and the floor in the sun on the other side

            // Its lights have no shadow : the sun turned off, the floor in its former shadow gets the same light.
            sun.setActive(false);
            const auto noSun = d.picture();
            dump(noSun, "glow-shadow-nosun");
            CHECK(std::abs(shaded(noSun) - shaded(lit)) <= 2);
            CHECK(sunny(noSun) + 40 < sunny(lit)); // (the sun did go out)
            // Both sides, as far from the cube, get as much of its light ; in the sun, its light adds to the sun's : the shadow
            // stays as dark as the sun is bright there, as in reality (the sun is the only light it misses).
            CHECK(std::abs(sunny(noSun) - shaded(noSun)) <= 2);
            // The sum holds because this chain is linear : no `hdr` setting, so no tonemapping, and bloom is off (the 8-bit
            // output is the lit colour clamped to [0, 1], none of the three values near 255). With tonemapping, compare less.
            CHECK(std::abs(sunny(lit) - (sunny(plain) + sunny(noSun))) <= 3);
            sun.setActive(true);

            // Without the choice, the same picture as before, to the pixel, outside the cube ; with no glow at all, the same floor.
            box.setEmissiveLighting(false);
            const auto back = d.picture();
            CHECK(shaded(back) == shaded(plain));
            CHECK(sunny(back) == sunny(plain));
            box.removeGlow();
            const auto dull = d.picture();
            CHECK(shaded(dull) == shaded(plain));
            CHECK(sunny(dull) == sunny(plain));
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
