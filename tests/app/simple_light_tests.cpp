// M10 L1 : ombre d'une ponctuelle (sur demande) et d'un projecteur de plus de 85 degrés.
// API-40 : lumières inactives (`setActive(false)` : plus de lumière ni d'ombre, réglages gardés), projecteur (`spotLight`, angle,
// bord), lueur (`setGlow`, `Shape::glow`, émission des matériaux glTF par défaut) et bloom (`Game::setBloom` : Auto, On, Off ; une
// image sans rien qui luise est exactement celle sans bloom). GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/assets/model.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/post_effects.hpp>
#include <orosmo/renderer/render_graph.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/ssr.hpp>
#include <orosmo/renderer/transparent_feature.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/ui/debug_tools.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

// Un panneau carré de 2 m face à +z, un matériau qui émet `emissive` (noir : rien).
orosmo::assets::Model makePanel40(orosmo::core::Vec3 emissive)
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

struct Steps40
{
    std::function<void(Scene &)> start;
};

struct Probe40 : Scene
{
    void start() override
    {
        if (data<Steps40>().start)
            data<Steps40>().start(*this);
    }
    using Scene::ambientLight;
    using Scene::areaLight;
    using Scene::cube;
    using Scene::diskLight;
    using Scene::group;
    using Scene::model;
    using Scene::objects;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::pointLight;
    using Scene::setGlow;
    using Scene::sphere;
    using Scene::spotLight;
    using Scene::sunLight;
};

app::ApplicationSettings settings40(rhi::Backend backend, const orosmo::core::IClock *clock, bool ui = false)
{
    app::ApplicationSettings s;
    s.title = "api-40 test";
    s.width = 128;
    s.height = 128;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = ui;
    s.frames = 100000;
    s.clock = clock;
    s.maxFrameDelta = std::chrono::seconds(2);
    return s;
}

struct Driven40
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven40(rhi::Backend backend, bool ui = false) : game(settings40(backend, &clock, ui)) { game.addScene<Probe40>("probe"); }
    ~Driven40() { game.detach(); }
    Driven40(const Driven40 &) = delete;
    Driven40 &operator=(const Driven40 &) = delete;

    Steps40 &steps() { return game.data<Steps40>(); }
    Probe40 &scene() { return *static_cast<Probe40 *>(game.scene()); }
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
    const app::LightComponent &light(Entity entity)
    {
        const app::LightComponent *c = std::as_const(application->world()).get(entity, application->components().light);
        REQUIRE(c != nullptr);
        return *c;
    }
    std::uint32_t shadowViews() { return application->shadows() != nullptr ? application->shadows()->stats().views : 0u; }
};

// Débogage : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dump(const orosmo::renderer::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        (void)orosmo::renderer::savePng(image, std::filesystem::path(folder) / (name + ".png"));
}

int largestDifference(const orosmo::renderer::Image &a, const orosmo::renderer::Image &b)
{
    REQUIRE(a.rgba.size() == b.rgba.size());
    int largest = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        largest = std::max(largest, std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i])));
    return largest;
}

std::size_t darkerPixels(const orosmo::renderer::Image &with, const orosmo::renderer::Image &without)
{
    std::size_t darker = 0;
    for (std::size_t i = 0; i < with.rgba.size(); i += 4)
        darker += with.rgba[i] + 20 < without.rgba[i] ? 1u : 0u;
    return darker;
}

// Canal `c` (0 rouge) du pixel (x, y).
int channel(const orosmo::renderer::Image &image, std::uint32_t x, std::uint32_t y, int c)
{
    return image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4 + static_cast<std::size_t>(c)];
}

// The brightest value of channel `c` in the columns [x0, x1).
int brightest(const orosmo::renderer::Image &image, std::uint32_t x0, std::uint32_t x1, int c)
{
    int most = 0;
    for (std::uint32_t y = 0; y < image.height; ++y)
        for (std::uint32_t x = x0; x < x1; ++x)
            most = std::max(most, channel(image, x, y, c));
    return most;
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-40 an inactive light no longer lights nor casts a shadow ; it keeps its settings ; back, the same picture")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity sun{};
            d.steps().start = [&sun](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {12.0f, 1.0f, 12.0f}});
                s.cube({.position = {0.0f, 2.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}});
                sun = s.sunLight({-0.5f, -1.0f, 0.0f}, Color::white, 0.9f).setShadowResolution(1024).setShadowPriority(3);
                s.ambientLight(0.2f);
                s.placeCamera({0.0f, 10.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto lit = d.picture();
            CHECK(d.shadowViews() > 0);

            sun.setActive(false);
            CHECK_FALSE(sun.active());
            CHECK_FALSE(d.scene().objects()[2].active);
            const auto dark = d.picture();
            CHECK(d.shadowViews() == 0); // no picture of its shadow, no room in the atlas
            CHECK(darkerPixels(dark, lit) > 1000);
            const app::LightComponent &kept = d.light(sun);
            CHECK_FALSE(kept.enabled);
            CHECK(kept.intensity == doctest::Approx(0.9)); // a real switch, not intensity 0
            CHECK(kept.castShadows);
            CHECK(kept.shadowResolution == 1024u);
            CHECK(kept.shadowPriority == 3);

            sun.setActive(true);
            CHECK(sun.active());
            const auto back = d.picture();
            CHECK(d.shadowViews() > 0);
            CHECK(largestDifference(lit, back) <= 2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-40 point, spot and ambient lights switch off and on too ; a light of a group follows it, its own choice wins")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            Entity point{}, spot{}, ambient{}, own{};
            Group lamps;
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {12.0f, 1.0f, 12.0f}});
                // A long range : hardly any falloff, each light shows well.
                point = s.pointLight({-2.0f, 1.5f, 0.0f}, Color::red, 1.0f, 100.0f);
                spot = s.spotLight({2.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 30.0f, Color::green, 1.0f, 100.0f);
                ambient = s.ambientLight(0.3f);
                own = s.pointLight({0.0f, 1.5f, 2.0f}, Color::blue, 1.0f, 100.0f);
                lamps = s.group("lamps");
                (void)lamps.add(point);
                (void)lamps.add(own);
                own.setActive(true); // its own choice
                s.placeCamera({0.0f, 10.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto all = d.picture();
            dump(all, "lights-all");
            lamps.setActive(false);
            CHECK_FALSE(point.active());
            CHECK(own.active());
            CHECK_FALSE(d.light(point).enabled);
            CHECK(d.light(own).enabled);
            lamps.setActive(true);
            CHECK(largestDifference(all, d.picture()) <= 2);
            int n = 0;
            for (const Entity light : {point, spot, ambient})
            {
                light.setActive(false);
                CHECK_FALSE(light.active());
                const auto without = d.picture();
                dump(without, "lights-without-" + std::to_string(n++));
                CHECK(largestDifference(all, without) > 20);
                light.setActive(true);
                CHECK(largestDifference(all, d.picture()) <= 2);
            }
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-40 the debug tools (F12) list an inactive light as inactive")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend, true);
            d.game.setDebugTools(true);
            d.steps().start = [](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.sunLight({0.0f, -1.0f, 0.0f}).setName("sun").setActive(false);
                s.spotLight({0.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}).setName("torch");
            };
            d.start();
            d.frames();
            orosmo::ui::debug::DebugTools *tools = d.game.debugTools();
            REQUIRE(tools != nullptr);
            const auto listed = tools->console().execute("objects");
            REQUIRE(listed.has_value());
            const auto lineOf = [&listed](const std::string &name)
            {
                const std::size_t at = listed->find("\"" + name + "\"");
                return at == std::string::npos ? std::string() : listed->substr(at, listed->find('\n', at) - at);
            };
            CHECK(lineOf("sun").find("(inactive)") != std::string::npos);
            CHECK_FALSE(lineOf("torch").empty());
            CHECK(lineOf("torch").find("(inactive)") == std::string::npos);
            tools->open();
            tools->selectTab(orosmo::ui::debug::DebugTab::kEntities);
            d.frames(2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-40 spotLight : a cone of light ; angle and softness, refused out of range ; it casts a shadow")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity spot{}, sun{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                spot = s.spotLight({0.0f, 4.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 20.0f, Color::white, 1.0f, 100.0f).setName("torch");
                sun = s.sunLight({0.0f, -1.0f, 0.0f}).setActive(false);
                s.ambientLight(0.0f);
                s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto cone = d.picture();
            CHECK(channel(cone, 64, 64, 1) > 100); // under the spot
            CHECK(channel(cone, 4, 4, 1) < 10);    // far outside its cone
            dump(cone, "spot-cone");
            const std::vector<ObjectInfo> list = d.scene().objects();
            REQUIRE(list.size() == 4); // the plane, the spot, the sun, the ambient light
            CHECK(list[1].kind == ObjectKind::SpotLight);
            CHECK(kindName(ObjectKind::SpotLight) == "spot light");

            const app::LightComponent &c = d.light(spot);
            CHECK(c.type == orosmo::renderer::LightType::kSpot);
            CHECK(c.outerAngleDegrees == doctest::Approx(20.0));
            CHECK(c.innerAngleDegrees == doctest::Approx(16.0)); // softness 0.2
            CHECK(c.castShadows);
            spot.setSpotAngle(40.0f);
            CHECK(d.light(spot).outerAngleDegrees == doctest::Approx(40.0));
            CHECK(d.light(spot).innerAngleDegrees == doctest::Approx(32.0));
            spot.setSpotSoftness(0.5f);
            CHECK(d.light(spot).innerAngleDegrees == doctest::Approx(20.0));
            spot.setSpotAngle(180.0f).setSpotAngle(0.0f).setSpotSoftness(1.5f).setSpotSoftness(-0.1f); // refused, logged
            CHECK(d.light(spot).outerAngleDegrees == doctest::Approx(40.0));
            CHECK(d.light(spot).innerAngleDegrees == doctest::Approx(20.0));
            sun.setSpotAngle(10.0f); // not a spot : refused
            CHECK(d.light(sun).outerAngleDegrees == doctest::Approx(30.0));
            const auto wider = d.picture();
            CHECK(channel(wider, 44, 64, 1) > channel(cone, 44, 64, 1) + 20); // the cone is wider (about 2 m from its axis)

            d.scene().cube({.position = {0.0f, 1.5f, 0.0f}, .size = {1.0f, 0.2f, 1.0f}, .color = Color::grey});
            d.frames(3);
            CHECK(d.shadowViews() >= 1); // a view of the spot
            spot.setActive(false);
            d.frames(3);
            CHECK(d.shadowViews() == 0);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("M10-L1 a point light casts a shadow when asked ; a spot wider than 85 degrees casts one too (REN-09, G174)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity lamp{}, spot{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                s.cube({.position = {0.0f, 1.0f, 0.0f}, .color = Color::grey});
                lamp = s.pointLight({2.5f, 3.0f, 0.0f}, Color::white, 1.0f, 100.0f);
                spot = s.spotLight({2.5f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 120.0f, Color::white, 1.0f, 100.0f).setActive(false);
                s.ambientLight(0.0f);
                s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto unshadowed = d.picture();
            CHECK_FALSE(d.light(lamp).castShadows); // not by default : six pictures each (G925, A129)
            CHECK(d.shadowViews() == 0);
            lamp.setShadow(Shadow::Cast);
            const auto shadowed = d.picture();
            CHECK(d.light(lamp).castShadows);
            CHECK(d.shadowViews() == 6);                     // the six faces of a cube
            CHECK(darkerPixels(shadowed, unshadowed) > 100); // the cube's shadow on the ground, away from the lamp
            dump(shadowed, "point-shadow");

            lamp.setActive(false);
            spot.setActive(true);
            CHECK(d.light(spot).castShadows); // as the sun
            const auto wide = d.picture();
            CHECK(d.shadowViews() == 5); // the faces its cone reaches (not the one above it)
            spot.setShadow(Shadow::NoCast);
            const auto wideUnshadowed = d.picture();
            CHECK(d.shadowViews() == 0);
            CHECK(darkerPixels(wide, wideUnshadowed) > 100);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "M10-L4 soft shadows : off by default ; setSoftShadows widens the edge ; setSourceAngle 0 is the sharp picture ; refused values")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity sun{}, lamp{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                s.cube({.position = {0.0f, 3.0f, 0.0f}, .color = Color::grey}); // floating : a wide penumbra on the ground
                sun = s.sunLight({-0.2f, -1.0f, -0.1f});
                lamp = s.pointLight({4.0f, 2.0f, 0.0f}, Color::white, 0.5f, 10.0f);
                s.ambientLight(0.2f);
                s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            orosmo::renderer::ShadowFeature *shadows = d.application->shadows();
            REQUIRE(shadows != nullptr);
            CHECK_FALSE(d.game.softShadows());
            CHECK_FALSE(shadows->settings().softShadows); // off by default : the shadows of `enableShadows` as before
            const auto hard = d.picture();
            d.game.setSoftShadows(true);
            CHECK(d.game.softShadows());
            CHECK(shadows->settings().softShadows);
            CHECK(shadows->settings().softSamples == 16); // the samples of ShadowQuality::High
            CHECK(shadows->settings().softSearchSamples == 8);
            sun.setSourceAngle(10.0f);
            lamp.setSourceRadius(0.3f);
            CHECK(d.light(sun).sourceAngle == 10.0f);
            CHECK(d.light(lamp).sourceRadius == 0.3f);
            const auto soft = d.picture();
            CHECK(shadows->lightParams(0).sourceAngle == 10.0f);
            std::size_t changed = 0;
            for (std::size_t i = 0; i < soft.rgba.size(); i += 4)
                changed += std::abs(static_cast<int>(soft.rgba[i]) - static_cast<int>(hard.rgba[i])) > 10 ? 1u : 0u;
            CHECK(changed >= 20); // the edge of the cube's shadow, wider (Mesa llvmpipe : 30 ; a sharp sun gives 0, checked below)
            dump(hard, "pcss-hard");
            dump(soft, "pcss-soft");
            sun.setSourceAngle(0.0f); // a point-like sun : the ordinary filter, exactly
            CHECK(largestDifference(d.picture(), hard) == 0);
            sun.setSourceAngle(std::nanf("")); // refused, logged
            CHECK(d.light(sun).sourceAngle == 0.0f);
            sun.setSourceAngle(-3.0f); // back to the default
            CHECK(d.light(sun).sourceAngle == -1.0f);
            d.game.setSoftShadows(false);
            CHECK_FALSE(shadows->settings().softShadows);
            CHECK(largestDifference(d.picture(), hard) == 0);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("M10-L4b source size per light : two point lights and two spots keep their own setSourceRadius, down to the shadow data")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity small{}, large{}, narrow{}, wide{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                s.cube({.position = {0.0f, 1.0f, 0.0f}, .color = Color::grey});
                small = s.pointLight({-4.0f, 3.0f, 0.0f}, Color::white, 0.5f, 10.0f);
                large = s.pointLight({4.0f, 3.0f, 0.0f}, Color::white, 0.5f, 10.0f);
                narrow = s.spotLight({-2.0f, 5.0f, 2.0f}, {0.0f, -1.0f, 0.0f}, 40.0f);
                wide = s.spotLight({2.0f, 5.0f, 2.0f}, {0.0f, -1.0f, 0.0f}, 40.0f);
                s.ambientLight(0.2f);
                s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            orosmo::renderer::ShadowFeature *shadows = d.application->shadows();
            REQUIRE(shadows != nullptr);
            d.game.setSoftShadows(true);
            small.setShadow(Shadow::Cast); // a point light casts no shadow unless asked (a spot light does)
            large.setShadow(Shadow::Cast);
            // Une taille par entité : deux lumières du même type, deux tailles ; une lumière sans réglage garde la taille par défaut.
            small.setSourceRadius(0.05f);
            large.setSourceRadius(0.6f);
            wide.setSourceRadius(0.4f);
            CHECK(d.light(small).sourceRadius == 0.05f);
            CHECK(d.light(large).sourceRadius == 0.6f);
            CHECK(d.light(narrow).sourceRadius == -1.0f); // défaut : 0,1 m (kDefaultSourceRadius)
            CHECK(d.light(wide).sourceRadius == 0.4f);
            (void)d.picture();
            // Jusqu'au renderer : chaque lumière a son propre LightShadowParams, puis sa propre taille dans le bloc des ombres.
            std::vector<float> radii;
            for (std::size_t i = 0; i < 5; ++i)
                radii.push_back(shadows->lightParams(i).sourceRadius);
            for (const float wanted : {0.05f, 0.6f, 0.4f})
                CHECK(std::ranges::count(radii, wanted) == 1);
            const orosmo::renderer::ShadowGpuData &data = shadows->gpuData();
            REQUIRE(data.points.x == 2.0f);
            const std::array<float, 2> points{data.pointFaceParams[0].w, data.pointFaceParams[6].w};
            CHECK(std::ranges::count(points, 0.05f) == 1);
            CHECK(std::ranges::count(points, 0.6f) == 1);
            REQUIRE(data.atlas.z == 2.0f);
            const std::array<float, 2> spots{data.spotSource[0].x, data.spotSource[0].y};
            CHECK(std::ranges::count(spots, 0.4f) == 1);
            CHECK(std::ranges::count(spots, orosmo::renderer::kDefaultSourceRadius) == 1);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-40 a shape glows with setGlow or Shape::glow, drawn alone while it glows ; removeGlow gives the same picture back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            Entity box{}, ball{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                box = s.cube({.position = {-1.5f, 0.0f, 0.0f}, .color = Color::grey});
                ball = s.sphere({.position = {1.5f, 0.0f, 0.0f}, .color = Color::grey, .glow = {Color::blue, 2.0f}});
                s.ambientLight(0.1f);
                s.placeCamera({0.0f, 0.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto mesh = [&d](Entity e)
            {
                const app::MeshRenderer *r = std::as_const(d.application->world()).get(e, d.application->components().mesh);
                REQUIRE(r != nullptr);
                return *r;
            };
            const auto before = d.picture();
            dump(before, "glow-before");
            CHECK(brightest(before, 64, 128, 2) > 200); // the ball (right) glows blue
            CHECK(brightest(before, 0, 64, 0) < 60);    // the box (left) is dark
            CHECK(mesh(ball).mode == app::DrawMode::kSingle);
            CHECK(mesh(box).mode == app::DrawMode::kInstanced);
            CHECK(d.application->bloomActive()); // Auto : something glows

            box.setGlow(Color::red, 1.5f);
            CHECK(mesh(box).mode == app::DrawMode::kSingle);
            const auto red = d.picture();
            CHECK(brightest(red, 0, 64, 0) > brightest(before, 0, 64, 0) + 100);
            box.setInstanced(true); // refused while it glows
            CHECK(mesh(box).mode == app::DrawMode::kSingle);
            box.setGlow(Color::red, -1.0f); // refused
            CHECK(mesh(box).glow.r > 1.0f); // unchanged (red is not quite 1)

            box.removeGlow();
            ball.removeGlow();
            CHECK(mesh(box).mode == app::DrawMode::kInstanced);
            CHECK(mesh(ball).mode == app::DrawMode::kInstanced);
            const auto none = d.picture();
            CHECK_FALSE(d.application->bloomActive());
            ball.setGlow(Color::blue, 2.0f);
            CHECK(largestDifference(before, d.picture()) <= 2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
            (void)none;
        }
    }

    TEST_CASE("API-40 a glTF material that gives off light glows with no call ; setGlow replaces it, removeGlow gives it back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            Entity lamp{};
            d.steps().start = [&lamp](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                lamp = s.model(makePanel40({1.0f, 0.5f, 0.0f}));
                s.ambientLight(0.0f);
                s.placeCamera({0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto glowing = d.picture();
            CHECK(channel(glowing, 64, 64, 0) > 200);
            CHECK(channel(glowing, 64, 64, 1) > 60);
            CHECK(channel(glowing, 64, 64, 2) < 40);
            CHECK(d.application->bloomActive()); // Auto : the material glows

            lamp.setGlow(Color::black, 0.0f); // the lamp switched off
            const auto off = d.picture();
            CHECK(channel(off, 64, 64, 0) < 40);
            CHECK_FALSE(d.application->bloomActive());
            lamp.setGlow(Color::green, 1.0f);
            const auto green = d.picture();
            CHECK(channel(green, 64, 64, 1) > channel(green, 64, 64, 0) + 80);
            CHECK(channel(green, 64, 64, 0) + 100 < channel(glowing, 64, 64, 0)); // its orange is gone
            lamp.removeGlow();
            CHECK(largestDifference(glowing, d.picture()) <= 2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-40 bloom : Auto without anything glowing is exactly the picture without bloom ; On, Off ; detach gives it back")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            CHECK(d.game.bloom() == Bloom::Auto);
            d.steps().start = [](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {12.0f, 1.0f, 12.0f}});
                s.cube({.position = {0.0f, 1.0f, 0.0f}, .color = Color::orange});
                s.sphere({.position = {2.0f, 1.0f, 0.0f}, .color = Color::white});
                s.sunLight({-0.5f, -1.0f, -0.3f}, Color::white, 1.0f);
                s.pointLight({-2.0f, 1.0f, 1.0f}, Color::yellow, 3.0f);
                s.ambientLight(0.2f);
                s.placeCamera({0.0f, 6.0f, 8.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto automatic = d.picture();
            CHECK_FALSE(d.application->bloomActive());
            d.game.setBloom(Bloom::Off);
            CHECK(d.game.bloom() == Bloom::Off);
            const auto off = d.picture();
            CHECK(largestDifference(automatic, off) == 0); // rule 2 : nothing glows, the same picture

            d.game.setBloom(Bloom::On);
            const auto on = d.picture();
            CHECK(d.application->bloomActive());
            d.game.setBloom(Bloom::Off);
            CHECK(largestDifference(off, d.picture()) == 0);
            CHECK_FALSE(d.application->bloomActive());
            d.game.setBloom(Bloom::Auto);
            d.scene().cube({.position = {-2.0f, 1.0f, 0.0f}, .glow = {Color::white, 4.0f}});
            d.frames(2);
            CHECK(d.application->bloomActive());
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
            d.game.detach();
            CHECK(d.application->bloom() == app::BloomMode::kOff); // the application's own again
            (void)on;
        }
    }
    TEST_CASE("G1451 half-resolution shadows : a lit spot narrower than the step between their samples keeps its shadow")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity lamp{};
            Entity cover{};
            d.steps().start = [&](Scene &s)
            {
                Probe40 &p = static_cast<Probe40 &>(s);
                p.plane({.size = {60.0f, 1.0f, 60.0f}, .color = Color::white});
                lamp = p.spotLight({0.0f, 2.5f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, Color::white, 3.0f, 40.0f).setShadow(Shadow::Cast);
                cover = p.cube({.position = {0.0f, 2.0f, 0.0f}, .size = {0.5f, 0.1f, 0.5f}, .color = Color::black});
                p.placeCamera({0.0f, 30.0f, 40.0f}, {0.0f, 0.0f, 0.0f}); // about half a metre a pixel : the lit disk is one or two pixels
            };
            d.start();
            int lit = 0;
            for (int step = 0; step < 6; ++step)
            {
                const float x = 0.19f * static_cast<float>(step);
                CAPTURE(x);
                lamp.setPosition({x, 2.5f, 0.31f * x});
                cover.setPosition({x, 2.0f, 0.31f * x});
                cover.setShadow(Shadow::NoCast);
                d.game.setShadowHalfResolution(false);
                const auto open = d.picture();
                dump(open, "g1451-open-" + std::to_string(step));
                cover.setShadow(Shadow::Cast |
                                Shadow::Dedicated); // its own picture reaches past the cone, unlike the ordinary one of the lamp
                const auto whole = d.picture();
                d.game.setShadowHalfResolution(true);
                const auto half = d.picture();
                lit = std::max(lit, largestDifference(open, whole));
                CHECK(largestDifference(whole, half) <= 2);
            }
            CHECK(lit > 20); // the lamp does light the ground when nothing covers it
            CHECK(d.game.error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1312 setShadowHalfResolution : off by default ; on, almost the same picture (soft edges a little different), its pass "
              "before the scene ; five shadowed lights, a shape that receives none, contact shadows ; off, the picture of before")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows().setSoftShadows();
            CHECK_FALSE(d.game.shadowHalfResolution());
            d.steps().start = [&](Scene &s)
            {
                Probe40 &p = static_cast<Probe40 &>(s);
                p.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
                p.cube({.position = {0.0f, 0.5f, 0.0f}, .size = {0.8f, 1.0f, 0.8f}, .color = Color::grey});
                p.sphere({.position = {1.3f, 0.5f, 0.6f}, .size = {1.0f, 1.0f, 1.0f}, .color = Color::red});
                // Receives no shadow : the half resolution must not give it one.
                p.cube({.position = {-1.5f, 0.05f, 0.8f}, .size = {1.2f, 0.1f, 1.2f}, .color = Color::green}).setShadow(Shadow::NoReceive);
                p.sunLight({0.6f, -1.0f, -0.4f}, Color::white, 0.5f);
                // Four more shadowed lights : the fifth of all has no channel and is computed whole.
                for (const float x : {-2.0f, -0.7f, 0.7f, 2.0f})
                    p.spotLight({x, 3.0f, 2.0f}, {-0.3f * x, -1.0f, -0.6f}, 50.0f, Color::white, 1.0f, 12.0f).setShadow(Shadow::Cast);
                p.ambientLight(0.1f);
                p.placeCamera({0.0f, 2.6f, 4.2f}, {0.0f, 0.2f, 0.0f});
            };
            d.start();
            orosmo::renderer::SceneRenderer &renderer = d.application->scene();
            const auto passes = [&] { return renderer.renderGraph().executionOrder(); };
            const auto whole = d.picture();
            CHECK(d.shadowViews() >= 5);
            CHECK(std::ranges::count(passes(), "shadow.half") == 0);

            d.game.setShadowHalfResolution(true);
            CHECK(d.game.shadowHalfResolution());
            const auto half = d.picture();
            dump(whole, std::string("g1312-whole-") + std::string(rhi::toString(backend)));
            dump(half, std::string("g1312-half-") + std::string(rhi::toString(backend)));
            const std::vector<std::string> order = passes();
            const auto rank = [&order](const char *name) { return std::ranges::find(order, name) - order.begin(); };
            CHECK(rank("shadow.half") < rank("scene"));
            CHECK(rank("half.guide") < rank("scene"));
            // A still scene keeps its shadow images (G1317) ; redrawn, they come before the half-resolution pass that reads them.
            CHECK(std::ranges::count(order, "shadow.atlas") == 0);
            d.application->shadows()->invalidate();
            d.frames(1);
            const std::vector<std::string> redrawn = passes();
            const auto atlas = std::ranges::find(redrawn, "shadow.atlas");
            REQUIRE(atlas != redrawn.end());
            CHECK(atlas < std::ranges::find(redrawn, "shadow.half"));
            CHECK(largestDifference(d.picture(), half) == 0);
            std::size_t apart = 0;
            for (std::size_t i = 0; i < whole.rgba.size(); i += 4)
                apart += std::abs(int{whole.rgba[i + 1]} - int{half.rgba[i + 1]}) > 24 ? 1u : 0u;
            INFO("largest difference ", largestDifference(whole, half), ", pixels more than 24/255 apart: ", apart);
            CHECK(apart < whole.rgba.size() / 4 / 100); // under 1 %, in the soft edges
            CHECK(largestDifference(whole, half) > 0);  // the shadows do come from the half-resolution pass

            // Fast edges : no whole computation in the programs. Five shadowed lights : the shadows keep it (one has no channel).
            d.game.setHalfResolutionEdges(HalfResolutionEdges::Fast);
            CHECK((d.game.halfResolutionEdges() == HalfResolutionEdges::Fast));
            const auto defined = [&](const char *name)
            { return std::ranges::any_of(renderer.shaderDefines(), [name](const auto &define) { return define.first == name; }); };
            const auto fast = d.picture();
            CHECK(defined("OROSMO_HALF_FAST_EDGES"));
            CHECK_FALSE(defined("OROSMO_SHADOW_HALF_ALL"));
            std::size_t fastApart = 0;
            for (std::size_t i = 0; i < whole.rgba.size(); i += 4)
                fastApart += std::abs(int{whole.rgba[i + 1]} - int{fast.rgba[i + 1]}) > 24 ? 1u : 0u;
            INFO("fast edges: pixels more than 24/255 apart: ", fastApart);
            CHECK(fastApart < whole.rgba.size() / 4 / 50); // under 2 %
            d.game.setHalfResolutionEdges(HalfResolutionEdges::Exact);
            CHECK(largestDifference(d.picture(), half) == 0);

            d.game.setShadowHalfResolution(false);
            CHECK(largestDifference(d.picture(), whole) == 0);
            CHECK(std::ranges::count(passes(), "shadow.half") == 0);

            // Contact shadows stay computed for each pixel, on top of the half-resolution shadows.
            orosmo::renderer::ShadowFeature *shadows = d.application->shadows();
            REQUIRE(shadows != nullptr);
            renderer.setDepthAsTextureEnabled(true);
            orosmo::renderer::ShadowSettings settings = shadows->settings();
            settings.contactShadows = true;
            REQUIRE(shadows->setSettings(settings).has_value());
            d.game.setShadowHalfResolution(true);
            d.picture();
            CHECK(shadows->settings().halfResolution);
            CHECK(shadows->stats().contactShadows);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("G1450 contact shadows before the scene, with a glass and a blended object that are not in the depth prepass : no draw "
              "refused ; the picture of the march in the scene ; a draw outside the prepass brings that march back")
    {
        REQUIRE_GPU_ALLOWED();
        namespace rd = orosmo::renderer;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows().setSoftShadows().setShadowHalfResolution(true);
            d.steps().start = [&](Scene &s)
            {
                Probe40 &p = static_cast<Probe40 &>(s);
                p.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
                for (int i = 0; i < 6; ++i)
                    p.cube(
                        {.position = {-1.5f + 0.6f * static_cast<float>(i), 0.06f, 0.6f}, .size = glm::vec3(0.12f), .color = Color::grey});
                p.sphere({.position = {0.9f, 0.4f, 1.2f}, .size = glm::vec3(0.8f), .color = Color::white, .roughness = 0.05f})
                    .setTransmission(1.0f, 1.5f);
                p.sunLight({0.5f, -0.8f, 0.6f}, Color::white, 1.0f);
                p.ambientLight(0.1f);
                p.placeCamera({0.0f, 1.4f, 3.2f}, {0.0f, 0.1f, 0.4f});
            };
            d.start();
            rd::SceneRenderer &renderer = d.application->scene();
            auto feature = rd::TransparentFeature::create(d.application->renderContext());
            REQUIRE(feature.has_value());
            auto added = renderer.addFeature(std::move(*feature));
            REQUIRE(added.has_value());
            auto *transparent = static_cast<rd::TransparentFeature *>(*added);
            auto data = rd::MeshBuilder(rd::MeshLayout::kColored).addBox(glm::vec3(0.3f), glm::vec4(0.2f, 0.5f, 0.9f, 1.0f)).build();
            REQUIRE(data.has_value());
            auto pane = rd::Mesh::create(d.application->device(), *data);
            REQUIRE(pane.has_value());
            pane->setPosition({-0.8f, 0.4f, 1.3f});
            bool outside = false;
            d.application->onRender(
                [&](app::Application &, app::RenderFrame &frame) -> orosmo::core::Result<>
                {
                    if (outside)
                    {
                        const auto nothing = [](rhi::CommandEncoder &, rhi::BindGroupHandle) -> orosmo::core::Result<> { return {}; };
                        if (auto r = frame.scene.drawCustom(nothing); !r)
                            return std::unexpected(r.error());
                    }
                    auto r = transparent->submit(frame.scene, *pane, {.alpha = 0.4f});
                    return r ? orosmo::core::Result<>{} : std::unexpected(r.error());
                });
            const auto off = d.picture();
            rd::ShadowFeature *shadows = d.application->shadows();
            REQUIRE(shadows != nullptr);
            rd::ShadowSettings settings = shadows->settings();
            settings.contactShadows = true;
            REQUIRE(shadows->setSettings(settings).has_value());
            const auto mask = d.picture();
            const auto ran = [&](const char *name) { return std::ranges::count(renderer.renderGraph().executionOrder(), name); };
            CHECK(ran("transmission") == 1);
            CHECK(ran("shadow.contact") == 1);
            CHECK(d.game.error().empty());
            outside = true;
            d.frames(4);
            const auto march = d.picture();
            CHECK(ran("shadow.contact") == 0);
            CHECK(ran("shadow.contact.depth") == 1);
            CHECK(shadows->stats().contactShadows);
            std::size_t contact = 0;
            std::size_t apart = 0;
            for (std::size_t i = 0; i < off.rgba.size(); i += 4)
            {
                contact += std::abs(int{off.rgba[i + 1]} - int{mask.rgba[i + 1]}) > 8 ? 1u : 0u;
                apart += std::abs(int{march.rgba[i + 1]} - int{mask.rgba[i + 1]}) > 8 ? 1u : 0u;
            }
            MESSAGE(std::string(rhi::toString(backend)), ": ", contact, " pixels in a contact shadow, ", apart, " differ from the march");
            CHECK(contact > 0);
            CHECK(apart * 1000 < off.rgba.size() / 4); // the blended box marches in the half-resolution depth : a few pixels
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("G1315 setHalfResolutionEdges : an application's own choice is kept until the game asks ; with fast edges a fifth shadowed "
              "light changes the programs before the picture that shows it")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows().setSoftShadows().setShadowHalfResolution(true);
            d.steps().start = [&](Scene &s)
            {
                Probe40 &p = static_cast<Probe40 &>(s);
                p.plane({.size = {8.0f, 1.0f, 8.0f}, .color = Color::white});
                p.cube({.position = {0.0f, 0.5f, 0.0f}, .size = {0.8f, 1.0f, 0.8f}, .color = Color::grey});
                p.sunLight({0.6f, -1.0f, -0.4f}, Color::white, 0.5f);
                for (const float x : {-2.0f, 0.0f, 2.0f})
                    p.spotLight({x, 3.0f, 2.0f}, {-0.3f * x, -1.0f, -0.6f}, 50.0f, Color::white, 1.0f, 12.0f).setShadow(Shadow::Cast);
                p.placeCamera({0.0f, 2.6f, 4.2f}, {0.0f, 0.2f, 0.0f});
            };
            auto created = app::Application::create(d.game.settings());
            REQUIRE(created.has_value());
            d.application = std::move(*created);
            orosmo::renderer::SceneRenderer &renderer = d.application->scene();
            renderer.setHalfLightingEdges(orosmo::renderer::HalfLightingEdges::kFast); // the application's own
            REQUIRE(d.game.attach(*d.application, "probe").has_value());
            CHECK((renderer.halfLightingEdges() == orosmo::renderer::HalfLightingEdges::kFast));
            // The definitions the programs of the picture are made with (frozen at `beginFrame`), read while it is drawn.
            bool all = false;
            d.application->onRender(
                [&all](app::Application &, app::RenderFrame &frame) -> orosmo::core::Result<>
                {
                    const auto info = frame.scene.sceneDrawInfo();
                    REQUIRE(info.has_value());
                    all = std::ranges::any_of(info->defines, [](const auto &define) { return define.first == "OROSMO_SHADOW_HALF_ALL"; });
                    return {};
                });
            d.picture();
            CHECK(all); // the sun and three spot lights : a channel each

            // A baked light whose data is loaded has no shadow of its own any more : no channel, nothing remembered.
            d.application->lights().setBakedLighting(orosmo::renderer::BakedLightingState::kLoaded);
            const Entity baked = d.scene().spotLight({0.7f, 3.0f, 2.0f}, {-0.2f, -1.0f, -0.6f}, 50.0f, Color::white, 1.0f, 12.0f);
            baked.setLightMode(LightMode::Baked);
            d.frames(2);
            CHECK(all);
            baked.setActive(false);
            d.frames(1);
            d.application->lights().setBakedLighting(orosmo::renderer::BakedLightingState::kNone);
            d.frames(1);
            CHECK(all);

            const Entity fifth = d.scene().spotLight({-0.7f, 3.0f, 2.0f}, {0.2f, -1.0f, -0.6f}, 50.0f, Color::white, 1.0f, 12.0f);
            fifth.setShadow(Shadow::Cast);
            d.frames(1);
            CHECK_FALSE(all); // counted before the programs of that picture were chosen
            fifth.setActive(false);
            d.frames(2);
            CHECK_FALSE(all); // sticky : no recompilation each time a light comes and goes

            d.game.setHalfResolutionEdges(HalfResolutionEdges::Exact);
            CHECK((renderer.halfLightingEdges() == orosmo::renderer::HalfLightingEdges::kExact));
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("G1304 bloom and tonemapping redone after the reflections added later : same picture, still last in the graph")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.setBloom(Bloom::On);
            d.steps().start = [](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {12.0f, 1.0f, 12.0f}});
                s.cube({.position = {0.0f, 1.0f, 0.0f}, .glow = {Color::white, 4.0f}});
                s.ambientLight(0.2f);
                s.placeCamera({0.0f, 6.0f, 8.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto bloomed = d.picture();
            REQUIRE(d.application->bloomActive());
            // Réflexions ajoutées après le bloom (rendues éteintes) : le bloom et le tonemapping sont recréés AVANT d'être retirés
            // (G1304), puis remis après elles, mêmes réglages et même état : l'image ne change pas.
            auto ssr = d.application->enableReflections();
            INFO((ssr ? std::string() : ssr.error().message));
            REQUIRE(ssr.has_value());
            const std::vector<std::string> names = d.application->scene().featureNames();
            const auto at = [&](const char *name) { return std::find(names.begin(), names.end(), name) - names.begin(); };
            REQUIRE(at(orosmo::renderer::SsrFeature::kName) < static_cast<std::ptrdiff_t>(names.size()));
            CHECK(at(orosmo::renderer::SsrFeature::kName) < at(orosmo::renderer::BloomFeature::kName));
            CHECK(at(orosmo::renderer::BloomFeature::kName) < at(orosmo::renderer::TonemapFeature::kName));
            CHECK(at(orosmo::renderer::TonemapFeature::kName) < static_cast<std::ptrdiff_t>(names.size()));
            CHECK(largestDifference(bloomed, d.picture()) <= 1);
            CHECK(d.application->bloomActive());
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
    TEST_CASE("REN-42 areaLight and diskLight : light from a surface, one side ; size and sides ; refused values ; a shadow")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity panel{}, disk{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}});
                panel = s.areaLight({0.0f, 2.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 3.0f, 1.0f, Color::white, 2.0f, 100.0f).setName("panel");
                disk = s.diskLight({5.0f, 2.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 0.5f, Color::white, 1.0f, 100.0f).setActive(false);
                s.ambientLight(0.0f);
                s.placeCamera({0.0f, 12.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto lit = d.picture();
            dump(lit, "rect-light");
            CHECK(channel(lit, 64, 64, 1) > 60); // under the panel
            CHECK(channel(lit, 64, 64, 1) > channel(lit, 4, 4, 1) + 30);
            const std::vector<ObjectInfo> list = d.scene().objects();
            REQUIRE(list.size() == 4); // the plane, the two lights, the ambient light
            CHECK(list[1].kind == ObjectKind::AreaLight);
            CHECK(list[2].kind == ObjectKind::DiskLight);
            CHECK(kindName(ObjectKind::AreaLight) == "area light");
            CHECK(kindName(ObjectKind::DiskLight) == "disk light");

            const app::LightComponent &c = d.light(panel);
            CHECK(c.type == orosmo::renderer::LightType::kRect);
            CHECK(c.width == doctest::Approx(3.0));
            CHECK(c.height == doctest::Approx(1.0));
            CHECK(c.widthAxis.x == doctest::Approx(1.0)); // facing straight down : its width along x
            CHECK_FALSE(c.twoSided);
            CHECK(c.castShadows);
            CHECK(d.light(disk).type == orosmo::renderer::LightType::kDisk);
            CHECK(d.light(disk).width == doctest::Approx(1.0)); // the diameter

            // Turned up : the floor is behind it, dark ; both sides : lit again.
            panel.setRotation({180.0f, 0.0f, 0.0f});
            const auto behind = d.picture();
            CHECK(channel(behind, 64, 64, 1) < 10);
            panel.setTwoSided(true);
            CHECK(d.light(panel).twoSided);
            CHECK(channel(d.picture(), 64, 64, 1) > 60);
            panel.setRotation({0.0f, 0.0f, 0.0f}).setTwoSided(false);

            panel.setLightSize(6.0f, 2.0f);
            CHECK(d.light(panel).width == doctest::Approx(6.0));
            CHECK(d.light(panel).height == doctest::Approx(2.0));
            const auto bigger = d.picture();
            CHECK(channel(bigger, 64, 64, 1) > channel(lit, 64, 64, 1) + 10); // more of the sky : brighter
            panel.setLightSize(0.0f, 1.0f).setLightSize(2.0f, std::nanf("")); // refused, logged
            CHECK(d.light(panel).width == doctest::Approx(6.0));
            disk.setLightSize(2.0f, 0.0f); // a disk : its diameter, the height is not read
            CHECK(d.light(disk).width == doctest::Approx(2.0));
            Entity sun = d.scene().sunLight({0.0f, -1.0f, 0.0f}).setActive(false);
            sun.setLightSize(1.0f, 1.0f).setTwoSided(true); // not an area light : refused
            CHECK(d.light(sun).width == doctest::Approx(1.0));
            CHECK_FALSE(d.light(sun).twoSided);

            // A shadow : the one of a spot light at its centre.
            d.scene().cube({.position = {0.0f, 1.0f, 0.0f}, .size = {1.0f, 0.2f, 1.0f}, .color = Color::grey});
            d.frames(3);
            CHECK(d.shadowViews() >= 1);
            panel.setActive(false);
            d.frames(3);
            CHECK(d.shadowViews() == 0);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "G1364 area lights without a shadow are computed in their own loop : same picture as in the common loop, where a shadowed one "
        "stays (G1400)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            d.game.enableShadows();
            Entity panel{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {20.0f, 1.0f, 20.0f}, .color = Color::grey});
                panel = s.areaLight({-2.0f, 2.0f, 0.0f}, {0.2f, -1.0f, 0.0f}, 3.0f, 0.3f, Color::white, 10.0f, 100.0f);
                s.diskLight({3.0f, 3.0f, -2.0f}, {0.0f, -1.0f, 0.0f}, 0.5f, Color::white, 8.0f, 100.0f).setShadow(Shadow::NoCast);
                s.pointLight({0.0f, 2.0f, 4.0f}, Color::white, 0.3f, 20.0f);
                s.cube({.position = {2.5f, 1.0f, 3.0f},
                        .size = {1.0f, 1.0f, 1.0f},
                        .color = Color::black,
                        .glow = {Color{1.0f, 0.5f, 0.2f, 1.0f}, 3.0f, true}})
                    .setShadow(Shadow::NoCast); // nothing in the panel's light : its shadow changes nothing
                s.ambientLight(0.0f);
                s.placeCamera({0.0f, 10.0f, 0.01f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto apart = [&]
            {
                return std::ranges::any_of(d.application->scene().shaderDefines(),
                                           [](const auto &define) { return define.first == "OROSMO_AREA_LIGHTS_UNSHADOWED"; });
            };
            const auto common = d.picture(); // the panel asks for a shadow : it stays in the loop of the other lights
            CHECK_FALSE(apart());
            panel.setShadow(Shadow::NoCast);
            const auto alone = d.picture();
            CHECK(apart());
            CHECK(largestDifference(common, alone) <= 1);
            std::size_t lit = 0;
            for (std::size_t i = 1; i < alone.rgba.size(); i += 4)
                lit += alone.rgba[i] > 40 ? 1u : 0u;
            CHECK(lit > 200); // the lights are there : the two pictures are not both dark
            panel.setShadow(Shadow::Cast);
            CHECK(largestDifference(d.picture(), common) == 0);
            CHECK_FALSE(apart());
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "G1400 a shadowed area light beside others that have none : its shadow is seen, the same with half-resolution shadows (its "
        "own channel) and beyond four shadowed lights ; G1380 setAreaLightHalfResolution : on by default, almost the same picture off")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            CHECK(d.game.areaLightHalfResolution());
            d.game.enableShadows().setSoftShadows().setAreaLightHalfResolution(false);
            Entity panel{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {12.0f, 1.0f, 12.0f}, .color = Color::grey});
                s.cube({.position = {-1.0f, 0.8f, 0.0f}, .size = {1.2f, 0.2f, 1.2f}, .color = Color::white}); // under the panel
                panel = s.areaLight({-1.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 0.6f, 0.4f, Color::white, 14.0f, 40.0f);
                s.diskLight({2.5f, 2.0f, -1.5f}, {0.0f, -1.0f, 0.0f}, 0.4f, Color::blue, 8.0f, 40.0f).setShadow(Shadow::NoCast);
                s.areaLight({2.0f, 1.5f, 2.0f}, {0.0f, -1.0f, 0.2f}, 2.0f, 0.2f, Color::red, 5.0f, 40.0f).setShadow(Shadow::NoCast);
                s.ambientLight(0.02f);
                s.placeCamera({0.0f, 6.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            orosmo::renderer::SceneRenderer &renderer = d.application->scene();
            renderer.setHalfAreaMinimum({.alone = 1, .shared = 1}); // the tile from the first light on (G1422)
            const auto defined = [&](const char *name)
            { return std::ranges::any_of(renderer.shaderDefines(), [name](const auto &define) { return define.first == name; }); };
            const auto passes = [&](const char *name) { return std::ranges::count(renderer.renderGraph().executionOrder(), name); };
            const auto farApart = [](const auto &a, const auto &b, int limit)
            {
                std::size_t count = 0;
                for (std::size_t i = 0; i < a.rgba.size(); i += 4)
                    count += std::abs(int{a.rgba[i]} - int{b.rgba[i]}) > limit ||
                                     std::abs(int{a.rgba[i + 1]} - int{b.rgba[i + 1]}) > limit ||
                                     std::abs(int{a.rgba[i + 2]} - int{b.rgba[i + 2]}) > limit
                                 ? 1u
                                 : 0u;
                return count;
            };
            const auto whole = d.picture(); // the panel in the common loop, the two others in their own
            const std::size_t pixels = whole.rgba.size() / 4;
            CHECK(d.shadowViews() >= 1);
            CHECK_FALSE(defined("OROSMO_AREA_LIGHTS_UNSHADOWED"));
            panel.setShadow(Shadow::NoCast);
            const auto noShadow = d.picture();
            CHECK(defined("OROSMO_AREA_LIGHTS_UNSHADOWED"));
            CHECK(farApart(whole, noShadow, 10) > pixels / 100); // the shadow of the slab
            panel.setShadow(Shadow::Cast);

            // Half-resolution shadows : every area light in one loop, the shadow of the panel read in its channel.
            d.game.setShadowHalfResolution(true);
            const auto half = d.picture();
            CHECK(defined("OROSMO_SHADOW_HALF_ALL"));
            INFO("half-resolution shadows: largest difference ", largestDifference(whole, half),
                 ", more than 24/255 apart: ", farApart(whole, half, 24));
            CHECK(farApart(whole, half, 24) < pixels / 100);
            CHECK(farApart(half, noShadow, 10) > pixels / 100);

            // And the lights that have none at half resolution too : the shadowed one is still computed whole.
            d.game.setAreaLightHalfResolution(true);
            CHECK(d.game.areaLightHalfResolution());
            const auto both = d.picture();
            CHECK(passes("area.half") == 1);
            INFO("half-resolution area lights: largest difference ", largestDifference(half, both));
            CHECK(largestDifference(half, both) <= 8);
            CHECK(farApart(half, both, 2) < pixels / 100);
            CHECK(largestDifference(half, both) > 0); // they do come from the tile

            // Full-resolution shadows, the tile alone.
            d.game.setShadowHalfResolution(false);
            const auto alone = d.picture();
            CHECK(passes("shadow.half") == 0);
            CHECK(passes("area.half") == 1);
            CHECK(largestDifference(whole, alone) <= 8);
            CHECK(farApart(whole, alone, 2) < pixels / 100);

            // Every area light shadowed : no pass left. Then the settings off again : the picture of the start.
            d.game.setAreaLightHalfResolution(false);
            CHECK(largestDifference(d.picture(), whole) == 0);
            CHECK(passes("area.half") == 0);

            // Five shadowed lights : more than the channels, the panel goes back to the common loop. Unlit spots : the same picture.
            for (const float x : {-1.5f, -0.5f, 0.5f, 1.5f})
                d.scene().spotLight({x, 3.0f, 2.0f}, {0.0f, -1.0f, 0.0f}, 30.0f, Color::black, 1.0f, 12.0f).setShadow(Shadow::Cast);
            d.game.setShadowHalfResolution(true);
            const auto five = d.picture();
            CHECK_FALSE(defined("OROSMO_SHADOW_HALF_ALL"));
            CHECK(farApart(whole, five, 24) < pixels / 100);
            CHECK(farApart(five, noShadow, 10) > pixels / 100);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "G1380 setAreaLightHalfResolution without enableShadows : an area light that asks for a shadow has none drawn : it is computed "
        "at half resolution")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven40 d(backend);
            Entity panel{};
            d.steps().start = [&](Scene &scene)
            {
                Probe40 &s = static_cast<Probe40 &>(scene);
                s.plane({.size = {12.0f, 1.0f, 12.0f}, .color = Color::grey});
                panel = s.areaLight({-1.0f, 2.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 2.0f, 0.4f, Color::white, 10.0f, 40.0f);
                s.ambientLight(0.02f);
                s.placeCamera({0.0f, 6.0f, 4.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            CHECK(d.application->scene().halfAreaLights());                       // on by default : nothing was asked for
            d.application->scene().setHalfAreaMinimum({.alone = 1, .shared = 1}); // the tile from the first light on (G1422)
            CHECK_FALSE(d.application->lights().realtimeShadows());               // known before the first picture
            // Asked for in the component itself : the simple API asks for nothing without enableShadows.
            d.application->world().get(panel, d.application->components().light)->castShadows = true;
            const auto passes = [&] { return std::ranges::count(d.application->scene().renderGraph().executionOrder(), "area.half"); };
            const auto half = d.picture();
            CHECK(passes() == 1);
            CHECK(channel(half, 48, 64, 1) > 40); // lit
            panel.setActive(false);
            d.frames(2);
            CHECK(passes() == 1); // kept for a while : a light that blinks does not change the programs
            d.frames(static_cast<int>(orosmo::renderer::SceneRenderer::kHalfAreaKeptFrames));
            CHECK(passes() == 0); // no area light any more : nothing to compute
            panel.setActive(true);
            d.game.setAreaLightHalfResolution(false);
            const auto whole = d.picture();
            CHECK(passes() == 0);
            CHECK(largestDifference(half, whole) <= 8);

            // A shadow plugin added later by the program, not by the settings : the area light has its shadow again (review of #201).
            CHECK_FALSE(d.application->lights().realtimeShadows());
            auto shadows = orosmo::renderer::ShadowFeature::create(d.application->renderContext(), {});
            REQUIRE(shadows.has_value());
            (*shadows)->setLights(&d.application->lights());
            REQUIRE(d.application->scene().addFeature(std::move(*shadows)).has_value());
            d.frames(1);
            CHECK(d.application->lights().realtimeShadows());
            CHECK(d.application->lights().areaLightShadows());
            d.application->scene().removeFeature("shadows");
            d.frames(1);
            CHECK_FALSE(d.application->lights().realtimeShadows());

            // A second game refused by an application that already runs one leaves its setting alone ; `detach` gives back the
            // application's own.
            Game second(settings40(backend, &d.clock, false));
            second.addScene<Probe40>("probe");
            second.setAreaLightHalfResolution(true);
            CHECK_FALSE(second.attach(*d.application, "probe").has_value());
            CHECK_FALSE(d.application->scene().halfAreaLights());
            d.game.detach();
            d.application->scene().setHalfAreaLights(true); // the application's own
            d.game.setAreaLightHalfResolution(false);
            REQUIRE(d.game.attach(*d.application, "probe").has_value());
            CHECK_FALSE(d.application->scene().halfAreaLights());
            d.game.detach();
            CHECK(d.application->scene().halfAreaLights());
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
