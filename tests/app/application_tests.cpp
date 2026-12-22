// A79 lot L13 : façade `app::Application` (A75.1, reste d'A75.9) et composants de rendu de la scène rendus par un système (A73
// point 3). Une application sans fenêtre rend la même image que la même scène construite à la main ; Vulkan qui ne démarre pas
// passe à OpenGL ; les rappels sont appelés dans l'ordre, avec un delta borné et le pas fixe ; le mode de dessin est une propriété
// du composant (seul, instancié, foule). Tests GPU ignorés sans périphérique (`tests::backendsToRun()`).
#include <doctest/doctest.h>

#include "renderer/counting_device.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/result_support.hpp"
#include "support/test_support.hpp"
#include "support/temp_dir.hpp"
#include "tests/ui/cui/test_panel.gen.h"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/anim/crowd.hpp>
#include <orosmo/app/application.hpp>
#include <orosmo/app/game_context.hpp>
#include <orosmo/app/game_module.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/app/resource_pool.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gi_feature.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/render_target.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/sim/simulation.hpp>
#include <orosmo/ui/ui.hpp>

#include <nlohmann/json.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <type_traits>
#include <vector>

namespace fs = std::filesystem;
namespace app = orosmo::app;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;
namespace scn = orosmo::scene;
using orosmo::core::ErrorCode;

namespace
{

constexpr int kSize = 64;

fs::path repo() { return tests::repoRoot(__FILE__); }

app::ApplicationSettings headlessSettings(rhi::Backend backend)
{
    app::ApplicationSettings s;
    s.title = "application test";
    s.width = kSize;
    s.height = kSize;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = repo() / "res";
    s.shaderDirectory = repo() / "shaders" / "rhi";
    s.ui = false;
    s.frames = 1;
    return s;
}

std::unique_ptr<app::Application> createApp(const app::ApplicationSettings &settings)
{
    REQUIRE_GPU_ALLOWED();
    auto created = app::Application::create(settings);
    INFO((created ? std::string() : created.error().message));
    REQUIRE(created.has_value());
    return std::move(*created);
}

rd::MeshBuilder coloredCube()
{
    rd::MeshBuilder builder(rd::MeshLayout::kColored);
    builder.setName("cube").addBox({0.6f, 0.6f, 0.6f}, {0.85f, 0.45f, 0.25f, 1.0f});
    return builder;
}

// Pixels qui diffèrent de plus de `tolerance` sur un canal.
std::size_t differingPixels(const rd::Image &a, const rd::Image &b, std::uint8_t tolerance)
{
    auto diff = rd::compareImages(a, b, tolerance);
    REQUIRE(diff.has_value());
    return static_cast<std::size_t>(diff->outOfTolerance);
}

std::size_t litPixels(const rd::Image &image, const rd::Image &background) { return differingPixels(image, background, 8); }

// ── Jeu de test lié dans l'exécutable (GameSource::fromApi) ───────────────────

struct Counter
{
    std::uint32_t steps = 0;
};

} // namespace

template <> struct orosmo::core::Reflect<Counter>
{
    static constexpr auto fields() { return std::make_tuple(field("steps", &Counter::steps)); }
};

namespace
{

bool counterInit(app::GameContext *ctx)
{
    auto counter = ctx->registerComponent<Counter>("Counter");
    if (!counter)
        return false;
    const auto type = *counter;
    const scn::Entity e = ctx->world().create();
    if (ctx->world().add(e, type) == nullptr)
        return false;
    if (!ctx->addAction("ping", [](const orosmo::ui::Event &) {}))
        return false;
    return ctx
        ->addSystem({"count", orosmo::sim::Phase::kUpdate, 0,
                     [type](orosmo::sim::StepContext &step) { step.world.view(type).each([](scn::Entity, Counter &c) { ++c.steps; }); }})
        .has_value();
}

constexpr OrosmoGameApi kCounterGame{orosmo::app::kGameAbiVersion, "counter", &counterInit, nullptr, nullptr, nullptr};

// ── Destruction : les rappels et leurs captures partent avant le jeu et le périphérique ───────────────────────────

int gAliveCaptures = 0;
int gAliveCapturesAtGameShutdown = -1;

bool lifetimeInit(app::GameContext *) { return true; }
void lifetimeShutdown(app::GameContext *) { gAliveCapturesAtGameShutdown = gAliveCaptures; }

constexpr OrosmoGameApi kLifetimeGame{orosmo::app::kGameAbiVersion, "lifetime", &lifetimeInit, nullptr, nullptr, &lifetimeShutdown};

// Ressource du périphérique tenue par la capture d'un rappel.
std::shared_ptr<rd::Mesh> capturedMesh(app::Application &a)
{
    auto mesh = coloredCube().create(a.device());
    REQUIRE(mesh.has_value());
    ++gAliveCaptures;
    return std::shared_ptr<rd::Mesh>(new rd::Mesh(std::move(*mesh)),
                                     [](rd::Mesh *m)
                                     {
                                         --gAliveCaptures;
                                         delete m;
                                     });
}

// Application dont le périphérique peut faire échouer beginFrame / present.
std::unique_ptr<app::Application> createSpied(rhi::Backend backend, std::uint32_t frames, tests::CountingDevice *&spy)
{
    auto settings = headlessSettings(backend);
    settings.frames = frames;
    settings.createDevice = [&spy](const rhi::DeviceDesc &desc) -> orosmo::core::Result<std::unique_ptr<rhi::Device>>
    {
        auto real = rhi::createDevice(desc);
        if (!real)
            return std::unexpected(real.error());
        auto counting = std::make_unique<tests::CountingDevice>(std::move(*real));
        spy = counting.get();
        return std::unique_ptr<rhi::Device>(std::move(counting));
    };
    auto application = createApp(settings);
    REQUIRE(spy != nullptr);
    return application;
}

// Bras à deux os et deux clips (comme tests/anim/animated_model_tests.cpp).
orosmo::assets::Model makeArm()
{
    namespace as = orosmo::assets;
    using orosmo::core::Vec3;
    auto clip = [](const char *name, int node, const Vec3 &axis, float angle)
    {
        as::AnimationData anim;
        anim.name = name;
        anim.duration = 1.0f;
        as::AnimationChannel ch;
        ch.node = node;
        ch.path = as::AnimationPath::kRotation;
        ch.interpolation = as::Interpolation::kLinear;
        ch.componentCount = 4;
        for (int i = 0; i <= 4; ++i)
        {
            const float t = static_cast<float>(i) / 4.0f;
            const glm::quat q = glm::angleAxis(angle * t, axis);
            ch.times.push_back(t);
            ch.values.insert(ch.values.end(), {q.x, q.y, q.z, q.w});
        }
        anim.channels.push_back(std::move(ch));
        return anim;
    };
    as::Model m;
    as::MeshPrimitive prim;
    for (int y = 0; y <= 3; ++y)
    {
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 0.5f - 0.25f, static_cast<float>(y) * 0.5f, 0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y) / 3.0f);
            const float w = y <= 1 ? 0.0f : (y == 2 ? 0.5f : 1.0f);
            prim.joints.emplace_back(0, 1, 0, 0);
            prim.weights.emplace_back(1.0f - w, w, 0.0f, 0.0f);
        }
    }
    for (std::uint32_t s = 0; s < 3; ++s)
    {
        const std::uint32_t a = s * 2;
        prim.indices.insert(prim.indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
    }
    prim.material = 0;
    m.meshes.push_back({"arm", {prim}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.materials.back().metallicFactor = 0.0f;
    m.nodes.resize(3);
    m.nodes[0].name = "mesh";
    m.nodes[0].mesh = 0;
    m.nodes[0].skin = 0;
    m.nodes[1].name = "shoulder";
    m.nodes[1].children = {2};
    m.nodes[2].name = "elbow";
    m.nodes[2].parent = 1;
    m.nodes[2].translation = Vec3(0.0f, 0.75f, 0.0f);
    as::SkinData skin;
    skin.joints = {1, 2};
    skin.inverseBindMatrices = {orosmo::core::Mat4(1.0f), glm::translate(orosmo::core::Mat4(1.0f), Vec3(0.0f, -0.75f, 0.0f))};
    m.skins.push_back(skin);
    m.animations.push_back(clip("bend", 2, Vec3(0, 0, 1), 1.5f));
    m.animations.push_back(clip("twist", 1, Vec3(0, 1, 0), 3.0f));
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

// M10 L8b : pixels nettement plus sombres dans `with` que dans `without` (canal rouge), lignes [y0, y1), colonnes à partir de
// `kShadowColumn` : là où tombent les ombres, à droite des objets (un objet retiré ne compte pas).
constexpr std::uint32_t kShadowColumn = 48;

std::size_t darkerRows(const rd::Image &with, const rd::Image &without, std::uint32_t y0, std::uint32_t y1)
{
    std::size_t count = 0;
    for (std::uint32_t y = y0; y < y1 && y < with.height; ++y)
        for (std::uint32_t x = kShadowColumn; x < with.width; ++x)
        {
            const std::size_t i = (static_cast<std::size_t>(y) * with.width + x) * 4;
            count += with.rgba[i] + 20 < without.rgba[i] ? 1u : 0u;
        }
    return count;
}

// M10 L8b : vue de dessus (128 × 128) d'un sol, sous un soleil penché vers +x : l'ombre d'un objet tombe à côté de lui. Les trois
// bandes de lignes de l'image couvrent z ≈ -2,5, 0 et 2,5 (haut, milieu, bas).
constexpr std::uint32_t kBandSize = 128;
constexpr std::uint32_t kBands[4] = {0, 43, 85, kBandSize};

// Un sol qui reçoit les ombres : les programmes par défaut ne les lisent pas, il prend la variante réceptrice (comme les formes de
// l'API simple).
void receivingGround(app::Application &a, float size)
{
    auto ground = a.addMesh(rd::MeshBuilder(rd::MeshLayout::kColored).addPlane({size, size}, {0.6f, 0.6f, 0.6f, 1.0f}));
    REQUIRE(ground.has_value());
    auto receiver = a.shadows()->receiverProgramWith(a.scene().shaderDefines());
    REQUIRE(receiver.has_value());
    a.mesh(*ground)->setProgram(*receiver);
    a.mesh(*ground)->setMaterialGroup(a.shadows()->receiverGroup());
    REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *ground}).isNull());
}

void topDownShadowScene(app::Application &a)
{
    receivingGround(a, 14.0f);
    REQUIRE_FALSE(a.spawn(app::LightComponent{.intensity = 1.0f, .direction = {1.0f, -1.0f, 0.0f}, .castShadows = true}).isNull());
    REQUIRE_FALSE(
        a.spawn(app::CameraComponent{.forward = {0.0f, -1.0f, 0.0f}, .up = {0.0f, 0.0f, -1.0f}}, {.position = {0.0, 7.0, 0.0}}).isNull());
}

// Débogage : OROSMO_TEST_DUMP=<dossier> écrit chaque image lue sous `name`.png.
rd::Image settledPicture(app::Application &a, const std::string &name)
{
    for (int i = 0; i < 3; ++i)
        REQUIRE(a.frame().has_value());
    auto image = a.readOutput();
    REQUIRE(image.has_value());
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        (void)rd::savePng(*image, fs::path(folder) / (name + ".png"));
    return *image;
}

} // namespace

TEST_SUITE("app/application")
{
    TEST_CASE("ResourcePool: handles with generation, a removed handle never reaches the object that reuses its slot")
    {
        app::ResourcePool<int> pool;
        CHECK(pool.empty());
        CHECK_FALSE(pool.add(nullptr).valid());
        const auto a = pool.add(std::make_unique<int>(1));
        const auto b = pool.add(std::make_unique<int>(2));
        REQUIRE(a.valid());
        REQUIRE(b.valid());
        REQUIRE(pool.get(a) != nullptr);
        REQUIRE(pool.get(b) != nullptr);
        CHECK(*pool.get(a) == 1);
        CHECK(*pool.get(b) == 2);
        CHECK(pool.size() == 2);
        CHECK(pool.remove(a));
        CHECK_FALSE(pool.remove(a));
        CHECK(pool.get(a) == nullptr);
        const auto c = pool.add(std::make_unique<int>(3)); // réutilise l'emplacement de `a`
        CHECK(c.index == a.index);
        CHECK(c.generation != a.generation);
        CHECK(pool.get(a) == nullptr);
        REQUIRE(pool.get(c) != nullptr);
        CHECK(*pool.get(c) == 3);
        CHECK(pool.get(orosmo::core::Handle<int>{}) == nullptr);
        CHECK(pool.get(orosmo::core::Handle<int>{42, 1}) == nullptr);
        int sum = 0;
        pool.forEach([&](orosmo::core::Handle<int>, int &v) { sum += v; });
        CHECK(sum == 5);
        pool.clear();
        CHECK(pool.empty());
        CHECK(pool.get(b) == nullptr);

        // Revue PR #37 : le déplacement transfère le compte ; la source redevient vide.
        const auto d = pool.add(std::make_unique<int>(4));
        app::ResourcePool<int> moved(std::move(pool));
        CHECK(moved.size() == 1);
        REQUIRE(moved.get(d) != nullptr);
        CHECK(*moved.get(d) == 4);
        CHECK(pool.size() == 0); // NOLINT(bugprone-use-after-move) : état documenté après déplacement
        CHECK(pool.get(d) == nullptr);
        (void)pool.add(std::make_unique<int>(5));
        CHECK(pool.size() == 1);
        app::ResourcePool<int> assigned;
        assigned = std::move(moved);
        CHECK(assigned.size() == 1);
        CHECK(moved.size() == 0); // NOLINT(bugprone-use-after-move)
    }

    TEST_CASE("parseArguments: API, strict backend, headless, size, frames, capture (made absolute), help, errors")
    {
        app::ApplicationSettings s;
        const char *args[] = {"game", "--api",     "opengl", "--strict-backend", "--headless", "--size", "320x200", "--frames",
                              "5",    "--capture", "out",    "--capture-frames", "2"};
        auto parsed = app::parseArguments(s, static_cast<int>(std::size(args)), args);
        REQUIRE(parsed.has_value());
        CHECK(*parsed);
        CHECK((s.backend == rhi::Backend::kOpenGL));
        CHECK_FALSE(s.backendFallback);
        CHECK(s.headless);
        CHECK(s.width == 320);
        CHECK(s.height == 200);
        CHECK(s.frames == 5);
        CHECK(s.captureFrames == 2);
        CHECK(s.captureDirectory.is_absolute());
        CHECK(s.captureDirectory.filename() == "out");

        app::ApplicationSettings d;
        const char *help[] = {"game", "--help", "--unknown"};
        auto h = app::parseArguments(d, 3, help);
        REQUIRE(h.has_value());
        CHECK_FALSE(*h);
        CHECK((d.backend == rhi::Backend::kVulkan)); // défaut : Vulkan avec repli
        CHECK(d.backendFallback);

        const auto refused = [](std::vector<const char *> argv, std::string_view what)
        {
            app::ApplicationSettings x;
            auto r = app::parseArguments(x, static_cast<int>(argv.size()), argv.data());
            REQUIRE_FALSE(r.has_value());
            CHECK((r.error().code == ErrorCode::kInvalidArgument));
            CHECK(r.error().message.find(what) != std::string::npos);
        };
        refused({"g", "--bogus"}, "--bogus");
        refused({"g", "--api"}, "--api");
        refused({"g", "--api", "dx12"}, "dx12");
        refused({"g", "--size", "12"}, "--size");
        refused({"g", "--size", "0x10"}, "--size");
        refused({"g", "--frames", "0"}, "--frames");
        refused({"g", "--capture-frames", "x"}, "--capture-frames");
        CHECK(app::usage("game").find("--headless") != std::string::npos);

        // M10 L7 : --bake-lighting (cuit la première scène, écrit son fichier, s'arrête) ; absent : faux.
        app::ApplicationSettings b;
        const char *bake[] = {"game", "--bake-lighting", "--headless"};
        auto baked = app::parseArguments(b, 3, bake);
        REQUIRE(baked.has_value());
        CHECK(*baked);
        CHECK(b.bakeLighting);
        CHECK(b.headless);
        CHECK_FALSE(s.bakeLighting);
        CHECK(app::usage("game").find("--bake-lighting") != std::string::npos);

        // M10 L7b : --bake-quality low|medium|high (défaut medium : les réglages par défaut de GiBakeSettings).
        CHECK((s.bakeQuality == app::BakeQuality::kMedium));
        const char *quality[] = {"game", "--bake-quality", "high", "--bake-lighting"};
        app::ApplicationSettings q;
        REQUIRE(app::parseArguments(q, 4, quality).has_value());
        CHECK((q.bakeQuality == app::BakeQuality::kHigh));
        CHECK(q.bakeLighting);
        refused({"g", "--bake-quality"}, "--bake-quality");
        refused({"g", "--bake-quality", "ultra"}, "ultra");
        const orosmo::renderer::GiBakeSettings low = app::bakeSettings(app::BakeQuality::kLow);
        const orosmo::renderer::GiBakeSettings medium = app::bakeSettings(app::BakeQuality::kMedium);
        const orosmo::renderer::GiBakeSettings high = app::bakeSettings(app::BakeQuality::kHigh);
        const orosmo::renderer::GiBakeSettings defaults{};
        CHECK((medium.bounces == defaults.bounces && medium.captureResolution == defaults.captureResolution));
        CHECK((low.bounces == 2u && low.captureResolution == 16u));
        CHECK((high.bounces == 8u && high.captureResolution == 64u));
        CHECK(app::usage("game").find("--bake-quality") != std::string::npos);

        // M10 bis L14 : --lightmapper cpu|gpu|auto (absent : vide, le réglage du programme garde la main ; défaut kCpu).
        CHECK_FALSE(s.lightmapper.has_value());
        const char *lightmappers[][3] = {
            {"game", "--lightmapper", "cpu"}, {"game", "--lightmapper", "gpu"}, {"game", "--lightmapper", "auto"}};
        const orosmo::renderer::Lightmapper expected[] = {orosmo::renderer::Lightmapper::kCpu, orosmo::renderer::Lightmapper::kGpu,
                                                          orosmo::renderer::Lightmapper::kAuto};
        for (std::size_t i = 0; i < 3; ++i)
        {
            app::ApplicationSettings l;
            REQUIRE(app::parseArguments(l, 3, lightmappers[i]).has_value());
            REQUIRE(l.lightmapper.has_value());
            CHECK((*l.lightmapper == expected[i]));
        }
        refused({"g", "--lightmapper"}, "--lightmapper");
        refused({"g", "--lightmapper", "cuda"}, "cuda");
        CHECK(app::usage("game").find("--lightmapper") != std::string::npos);
    }

    TEST_CASE("Render components: engine-defined data, registered by name, saved and restored with the simulation state")
    {
        static_assert(std::is_trivially_copyable_v<app::MeshRenderer> && std::is_trivially_copyable_v<app::LightComponent> &&
                      std::is_trivially_copyable_v<app::CameraComponent> && std::is_trivially_copyable_v<app::AnimatedModelComponent>);
        orosmo::sim::Simulation sim;
        auto types = app::registerRenderComponents(sim.world());
        REQUIRE(types.has_value());
        auto again = app::registerRenderComponents(sim.world()); // même disposition : mêmes identifiants
        REQUIRE(again.has_value());
        CHECK(again->mesh.id == types->mesh.id);
        CHECK(again->animatedModel.id == types->animatedModel.id);
        CHECK(sim.world().componentType<app::CameraComponent>(app::kCameraComponentName).has_value());
        CHECK(sim.world().componentType<app::LightComponent>(app::kLightComponentName).has_value());

        scn::World &w = sim.world();
        const scn::Entity e = w.create();
        REQUIRE(w.setTransform(e, {.position = {1.0, 2.0, 3.0}}).has_value());
        REQUIRE(w.add(e, types->mesh, {.mesh = {3, 7}, .mode = app::DrawMode::kInstanced}) != nullptr);
        REQUIRE(w.add(e, types->light, {.type = rd::LightType::kSpot, .intensity = 2.5f}) != nullptr);
        REQUIRE(w.add(e, types->camera, {.fovDegrees = 45.0f}) != nullptr);
        REQUIRE(w.add(e, types->animatedModel, {.mode = app::DrawMode::kCrowd, .clip = 1, .time = 0.5f}) != nullptr);

        const auto state = sim.saveState();
        orosmo::sim::Simulation copy;
        auto copyTypes = app::registerRenderComponents(copy.world());
        REQUIRE(copyTypes.has_value());
        auto loaded = copy.loadState(state);
        INFO((loaded ? std::string() : loaded.error().message));
        REQUIRE(loaded.has_value());
        CHECK(copy.fingerprint() == sim.fingerprint());
        const auto *mesh = copy.world().get(e, copyTypes->mesh);
        REQUIRE(mesh != nullptr);
        CHECK((mesh->mesh == orosmo::core::Handle<rd::Mesh>{3, 7}));
        CHECK((mesh->mode == app::DrawMode::kInstanced));
        const auto *light = copy.world().get(e, copyTypes->light);
        const auto *camera = copy.world().get(e, copyTypes->camera);
        const auto *animated = copy.world().get(e, copyTypes->animatedModel);
        REQUIRE(light != nullptr);
        REQUIRE(camera != nullptr);
        REQUIRE(animated != nullptr);
        CHECK((light->type == rd::LightType::kSpot));
        CHECK(camera->fovDegrees == doctest::Approx(45.0f));
        CHECK(animated->clip == 1);
    }
}

TEST_SUITE("app/application-gpu")
{
    TEST_CASE("G1295 followSceneDefines: a tracked mesh follows the scene defines (global illumination off and on again); a program set "
              "by hand after the inscription survives them (review of PR #170)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto gi = a.enableGlobalIllumination();
            if (!gi)
            {
                MESSAGE("Skipped on ", tests::backendName(backend), ": ", gi.error().message);
                continue;
            }
            const auto receiver = [&a]
            {
                auto made = a.shadows()->receiverProgramWith(a.scene().shaderDefines());
                REQUIRE(made.has_value());
                return *made;
            };
            const auto tracked = [&]
            {
                auto mesh = a.addMesh(rd::MeshBuilder(rd::MeshLayout::kColored).addBox({0.5f, 0.5f, 0.5f}, {0.8f, 0.2f, 0.2f, 1.0f}));
                REQUIRE(mesh.has_value());
                a.mesh(*mesh)->setProgram(receiver());
                a.mesh(*mesh)->setMaterialGroup(a.shadows()->receiverGroup());
                REQUIRE(a.followSceneDefines(*mesh).has_value());
                REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *mesh}).isNull());
                return *mesh;
            };
            const auto follows = tracked();
            const auto byHand = tracked();
            REQUIRE(a.frame().has_value());
            const std::shared_ptr<rd::ShaderProgram> withGi = receiver();
            CHECK(a.mesh(follows)->program() == withGi);

            // Posé à la main après l'inscription : une variante sans éclairage global, valable dans les deux états.
            auto own = a.shadows()->receiverProgramWith({{"OROSMO_G1295_BY_HAND", "1"}});
            REQUIRE(own.has_value());
            a.mesh(byHand)->setProgram(*own);

            (*gi)->setEnabled(false); // les définitions changent : OROSMO_GI retirée
            REQUIRE(a.frame().has_value());
            const std::shared_ptr<rd::ShaderProgram> withoutGi = receiver();
            CHECK(withoutGi != withGi);
            CHECK(a.mesh(follows)->program() == withoutGi);
            CHECK(a.mesh(byHand)->program() == *own);

            (*gi)->setEnabled(true);
            REQUIRE(a.frame().has_value());
            CHECK(a.mesh(follows)->program() == withGi);
            CHECK(a.mesh(byHand)->program() == *own);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("G1295 followSceneDefines: a program set by hand that is the variant of the next scene defines is not adopted, it "
              "survives the following changes (review of PR #170)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto gi = a.enableGlobalIllumination();
            if (!gi)
            {
                MESSAGE("Skipped on ", tests::backendName(backend), ": ", gi.error().message);
                continue;
            }
            const auto receiver = [&a]
            {
                auto made = a.shadows()->receiverProgramWith(a.scene().shaderDefines());
                REQUIRE(made.has_value());
                return *made;
            };
            auto mesh = a.addMesh(rd::MeshBuilder(rd::MeshLayout::kColored).addBox({0.5f, 0.5f, 0.5f}, {0.8f, 0.2f, 0.2f, 1.0f}));
            REQUIRE(mesh.has_value());
            const std::shared_ptr<rd::ShaderProgram> withGi = receiver();
            a.mesh(*mesh)->setProgram(withGi);
            a.mesh(*mesh)->setMaterialGroup(a.shadows()->receiverGroup());
            REQUIRE(a.followSceneDefines(*mesh).has_value());
            REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *mesh}).isNull());
            REQUIRE(a.frame().has_value());

            // La variante sans éclairage global (gardée par le plugin : le même objet sera rendu pour ces définitions).
            (*gi)->setEnabled(false);
            const std::shared_ptr<rd::ShaderProgram> withoutGi = receiver();
            (*gi)->setEnabled(true);
            REQUIRE(withoutGi != withGi);

            // Posée à la main, éclairage global allumé (valable dans les deux états : elle ne lit pas les liaisons 8 à 10).
            a.mesh(*mesh)->setProgram(withoutGi);
            REQUIRE(a.frame().has_value());
            CHECK(a.mesh(*mesh)->program() == withoutGi);

            // Éteint : la variante voulue est celle posée à la main ; elle n'est pas adoptée pour autant...
            (*gi)->setEnabled(false);
            REQUIRE(a.frame().has_value());
            CHECK(a.mesh(*mesh)->program() == withoutGi);
            // ... donc rallumé, elle reste (avant la correction : remplacée par la variante avec éclairage global).
            (*gi)->setEnabled(true);
            REQUIRE(a.frame().has_value());
            CHECK(a.mesh(*mesh)->program() == withoutGi);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10bis-L15 Application perf report: a report written during the loop is written again at the stop with the later frames")
    {
        // Revue de la PR #153 : un `writePerfReport` pendant la boucle n'empêche plus l'écriture des images suivantes à l'arrêt.
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            tests::TempDir dir("l15_app_perf");
            auto settings = headlessSettings(backend);
            settings.frames = 6;
            settings.perfReport = dir.path / "perf.json";
            settings.perfWarmupFrames = 1;
            auto application = createApp(settings);
            const auto measured = [&]()
            {
                std::ifstream in(settings.perfReport);
                const nlohmann::json json = nlohmann::json::parse(in, nullptr, false);
                REQUIRE_FALSE(json.is_discarded());
                return json["frames"]["measured"].get<int>();
            };
            for (int i = 0; i < 3; ++i)
                REQUIRE(application->frame().has_value());
            REQUIRE(application->writePerfReport().has_value());
            CHECK(measured() == 2); // trois images, la première écartée
            CHECK(application->run());
            CHECK(measured() == 5); // six images au total : réécrit à l'arrêt
        }
    }

    TEST_CASE("a callback keeps its own state from picture to picture and may replace itself while running")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            auto settings = headlessSettings(backend);
            settings.frames = 100;
            auto application = createApp(settings);
            std::vector<int> seen;
            application->onUpdate([&seen, count = 0](app::Application &, const app::FrameTime &) mutable { seen.push_back(++count); });
            for (int i = 0; i < 3; ++i)
                REQUIRE(application->frame().has_value());
            CHECK(seen == std::vector<int>{1, 2, 3});
            int replaced = 0;
            application->onUpdate(
                [&replaced](app::Application &a, const app::FrameTime &)
                {
                    a.onUpdate([&replaced](app::Application &, const app::FrameTime &) { replaced += 10; });
                    ++replaced;
                });
            for (int i = 0; i < 2; ++i)
                REQUIRE(application->frame().has_value());
            CHECK(replaced == 11);
        }
    }

    TEST_CASE("Application without a window renders the same image as the same scene built by hand")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto application = createApp(headlessSettings(backend));
            app::Application &a = *application;
            CHECK_FALSE(a.fellBack());
            CHECK((a.backend() == backend));
            CHECK(a.window() == nullptr);
            CHECK_FALSE(a.hasUi());

            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            const scn::Transform cubeAt{.position = {0.3, 0.0, 0.0}, .rotation = glm::dquat(glm::dvec3(0.3, 0.7, 0.0))};
            REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *cube}, cubeAt).isNull());
            REQUIRE_FALSE(a.spawn(app::LightComponent{.type = rd::LightType::kAmbient, .color = {1, 1, 1}, .intensity = 0.3f}).isNull());
            REQUIRE_FALSE(
                a.spawn(app::LightComponent{.color = {1.0f, 0.95f, 0.9f}, .intensity = 0.9f, .direction = {-0.6f, -0.8f, -0.5f}}).isNull());
            REQUIRE_FALSE(a.spawn(app::CameraComponent{.fovDegrees = 50.0f, .forward = {0.0f, -0.3f, -1.0f}}, {.position = {0.0, 1.2, 3.5}})
                              .isNull());
            REQUIRE(a.run());
            CHECK(a.frameIndex() == 1);
            CHECK(a.outputSize().width == static_cast<std::uint32_t>(kSize));
            const auto &stats = a.sceneSystem().stats();
            CHECK(stats.meshDraws == 1);
            CHECK(stats.lights == 1);
            auto fromApp = a.readOutput();
            REQUIRE(fromApp.has_value());

            // La même scène avec l'API bas niveau, sur le même périphérique.
            rhi::Device &device = a.device();
            auto renderer = rd::SceneRenderer::create(a.renderContext());
            REQUIRE(renderer.has_value());
            auto lights = rd::LightManager::create(device);
            REQUIRE(lights.has_value());
            lights->setAmbientLight({1, 1, 1}, 0.3f);
            lights->addLight(rd::directionalLight(
                {.direction = glm::normalize(glm::vec3(-0.6f, -0.8f, -0.5f)), .color = {1.0f, 0.95f, 0.9f}, .intensity = 0.9f}));
            REQUIRE(lights->upload().has_value());
            (*renderer)->setLights(&*lights);
            auto mesh = coloredCube().create(device);
            REQUIRE(mesh.has_value());
            mesh->setModelMatrix(glm::translate(glm::mat4(1.0f), glm::vec3(0.3f, 0.0f, 0.0f)) *
                                 glm::mat4_cast(glm::quat(glm::dquat(glm::dvec3(0.3, 0.7, 0.0)))));
            rd::Camera camera;
            camera.setPosition({0.0f, 1.2f, 3.5f});
            camera.setForward({0.0f, -0.3f, -1.0f});
            camera.setFovDegrees(50.0f);
            camera.setNearPlane(0.1f);
            camera.setFarPlane(1000.0f);
            camera.setAspect(kSize, kSize);
            auto target = rd::RenderTarget::create(device, {.size = {kSize, kSize}, .depth = false, .debugName = "hand"});
            REQUIRE(target.has_value());
            (*renderer)->setOutputResolution(kSize, kSize);
            auto encoder = device.createCommandEncoder();
            REQUIRE((*renderer)->beginFrame(*encoder, {.clearColor = a.settings().clearColor}).has_value());
            REQUIRE((*renderer)->setCamera(camera).has_value());
            REQUIRE((*renderer)->drawMesh(*mesh).has_value());
            REQUIRE((*renderer)->endFrame({target->color(0), rhi::Format::kRGBA8Unorm, {kSize, kSize}}).has_value());
            REQUIRE(device.submit(std::move(encoder)).has_value());
            auto byHand = rd::readImage(device, target->color(0));
            REQUIRE(byHand.has_value());

            CHECK(differingPixels(*fromApp, *byHand, 1) == 0);
            // Le cube est bien dessiné (pas deux images vides).
            rd::Image background = *byHand;
            for (std::size_t i = 0; i < background.rgba.size(); i += 4)
            {
                background.rgba[i] = static_cast<std::uint8_t>(std::lround(a.settings().clearColor[0] * 255.0f));
                background.rgba[i + 1] = static_cast<std::uint8_t>(std::lround(a.settings().clearColor[1] * 255.0f));
                background.rgba[i + 2] = static_cast<std::uint8_t>(std::lround(a.settings().clearColor[2] * 255.0f));
                background.rgba[i + 3] = 255;
            }
            CHECK(litPixels(*fromApp, background) > 200);
            CHECK(device.validationErrorCount() == 0);
        }
    }

    TEST_CASE("Backend fallback: Vulkan that cannot start falls back to OpenGL; refused without fallback or from OpenGL")
    {
        const auto available = tests::backendsToRun();
        if (std::find(available.begin(), available.end(), rhi::Backend::kOpenGL) == available.end())
            return;
        auto settings = headlessSettings(rhi::Backend::kVulkan);
        int attempts = 0;
        settings.createDevice = [&attempts](const rhi::DeviceDesc &desc) -> orosmo::core::Result<std::unique_ptr<rhi::Device>>
        {
            ++attempts;
            if (desc.backend == rhi::Backend::kVulkan)
                return orosmo::core::makeError(ErrorCode::kUnsupported, "test: no Vulkan");
            return rhi::createDevice(desc);
        };
        settings.backendFallback = true;
        {
            auto application = createApp(settings);
            CHECK(application->fellBack());
            CHECK((application->backend() == rhi::Backend::kOpenGL));
            CHECK(attempts == 2);
            CHECK(application->run());
        }

        settings.backendFallback = false; // --strict-backend
        attempts = 0;
        auto strict = app::Application::create(settings);
        REQUIRE_FALSE(strict.has_value());
        CHECK((strict.error().code == ErrorCode::kUnsupported));
        CHECK(strict.error().message.find("test: no Vulkan") != std::string::npos);
        CHECK(attempts == 1);

        auto gl = settings;
        gl.backend = rhi::Backend::kOpenGL;
        gl.backendFallback = true;
        gl.createDevice = [&attempts](const rhi::DeviceDesc &) -> orosmo::core::Result<std::unique_ptr<rhi::Device>>
        {
            ++attempts;
            return orosmo::core::makeError(ErrorCode::kUnsupported, "test: no OpenGL");
        };
        attempts = 0;
        auto noGl = app::Application::create(gl);
        REQUIRE_FALSE(noGl.has_value());
        CHECK(attempts == 1); // pas de repli depuis OpenGL
    }

    TEST_CASE("Callbacks: update, then UI, then render, each frame; the game module runs on the fixed step")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.ui = true; // police et thème du dépôt
            settings.frames = 3;
            settings.game = app::GameSource::fromApi(&kCounterGame);
            settings.game->required = true;
            auto application = createApp(settings);
            app::Application &a = *application;
            REQUIRE(a.hasUi());
            REQUIRE(a.game() != nullptr);
            CHECK(a.game()->systems() == std::vector<std::string>{"count"});
            CHECK(a.ui().actions().contains("ping"));

            std::vector<std::string> calls;
            std::vector<app::FrameTime> times;
            a.onUpdate(
                [&](app::Application &, const app::FrameTime &t)
                {
                    calls.push_back("update");
                    times.push_back(t);
                });
            a.onUi(
                [&](app::Application &self, const app::FrameTime &)
                {
                    calls.push_back("ui");
                    CHECK(&self == &a);
                });
            a.onRender(
                [&](app::Application &, app::RenderFrame &frame) -> orosmo::core::Result<>
                {
                    calls.push_back("render");
                    CHECK(frame.size.width == static_cast<std::uint32_t>(kSize));
                    return {};
                });
            REQUIRE(a.run());
            CHECK(calls == std::vector<std::string>{"update", "ui", "render", "update", "ui", "render", "update", "ui", "render"});
            REQUIRE(times.size() == 3);
            const double step = a.simulation().stepSeconds();
            for (std::size_t i = 0; i < times.size(); ++i)
            {
                CHECK(times[i].frame == i);
                CHECK(times[i].dt == doctest::Approx(step)); // sans fenêtre : un pas fixe par image
                CHECK(times[i].fixedStep == doctest::Approx(step));
                CHECK(times[i].steps == 1);
                CHECK(times[i].simulationStep == i + 1);
            }
            auto counter = a.world().componentType<Counter>("Counter");
            REQUIRE(counter.has_value());
            std::uint32_t steps = 0;
            a.world().view(*counter).each([&](scn::Entity, Counter &c) { steps = c.steps; });
            CHECK(steps == 3);

            // Pause : les rappels continuent, la simulation n'avance plus.
            a.pauseSimulation(true);
            auto more = a.frame();
            REQUIRE(more.has_value());
            CHECK(times.back().steps == 0);
            CHECK(a.simulation().stepIndex() == 3);

            // Un rendu qui échoue arrête la boucle avec une erreur.
            a.onRender([](app::Application &, app::RenderFrame &) -> orosmo::core::Result<>
                       { return orosmo::core::makeError(ErrorCode::kInvalidArgument, "test render failure"); });
            auto failed = a.frame();
            REQUIRE_FALSE(failed.has_value());
            CHECK(failed.error().message.find("test render failure") != std::string::npos);
            // Revue PR #37 : l'image ouverte par l'échec est fermée ; un rappel valide fait de nouveau des images.
            a.onRender([](app::Application &, app::RenderFrame &) -> orosmo::core::Result<> { return {}; });
            auto again = a.frame();
            INFO((again ? std::string() : again.error().message));
            CHECK(again.has_value());
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("M10bis-L20 readers of two settings (A156 point 2): simulationPaused follows pauseSimulation, emissiveLightBudget follows "
              "setEmissiveLightBudget")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            // Pause de la simulation : lue telle que réglée ; en pause, une image ne fait aucun pas fixe.
            CHECK_FALSE(a.simulationPaused());
            a.pauseSimulation(true);
            CHECK(a.simulationPaused());
            const auto steps = a.simulation().stepIndex();
            REQUIRE(a.frame().has_value());
            CHECK(a.simulation().stepIndex() == steps);
            a.pauseSimulation(false);
            CHECK_FALSE(a.simulationPaused());
            REQUIRE(a.frame().has_value());
            CHECK(a.simulation().stepIndex() > steps);
            // Budget des lumières des objets lumineux (M10 L5) : 32 par défaut, puis ce qui est réglé (0 compris : aucune lumière).
            CHECK(a.sceneSystem().emissiveLightBudget() == orosmo::renderer::kDefaultGlowLightBudget);
            a.sceneSystem().setEmissiveLightBudget(3);
            CHECK(a.sceneSystem().emissiveLightBudget() == 3u);
            a.sceneSystem().setEmissiveLightBudget(0);
            CHECK(a.sceneSystem().emissiveLightBudget() == 0u);
            a.sceneSystem().setEmissiveLightBudget(orosmo::renderer::kDefaultGlowLightBudget);
            CHECK(a.sceneSystem().emissiveLightBudget() == orosmo::renderer::kDefaultGlowLightBudget);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("Time (A75.9): the frame delta is the clock's, bounded by maxFrameDelta; the simulation keeps its fixed step")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            orosmo::core::ManualClock clock;
            auto settings = headlessSettings(backend);
            settings.clock = &clock;
            settings.maxFrameDelta = std::chrono::milliseconds(250);
            settings.frames = 0;
            auto application = createApp(settings);
            std::vector<app::FrameTime> times;
            application->onUpdate([&](app::Application &, const app::FrameTime &t) { times.push_back(t); });
            REQUIRE(application->frame().has_value()); // premier tick : 0
            clock.advance(std::chrono::milliseconds(40));
            REQUIRE(application->frame().has_value());
            clock.advance(std::chrono::seconds(1));
            REQUIRE(application->frame().has_value());
            REQUIRE(times.size() == 3);
            CHECK(times[0].dt == doctest::Approx(0.0));
            CHECK(times[0].steps == 0);
            CHECK(times[1].dt == doctest::Approx(0.040));
            CHECK(times[1].steps == 2);                   // 40 ms / 16,67 ms
            CHECK(times[2].dt == doctest::Approx(0.250)); // borné
            CHECK(times[2].steps == application->simulation().settings().maxStepsPerFrame);
            CHECK(times[2].alpha >= 0.0);
            CHECK(times[2].alpha < 1.0);
        }
    }

    TEST_CASE("Draw modes (A73 point 3): single, instanced and crowd are properties of the components; stale handles are skipped")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto cube = a.addMesh(coloredCube());
            auto other = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            REQUIRE(other.has_value());
            REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {-0.5f, -1.0f, -0.3f}}).isNull());
            std::vector<scn::Entity> cubes;
            for (int i = 0; i < 3; ++i)
            {
                cubes.push_back(
                    a.spawn(app::MeshRenderer{.mesh = *cube, .mode = app::DrawMode::kSingle}, {.position = {-1.5 + 1.5 * i, 0.0, 0.0}}));
                REQUIRE_FALSE(cubes.back().isNull());
            }
            a.camera().setPosition({0.0f, 0.5f, 5.0f});
            a.camera().lookAt({0.0f, 0.0f, 0.0f});

            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().meshDraws == 3);
            CHECK(a.sceneSystem().stats().instancedBatches == 0);
            auto single = a.readOutput();
            REQUIRE(single.has_value());

            for (const scn::Entity e : cubes)
            {
                auto *renderer = a.world().get(e, a.components().mesh);
                REQUIRE(renderer != nullptr);
                renderer->mode = app::DrawMode::kInstanced;
            }
            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().meshDraws == 0);
            CHECK(a.sceneSystem().stats().instancedBatches == 1);
            CHECK(a.sceneSystem().stats().instances == 3);
            auto instanced = a.readOutput();
            REQUIRE(instanced.has_value());
            CHECK(differingPixels(*single, *instanced, 2) == 0); // même image, un seul dessin

            // Poignée périmée : ignorée et comptée ; entité invisible : ni dessinée ni comptée.
            REQUIRE(a.resources().meshes.remove(*other));
            REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *other}).isNull());
            REQUIRE(a.world().get(cubes[0], a.components().mesh) != nullptr);
            a.world().get(cubes[0], a.components().mesh)->visible = false;
            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().skipped == 1);
            CHECK(a.sceneSystem().stats().instances == 2);

            // Modèle animé : seul (lecteur du modèle) et foule (clip et temps par entité).
            auto arm = a.addAnimatedModel(makeArm());
            INFO((arm ? std::string() : arm.error().message));
            REQUIRE(arm.has_value());
            REQUIRE(a.animatedModel(*arm)->play("bend").has_value());
            REQUIRE_FALSE(a.spawn(app::AnimatedModelComponent{.model = *arm}, {.position = {0.0, -1.0, 0.0}}).isNull());
            for (std::uint32_t i = 0; i < 2; ++i)
                REQUIRE_FALSE(a.spawn(app::AnimatedModelComponent{.model = *arm, .mode = app::DrawMode::kCrowd, .clip = i, .time = 0.25f},
                                      {.position = {-1.0 + 2.0 * i, -1.0, -1.0}})
                                  .isNull());
            REQUIRE_FALSE(
                a.spawn(app::AnimatedModelComponent{.model = *arm, .mode = app::DrawMode::kCrowd, .clip = 9}).isNull()); // clip absent
            const float before = a.animatedModel(*arm)->currentTime();
            REQUIRE(a.frame().has_value());
            CHECK(a.animatedModel(*arm)->currentTime() > before); // lecteur avancé une fois par image
            const auto &stats = a.sceneSystem().stats();
            CHECK(stats.animatedDraws == 1);
            if (orosmo::anim::CrowdRenderer::supportedBy(a.device().capabilities()))
            {
                CHECK(stats.crowds == 1);
                CHECK(stats.crowdAgents == 2);
                CHECK(stats.skipped == 2); // maillage retiré + clip absent
            }
            else
            {
                CHECK(stats.crowds == 0);
                CHECK(stats.skipped == 4);
            }
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("Instanced draws (revue PR #37): a value copied from the mesh that changes is followed by the instance material")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {-0.5f, -1.0f, -0.3f}}).isNull());
            std::vector<scn::Entity> cubes;
            for (int i = 0; i < 2; ++i)
            {
                cubes.push_back(
                    a.spawn(app::MeshRenderer{.mesh = *cube, .mode = app::DrawMode::kInstanced}, {.position = {-0.8 + 1.6 * i, 0.0, 0.0}}));
                REQUIRE_FALSE(cubes.back().isNull());
            }
            a.camera().setPosition({0.0f, 0.5f, 5.0f});
            a.camera().lookAt({0.0f, 0.0f, 0.0f});
            REQUIRE(a.frame().has_value()); // entrée d'instanciation créée (faces : kNone)
            CHECK(a.sceneSystem().stats().instancedBatches == 1);
            auto before = a.readOutput();
            REQUIRE(before.has_value());

            // Faces avant éliminées après le premier dessin instancié : le lot suit le maillage, comme un dessin seul.
            rd::Mesh *mesh = a.resources().meshes.get(*cube);
            REQUIRE(mesh != nullptr);
            mesh->setCullMode(rhi::CullMode::kFront);
            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().instancedBatches == 1);
            auto instanced = a.readOutput();
            REQUIRE(instanced.has_value());
            for (const scn::Entity e : cubes)
            {
                auto *renderer = a.world().get(e, a.components().mesh);
                REQUIRE(renderer != nullptr);
                renderer->mode = app::DrawMode::kSingle;
            }
            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().meshDraws == 2);
            auto single = a.readOutput();
            REQUIRE(single.has_value());
            CHECK(differingPixels(*before, *single, 8) > 0); // le changement se voit
            CHECK(differingPixels(*single, *instanced, 2) == 0);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("Shadows and HDR options: casters registered by the components, lights read by the shadow plugin")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.hdr = true;
            settings.frames = 2;
            auto application = createApp(settings);
            app::Application &a = *application;
            REQUIRE(a.shadows() != nullptr);
            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            auto ground = a.addMesh(rd::MeshBuilder(rd::MeshLayout::kColored).addPlane({8.0f, 8.0f}, {0.6f, 0.6f, 0.6f, 1.0f}));
            REQUIRE(ground.has_value());
            REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *cube, .castShadows = true}, {.position = {0.0, 0.8, 0.0}}).isNull());
            REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *ground}).isNull());
            REQUIRE_FALSE(
                a.spawn(app::LightComponent{.intensity = 2.0f, .direction = {-0.4f, -1.0f, -0.2f}, .castShadows = true}).isNull());
            REQUIRE(a.run());
            CHECK(a.sceneSystem().stats().shadowCasters == 1);
            CHECK(a.lights().lights().size() == 1);
            CHECK((a.lights().lights()[0].shadowMode == rd::ShadowMode::kDynamic));

            // Maillage retiré : son caster est oublié à l'image suivante.
            REQUIRE(a.resources().meshes.remove(*cube));
            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().shadowCasters == 0);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("Destruction: callbacks (and the device resources they capture) are released before the game and the device")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            gAliveCaptures = 0;
            gAliveCapturesAtGameShutdown = -1;
            {
                auto settings = headlessSettings(backend);
                settings.game = app::GameSource::fromApi(&kLifetimeGame);
                settings.game->required = true;
                auto application = createApp(settings);
                app::Application &a = *application;
                a.onUpdate([mesh = capturedMesh(a)](app::Application &, const app::FrameTime &) {});
                a.onUi([mesh = capturedMesh(a)](app::Application &, const app::FrameTime &) {});
                a.onRender([mesh = capturedMesh(a)](app::Application &, app::RenderFrame &) -> orosmo::core::Result<> { return {}; });
                REQUIRE(a.run());
                CHECK(gAliveCaptures == 3);
            }
            CHECK(gAliveCaptures == 0);
            CHECK(gAliveCapturesAtGameShutdown == 0);
        }
    }

    TEST_CASE("beginFrame: only kBusy skips the frame; any other error is propagated and stops run")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            tests::CountingDevice *spy = nullptr;
            auto application = createSpied(backend, 1, spy);
            app::Application &a = *application;

            spy->beginFrameError = ErrorCode::kBusy;
            auto skipped = a.frame();
            REQUIRE(skipped.has_value());
            CHECK(*skipped);
            CHECK(a.frameIndex() == 0);

            spy->beginFrameError = ErrorCode::kDeviceLost;
            auto lost = a.frame();
            REQUIRE_FALSE(lost.has_value());
            CHECK((lost.error().code == ErrorCode::kDeviceLost));
            CHECK_FALSE(a.run());
        }
    }

    TEST_CASE("present: an error is propagated (also on the last frame); kBusy is not an error")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            tests::CountingDevice *spy = nullptr;
            auto application = createSpied(backend, 0, spy);
            app::Application &a = *application;

            spy->presentError = ErrorCode::kBusy;
            auto busy = a.frame();
            REQUIRE(busy.has_value());
            CHECK(*busy);
            CHECK(a.frameIndex() == 1);

            spy->presentError = ErrorCode::kDeviceLost;
            auto lost = a.frame();
            REQUIRE_FALSE(lost.has_value());
            CHECK((lost.error().code == ErrorCode::kDeviceLost));

            tests::CountingDevice *lastSpy = nullptr;
            auto last = createSpied(backend, 1, lastSpy);
            lastSpy->presentError = ErrorCode::kDeviceLost;
            CHECK_FALSE(last->run());
        }
    }

    TEST_CASE("Capture without a window: the implicit frame limit does not cut it; an explicit limit that does is a failure")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            tests::TempDir dir("orosmo_app_capture_limit");
            auto settings = headlessSettings(backend);
            settings.frames = 0;
            settings.captureDirectory = dir.path / "late";
            settings.captureFrames = app::ApplicationSettings::kDefaultHeadlessFrames + 2;
            {
                auto application = createApp(settings);
                REQUIRE(application->run());
                CHECK(application->frameIndex() == settings.captureFrames);
                CHECK(fs::exists(dir.path / "late" / "scene.png"));
                CHECK(fs::exists(dir.path / "late" / "ui.png"));
            }

            settings.captureDirectory = dir.path / "never";
            settings.frames = 2;
            auto application = createApp(settings);
            CHECK_FALSE(application->run());
            CHECK(application->frameIndex() == 2);
            CHECK_FALSE(fs::exists(dir.path / "never" / "scene.png"));
        }
    }

    TEST_CASE("Shadow casters: removed when the entity is destroyed, hidden, stops casting or leaves kSingle")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {-0.4f, -1.0f, -0.2f}, .castShadows = true}).isNull());
            const scn::Entity e = a.spawn(app::MeshRenderer{.mesh = *cube, .castShadows = true});
            REQUIRE_FALSE(e.isNull());
            const auto casters = [&a]
            {
                REQUIRE(a.frame().has_value());
                return a.sceneSystem().stats().shadowCasters;
            };
            const auto component = [&a, e] { return a.world().get(e, a.components().mesh); };
            CHECK(casters() == 1);
            component()->castShadows = false;
            CHECK(casters() == 0);
            component()->castShadows = true;
            CHECK(casters() == 1);
            component()->visible = false;
            CHECK(casters() == 0);
            component()->visible = true;
            CHECK(casters() == 1);
            REQUIRE(a.world().destroy(e));
            CHECK(casters() == 0);

            auto arm = a.addAnimatedModel(makeArm());
            REQUIRE(arm.has_value());
            const scn::Entity m = a.spawn(app::AnimatedModelComponent{.model = *arm, .castShadows = true});
            REQUIRE_FALSE(m.isNull());
            const auto model = [&a, m] { return a.world().get(m, a.components().animatedModel); };
            CHECK(casters() == 1);
            // M10 L8c : en foule, le membre projette par le caster de la foule (avant : rien, G199) ; ses casters de modèle partent.
            const bool crowds = orosmo::anim::CrowdRenderer::supportedBy(a.device().capabilities());
            model()->mode = app::DrawMode::kCrowd;
            CHECK(casters() == (crowds ? 1u : 0u));
            CHECK(a.sceneSystem().stats().crowdCasters == (crowds ? 1u : 0u));
            model()->castShadows = false;
            CHECK(casters() == 0);
            model()->castShadows = true;
            model()->mode = app::DrawMode::kSingle;
            CHECK(casters() == 1);
            REQUIRE(a.world().destroy(m));
            CHECK(casters() == 0);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    // M10 L8 (G620) : deux entités `kSingle` qui partagent un maillage gardent chacune leur réglage d'ombre (avant : un seul caster,
    // le dernier réglage l'emportait). M10 L8b (G941) : chaque entité a son caster, dédiée ou non.
    TEST_CASE("Shadow casters: entities sharing a mesh keep their own dedicated shadow setting (M10 L8)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {-0.4f, -1.0f, -0.2f}, .castShadows = true}).isNull());
            std::vector<scn::Entity> boxes;
            for (int i = 0; i < 3; ++i)
            {
                boxes.push_back(a.spawn(app::MeshRenderer{.mesh = *cube, .castShadows = true}, {.position = {-3.0 + 3.0 * i, 1.0, 0.0}}));
                REQUIRE_FALSE(boxes.back().isNull());
            }
            const auto component = [&a](scn::Entity e) { return a.world().get(e, a.components().mesh); };
            const auto frame = [&a]
            {
                REQUIRE(a.frame().has_value());
                return a.shadows()->stats();
            };
            CHECK(frame().dedicatedViews == 0);
            CHECK(a.sceneSystem().stats().shadowCasters == 3); // un par entité (M10 L8b)
            component(boxes[1])->dedicatedRadius = 1.0f;
            CHECK(frame().dedicatedViews == 1);
            CHECK(a.sceneSystem().stats().shadowCasters == 3); // le même caster, devenu dédié
            component(boxes[2])->dedicatedRadius = 1.0f;
            CHECK(frame().dedicatedViews == 2); // une par entité, pas une seule pour le maillage
            CHECK(a.sceneSystem().stats().shadowCasters == 3);
            component(boxes[0])->dedicatedRadius = 1.0f;
            CHECK(frame().dedicatedViews == 3);
            CHECK(a.sceneSystem().stats().shadowCasters == 3);
            for (const scn::Entity e : boxes)
                component(e)->dedicatedRadius = 0.0f;
            CHECK(frame().dedicatedViews == 0);
            CHECK(a.sceneSystem().stats().shadowCasters == 3);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    // M10 L8b (G941, reste de G353) : des entités `kSingle` ordinaires qui partagent un maillage projettent CHACUNE leur ombre, à
    // leur place (avant : un caster pour le maillage, posé à la dernière). Une entité retirée retire son ombre ; un changement de
    // maillage est suivi ; une entité à ombre dédiée garde la sienne. Vérifié en pixels (bandes de l'image de dessus).
    TEST_CASE("Shadow casters: entities sharing a mesh each cast their own shadow, where they are (M10 L8b, G941)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.width = kBandSize;
            settings.height = kBandSize;
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            topDownShadowScene(a);
            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            std::vector<scn::Entity> boxes;
            for (int i = 0; i < 3; ++i)
            {
                boxes.push_back(a.spawn(app::MeshRenderer{.mesh = *cube, .castShadows = true}, {.position = {-1.5, 2.0, -2.5 + 2.5 * i}}));
                REQUIRE_FALSE(boxes.back().isNull());
            }
            const auto component = [&a](scn::Entity e) { return a.world().get(e, a.components().mesh); };
            const auto casting = [&](bool on)
            {
                for (const scn::Entity e : boxes)
                    component(e)->castShadows = on;
            };
            casting(false);
            const rd::Image unshadowed = settledPicture(a, "l8b-" + std::string(tests::backendName(backend)) + "-unshadowed");
            casting(true);
            const rd::Image shadowed = settledPicture(a, "l8b-" + std::string(tests::backendName(backend)) + "-shadowed");
            CHECK(a.sceneSystem().stats().shadowCasters == 3); // un par entité
            for (int band = 0; band < 3; ++band)
            {
                CAPTURE(band);
                CHECK(darkerRows(shadowed, unshadowed, kBands[band], kBands[band + 1]) > 150);
            }

            // Entité retirée : son ombre aussi, les autres restent.
            REQUIRE(a.world().destroy(boxes[1]));
            const rd::Image removed = settledPicture(a, "l8b-" + std::string(tests::backendName(backend)) + "-removed");
            CHECK(a.sceneSystem().stats().shadowCasters == 2);
            CHECK(darkerRows(removed, unshadowed, kBands[0], kBands[1]) > 150);
            CHECK(darkerRows(removed, unshadowed, kBands[1], kBands[2]) < 10);
            CHECK(darkerRows(removed, unshadowed, kBands[2], kBands[3]) > 150);

            // Autre maillage (une plaque plus large) : l'ombre de CETTE entité suit, celle de l'autre ne change pas.
            auto plate = a.addMesh(rd::MeshBuilder(rd::MeshLayout::kColored).addBox({1.2f, 0.1f, 0.6f}, {0.85f, 0.45f, 0.25f, 1.0f}));
            REQUIRE(plate.has_value());
            component(boxes[0])->mesh = *plate;
            const rd::Image changed = settledPicture(a, "l8b-" + std::string(tests::backendName(backend)) + "-changed");
            CHECK(a.sceneSystem().stats().shadowCasters == 2);
            CHECK(darkerRows(changed, removed, kBands[0], kBands[1]) + darkerRows(removed, changed, kBands[0], kBands[1]) > 50);
            CHECK(darkerRows(changed, unshadowed, kBands[2], kBands[3]) == darkerRows(removed, unshadowed, kBands[2], kBands[3]));

            // Ombre dédiée de l'une : la sienne reste à sa place, l'autre aussi.
            component(boxes[2])->dedicatedRadius = 1.1f;
            const rd::Image dedicated = settledPicture(a, "l8b-" + std::string(tests::backendName(backend)) + "-dedicated");
            CHECK(a.shadows()->stats().dedicatedViews == 1);
            CHECK(a.sceneSystem().stats().shadowCasters == 2);
            CHECK(darkerRows(dedicated, unshadowed, kBands[0], kBands[1]) > 150);
            CHECK(darkerRows(dedicated, unshadowed, kBands[2], kBands[3]) > 150);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    // M10 L8b (G941) : de même pour un modèle animé partagé par deux entités `kSingle` (même pose, deux places).
    TEST_CASE("Shadow casters: entities sharing an animated model each cast their own shadow (M10 L8b, G941)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.width = kBandSize;
            settings.height = kBandSize;
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            topDownShadowScene(a);
            auto arm = a.addAnimatedModel(makeArm());
            REQUIRE(arm.has_value());
            // Le bras est plat (plan XY) : tourné d'un quart de tour, son ombre s'étend vers +x sur 0,5 m de large.
            const orosmo::core::DQuat quarter = glm::angleAxis(glm::half_pi<double>(), orosmo::core::DVec3(0.0, 1.0, 0.0));
            std::vector<scn::Entity> arms;
            for (const double z : {-2.5, 2.5})
            {
                arms.push_back(a.spawn(app::AnimatedModelComponent{.model = *arm, .castShadows = true},
                                       {.position = {-1.5, 0.3, z}, .rotation = quarter}));
                REQUIRE_FALSE(arms.back().isNull());
            }
            const auto component = [&a](scn::Entity e) { return a.world().get(e, a.components().animatedModel); };
            for (const scn::Entity e : arms)
                component(e)->castShadows = false;
            const rd::Image unshadowed = settledPicture(a, "l8b-arm-" + std::string(tests::backendName(backend)) + "-unshadowed");
            for (const scn::Entity e : arms)
                component(e)->castShadows = true;
            const rd::Image shadowed = settledPicture(a, "l8b-arm-" + std::string(tests::backendName(backend)) + "-shadowed");
            CHECK(a.sceneSystem().stats().shadowCasters == 2); // un dessin par entité
            CHECK(darkerRows(shadowed, unshadowed, kBands[0], kBands[1]) > 40);
            CHECK(darkerRows(shadowed, unshadowed, kBands[2], kBands[3]) > 40);
            REQUIRE(a.world().destroy(arms[0]));
            const rd::Image removed = settledPicture(a, "l8b-arm-" + std::string(tests::backendName(backend)) + "-removed");
            CHECK(a.sceneSystem().stats().shadowCasters == 1);
            CHECK(darkerRows(removed, unshadowed, kBands[0], kBands[1]) < 10);
            CHECK(darkerRows(removed, unshadowed, kBands[2], kBands[3]) > 40);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    // M10 L8b : coût d'un caster par entité. 1 000 cubes qui partagent un maillage, sous un soleil ombré : durée d'une image
    // (horloge murale) et temps CPU du processus (`std::clock`, pilote compris), sans ombre, ombres en `kSingle`, ombres en
    // `kInstanced` (pour comparaison). Mesure seulement (MESSAGE) : rien n'est vérifié sur le temps.
    TEST_CASE("Shadow casters: cost of 1000 kSingle entities sharing a mesh, measured (M10 L8b, G941)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.width = 320;
            settings.height = 240;
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            receivingGround(a, 80.0f);
            REQUIRE_FALSE(a.spawn(app::LightComponent{.intensity = 2.0f, .direction = {0.5f, -1.0f, 0.3f}, .castShadows = true}).isNull());
            REQUIRE_FALSE(a.spawn(app::CameraComponent{.forward = {0.0f, -0.6f, -0.8f}}, {.position = {0.0, 20.0, 34.0}}).isNull());
            rd::MeshBuilder small(rd::MeshLayout::kColored);
            small.setName("small cube").addBox({0.3f, 0.3f, 0.3f}, {0.85f, 0.45f, 0.25f, 1.0f});
            auto cube = a.addMesh(small);
            REQUIRE(cube.has_value());
            std::vector<scn::Entity> cubes;
            for (int i = 0; i < 1000; ++i)
            {
                const double x = -30.0 + 1.5 * (i % 40);
                const double z = -18.0 + 1.5 * (i / 40);
                cubes.push_back(a.spawn(app::MeshRenderer{.mesh = *cube, .castShadows = true}, {.position = {x, 0.5, z}}));
                REQUIRE_FALSE(cubes.back().isNull());
            }
            const auto set = [&](bool cast, app::DrawMode mode)
            {
                for (const scn::Entity e : cubes)
                {
                    auto *c = a.world().get(e, a.components().mesh);
                    c->castShadows = cast;
                    c->mode = mode;
                }
            };
            const auto measure = [&](const std::string &label)
            {
                for (int i = 0; i < tests::measuredFrames(5, 2); ++i)
                    REQUIRE(a.frame().has_value());
                const int kFrames = tests::measuredFrames(20, 5);
                const auto wall0 = std::chrono::steady_clock::now();
                const std::clock_t cpu0 = std::clock();
                for (int i = 0; i < kFrames; ++i)
                    REQUIRE(a.frame().has_value());
                const std::clock_t cpu1 = std::clock();
                const auto wall1 = std::chrono::steady_clock::now();
                const double wall = std::chrono::duration<double, std::milli>(wall1 - wall0).count() / kFrames;
                const double cpu = 1000.0 * static_cast<double>(cpu1 - cpu0) / CLOCKS_PER_SEC / kFrames;
                const std::string name = std::string(tests::backendName(backend)) + " " + label + ": ";
                MESSAGE(name, wall, " ms/frame (wall), ", cpu, " ms/frame (process CPU), ", a.sceneSystem().stats().shadowCasters,
                        " casters, ", a.shadows()->stats().views, " shadow views, ", a.shadows()->stats().viewsUpdated, " updated, ",
                        a.shadows()->stats().drawCalls, " shadow draw calls, ", a.shadows()->stats().casterInstances, " caster instances");
                if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
                    if (auto image = a.readOutput())
                        (void)rd::savePng(*image, fs::path(folder) / ("l8b-cost-" + std::string(tests::backendName(backend)) + "-" +
                                                                      std::to_string(static_cast<int>(label.size())) + ".png"));
            };
            set(false, app::DrawMode::kSingle);
            measure("1000 kSingle, no shadow");
            set(true, app::DrawMode::kSingle);
            measure("1000 kSingle sharing a mesh, shadows");
            set(true, app::DrawMode::kInstanced);
            measure("1000 kInstanced, shadows");
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    // M10 L8c (G199, G940) : les membres d'une foule qui demandent une ombre la projettent par le caster de la foule (ses palettes) ;
    // une entité `kCrowd` à ombre dédiée a son image à elle, par le même caster : aucune copie du modèle (les tampons du périphérique
    // ne changent pas d'un membre dédié à deux). Un membre immobile n'est pas redessiné (G622).
    TEST_CASE("Shadow casters: a crowd member with a dedicated shadow casts it through the crowd's caster, without a copy (M10 L8c)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            if (!orosmo::anim::CrowdRenderer::supportedBy(a.device().capabilities()))
            {
                MESSAGE("crowds unsupported by this device: skipped");
                continue;
            }
            REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {-0.4f, -1.0f, -0.2f}, .castShadows = true}).isNull());
            auto arm = a.addAnimatedModel(makeArm());
            REQUIRE(arm.has_value());
            std::vector<scn::Entity> agents;
            for (std::uint32_t i = 0; i < 3; ++i)
            {
                const app::AnimatedModelComponent agent{
                    .model = *arm, .mode = app::DrawMode::kCrowd, .clip = 0, .time = 0.25f * static_cast<float>(i), .castShadows = true};
                agents.push_back(a.spawn(agent, {.position = {-2.0 + 2.0 * i, 0.0, 0.0}}));
                REQUIRE_FALSE(agents.back().isNull());
            }
            const auto component = [&a](scn::Entity e) { return a.world().get(e, a.components().animatedModel); };
            const auto frame = [&a]
            {
                REQUIRE(a.frame().has_value());
                return a.shadows()->stats();
            };
            CHECK(frame().dedicatedViews == 0);
            CHECK(a.sceneSystem().stats().shadowCasters == 3); // les trois membres, par la foule
            CHECK(a.sceneSystem().stats().crowdCasters == 3);
            CHECK(a.sceneSystem().stats().crowdAgents == 3);
            component(agents[1])->dedicatedRadius = 1.2f; // le cadre : la boîte posée du membre (le centre donné ne sert plus)
            rd::ShadowStats s = frame();
            CHECK(s.dedicatedViews == 1);
            CHECK(s.dedicatedUpdated == 1);
            const auto buffers = a.device().stats().buffers;
            CHECK(a.sceneSystem().stats().shadowCasters == 3);
            CHECK(a.sceneSystem().stats().crowdAgents == 3); // toujours dessiné dans la foule
            s = frame();
            CHECK(s.dedicatedUpdated == 0); // même temps, même pose : gardée
            component(agents[1])->time = 0.6f;
            s = frame();
            CHECK(s.dedicatedUpdated == 1); // autre pose (révision du membre)
            component(agents[2])->dedicatedRadius = 1.2f;
            s = frame();
            CHECK(s.dedicatedViews == 2);
            CHECK(a.device().stats().buffers == buffers); // aucun modèle copié pour le second membre dédié
            component(agents[1])->dedicatedRadius = 0.0f;
            component(agents[2])->dedicatedRadius = 0.0f;
            s = frame();
            CHECK(s.dedicatedViews == 0);
            CHECK(a.sceneSystem().stats().shadowCasters == 3);
            component(agents[2])->dedicatedRadius = 1.2f;
            CHECK(frame().dedicatedViews == 1);
            REQUIRE(a.world().destroy(agents[2]));
            CHECK(frame().dedicatedViews == 0);
            CHECK(a.sceneSystem().stats().shadowCasters == 2);
            for (const scn::Entity e : {agents[0], agents[1]})
                component(e)->castShadows = false;
            CHECK(frame().dedicatedViews == 0);
            CHECK(a.sceneSystem().stats().shadowCasters == 0);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    // M10 L8 (G620), L8c : l'ombre dédiée d'un membre de foule suit CE QUE la foule dessine : le clip par son indice (deux animations
    // du même nom restent distinctes), et seulement les éléments skinnés (une pièce rigide n'est pas dans la foule, elle ne projette
    // pas et n'élargit pas le cadre).
    TEST_CASE("Shadow casters: a crowd entity's dedicated shadow plays its clip by index and casts only what the crowd draws (M10 L8)")
    {
        namespace as = orosmo::assets;
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            if (!orosmo::anim::CrowdRenderer::supportedBy(a.device().capabilities()))
            {
                MESSAGE("crowds unsupported by this device: skipped");
                continue;
            }
            REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {0.0f, -1.0f, 0.0f}, .castShadows = true}).isNull());
            // Clips 0 « bend » (le coude plié : cadre plus grand) et 1 « twist » ; `duplicate` : le clip 1 s'appelle aussi « bend ».
            const auto arm = [](bool duplicate, bool rigid)
            {
                as::Model m = makeArm();
                if (duplicate)
                    m.animations[1].name = m.animations[0].name;
                if (rigid)
                {
                    as::MeshPrimitive tri;
                    tri.positions = {{-0.1f, 0.0f, 0.0f}, {0.1f, 0.0f, 0.0f}, {0.0f, 0.2f, 0.0f}};
                    tri.normals = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
                    tri.uv0 = {{0, 0}, {1, 0}, {0, 1}};
                    tri.indices = {0, 1, 2};
                    tri.material = 0;
                    m.meshes.push_back({"rigid", {tri}});
                    m.nodes.emplace_back();
                    m.nodes.back().name = "rigid";
                    m.nodes.back().mesh = 1;
                    m.scenes[0].roots.push_back(static_cast<int>(m.nodes.size() - 1));
                }
                return m;
            };
            auto unique = a.addAnimatedModel(arm(false, false));
            auto duplicate = a.addAnimatedModel(arm(true, false));
            auto withRigid = a.addAnimatedModel(arm(false, true));
            REQUIRE(unique.has_value());
            REQUIRE(duplicate.has_value());
            REQUIRE(withRigid.has_value());
            const scn::Entity agent = a.spawn(app::AnimatedModelComponent{.model = *unique,
                                                                          .mode = app::DrawMode::kCrowd,
                                                                          .clip = 1,
                                                                          .time = 0.5f,
                                                                          .castShadows = true,
                                                                          .dedicatedCenter = {0.0f, 0.75f, 0.0f},
                                                                          .dedicatedRadius = 1.2f});
            REQUIRE_FALSE(agent.isNull());
            const auto component = [&a, agent] { return a.world().get(agent, a.components().animatedModel); };
            // Taille d'un texel de l'image dédiée (proportionnelle au rayon du cadre, qui suit la pose).
            const auto texel = [&a]
            {
                REQUIRE(a.frame().has_value());
                REQUIRE(a.shadows()->stats().dedicatedViews == 1);
                return a.shadows()->gpuData().dedicated[0].params.x;
            };
            const float twist = texel();
            CHECK(a.sceneSystem().stats().shadowCasters == 1);
            component()->clip = 0;
            const float bend = texel();
            CHECK(bend > twist * 1.03f); // le coude plié élargit le cadre : les deux poses se distinguent
            component()->model = *duplicate;
            component()->clip = 1;
            CHECK(texel() == doctest::Approx(twist)); // le second « bend » : la pose du clip 1, pas celle du premier du même nom
            component()->model = *withRigid;
            CHECK(texel() == doctest::Approx(twist));          // M10 L8c : la pièce rigide (pas dans la foule) n'élargit plus le cadre
            CHECK(a.sceneSystem().stats().shadowCasters == 1); // le bras seul, comme la foule
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    // API-26 : avant, le caster d'un maillage `kInstanced` était le maillage lui-même, placé à la transformation de la DERNIÈRE
    // instance (`Mesh::modelMatrix`, G353). Maintenant chaque instance projette à sa place, par un `ObjectSet` du système : le
    // maillage n'est plus déplacé. La place des ombres est vérifiée en pixels par `API-26 instanced shapes look like shapes drawn
    // alone, shadows included` (tests/app/simple_instancing_tests.cpp).
    TEST_CASE("Shadow casters: an instanced mesh that casts follows the instance transform")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            const scn::Entity e = a.spawn(app::MeshRenderer{.mesh = *cube, .mode = app::DrawMode::kInstanced, .castShadows = true},
                                          {.position = {1.0, 2.0, 3.0}});
            REQUIRE_FALSE(e.isNull());
            const scn::Entity other = a.spawn(app::MeshRenderer{.mesh = *cube, .mode = app::DrawMode::kInstanced, .castShadows = true},
                                              {.position = {4.0, 0.5, 0.0}});
            REQUIRE_FALSE(other.isNull());
            REQUIRE(a.frame().has_value());
            REQUIRE(a.sceneSystem().stats().instances == 2);
            CHECK(a.sceneSystem().stats().instancedCasters == 2); // une ombre par instance, pas une par maillage
            CHECK(a.sceneSystem().stats().shadowCasters == 2);
            CHECK(a.mesh(*cube)->modelMatrix() == glm::mat4(1.0f)); // le maillage partagé n'est plus déplacé
            REQUIRE(a.world().setTransform(e, {.position = {-2.0, 0.5, 0.0}}).has_value());
            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().instancedCasters == 2);
            REQUIRE(a.world().destroy(other));
            REQUIRE(a.frame().has_value());
            CHECK(a.sceneSystem().stats().instancedCasters == 1);
            CHECK(a.sceneSystem().stats().shadowCasters == 1);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("Capture: after captureFrames frames, scene.png and ui.png are written and run stops")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            tests::TempDir dir("orosmo_app_capture");
            auto settings = headlessSettings(backend);
            settings.ui = true;
            settings.frames = 0;
            settings.captureDirectory = dir.path / "shots";
            settings.captureFrames = 2;
            auto application = createApp(settings);
            REQUIRE(application->run());
            CHECK(application->frameIndex() == 2);
            CHECK(fs::exists(dir.path / "shots" / "scene.png"));
            CHECK(fs::exists(dir.path / "shots" / "ui.png"));
        }
    }

    TEST_CASE("View host (A79 L14, G365): setView installs the linked view, the host follows each frame and leaves before the UI")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            CuiTestState state; // lié par la vue : vit plus longtemps que l'application
            CuiTestStats stats;
            {
                auto settings = headlessSettings(backend);
                settings.ui = true;
                settings.frames = 0;
                settings.views.buildCommand = "never run"; // forme liée : rien n'est observé ni lancé
                auto application = createApp(settings);
                app::Application &a = *application;
                auto mounted = a.setView(cui::TestPanel{.state = &state, .stats = &stats});
                INFO((mounted ? std::string() : mounted.error().describe()));
                REQUIRE(mounted.has_value());
                CHECK_FALSE(a.views().reloadable());
                REQUIRE(a.ui().root() != nullptr);
                CHECK(a.ui().find("title") != nullptr);
                REQUIRE(a.frame().has_value());
                REQUIRE(a.frame().has_value());
                CHECK(a.views().builds() == 0);
                CHECK(a.views().rebuilds() == 0);
                CHECK(a.ui().find("title") != nullptr);
                CHECK(a.device().validationErrorCount() == 0);
            } // l'hôte retire l'arbre avant la destruction de l'interface et du jeu (ASan : aucun accès après libération)

            auto settings = headlessSettings(backend); // sans interface : refusé
            auto application = createApp(settings);
            auto refused = application->setView(cui::TestPanel{.state = &state, .stats = &stats});
            REQUIRE_FALSE(refused.has_value());
            CHECK((refused.error().code == ErrorCode::kUnsupported));
        }
    }

    TEST_CASE("pauseAnimations (A79 L14): the players of kSingle models stop, the simulation and rendering go on")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.frames = 0;
            auto application = createApp(settings);
            app::Application &a = *application;
            auto arm = a.addAnimatedModel(makeArm());
            INFO((arm ? std::string() : arm.error().message));
            REQUIRE(arm.has_value());
            REQUIRE(a.animatedModel(*arm)->play("bend").has_value());
            REQUIRE_FALSE(a.spawn(app::AnimatedModelComponent{.model = *arm}).isNull());
            REQUIRE(a.frame().has_value());
            const float played = a.animatedModel(*arm)->currentTime();
            CHECK(played > 0.0f);

            CHECK_FALSE(a.animationsPaused());
            a.pauseAnimations(true);
            CHECK(a.animationsPaused());
            const auto steps = a.simulation().stepIndex();
            REQUIRE(a.frame().has_value());
            CHECK(a.animatedModel(*arm)->currentTime() == played);
            CHECK(a.simulation().stepIndex() > steps); // la simulation n'est pas arrêtée par pauseAnimations
            CHECK(a.sceneSystem().stats().animatedDraws == 1);

            a.pauseAnimations(false);
            REQUIRE(a.frame().has_value());
            CHECK(a.animatedModel(*arm)->currentTime() > played);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("addMesh(builder, material) (A79 L14): PBR mesh with its material, a shadow receiver when shadows are on")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(tests::backendName(backend));
            auto settings = headlessSettings(backend);
            settings.shadows = true;
            settings.hdr = true;
            settings.frames = 2;
            auto application = createApp(settings);
            app::Application &a = *application;
            const rd::PbrMaterialDesc stone{.name = "ground",
                                            .params = {.baseColorFactor = {0.55f, 0.55f, 0.5f, 1.0f}, .metallic = 0.0f, .roughness = 0.9f}};
            auto ground = a.addMesh(rd::MeshBuilder().addPlane({8.0f, 8.0f}), stone);
            INFO((ground ? std::string() : ground.error().message));
            REQUIRE(ground.has_value());
            const auto &material = a.mesh(*ground)->material();
            REQUIRE(material != nullptr);
            CHECK(material->name() == "ground");
            CHECK(material->params().metallic == 0.0f);
            CHECK((material->features() & rd::kPbrShadows) != 0);
            CHECK((tests::errorOf(a.addMesh(coloredCube(), stone)) == ErrorCode::kInvalidArgument)); // kColored : pas de matériau

            auto cube = a.addMesh(coloredCube());
            REQUIRE(cube.has_value());
            REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *ground}).isNull());
            REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *cube, .castShadows = true}, {.position = {0.0, 0.8, 0.0}}).isNull());
            REQUIRE_FALSE(
                a.spawn(app::LightComponent{.intensity = 2.0f, .direction = {-0.4f, -1.0f, -0.2f}, .castShadows = true}).isNull());
            REQUIRE(a.run());
            CHECK(a.sceneSystem().stats().meshDraws == 2);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }
}
