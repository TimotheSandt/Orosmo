// M10 L8c : ombres des foules (G199, G940). Les membres d'une foule (`kCrowd`) qui demandent une ombre la projettent par un caster
// qui lit les palettes de la foule (anim::CrowdRenderer, une source de casters de renderer::ShadowFeature) : un dessin instancié par
// vue, aucune copie du modèle ; une ombre dédiée d'un membre passe par le même caster, cadrée sur sa pose. GPU (headless) : OpenGL et
// Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/anim/crowd.hpp>
#include <orosmo/app/application.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace app = orosmo::app;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;
namespace scn = orosmo::scene;
using orosmo::core::Mat4;
using orosmo::core::Vec3;

namespace
{

app::ApplicationSettings crowdSettings(rhi::Backend backend, std::uint32_t width, std::uint32_t height)
{
    app::ApplicationSettings s;
    s.title = "m10-l8c test";
    s.width = width;
    s.height = height;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 0;
    s.shadows = true;
    return s;
}

std::unique_ptr<app::Application> createCrowdApp(const app::ApplicationSettings &settings)
{
    REQUIRE_GPU_ALLOWED();
    auto created = app::Application::create(settings);
    INFO((created ? std::string() : created.error().message));
    REQUIRE(created.has_value());
    return std::move(*created);
}

// Un tube skinné de `rings` anneaux de `sides` côtés, haut de 1,8 m, rayon 0,25 m : deux os (bas, haut ; mélange au milieu), un clip
// « sway » d'une seconde qui penche le haut de 0,8 rad autour de Z, un clip « bow » qui le penche autour de X.
as::Model makeTube(int rings, int sides)
{
    as::Model m;
    as::MeshPrimitive prim;
    constexpr float kHeight = 1.8f;
    constexpr float kRadius = 0.25f;
    for (int r = 0; r <= rings; ++r)
    {
        const float y = kHeight * static_cast<float>(r) / static_cast<float>(rings);
        const float w = std::clamp((y - 0.6f) / 0.6f, 0.0f, 1.0f); // poids du haut
        for (int s = 0; s < sides; ++s)
        {
            const float a = 6.2831853f * static_cast<float>(s) / static_cast<float>(sides);
            prim.positions.emplace_back(kRadius * std::cos(a), y, kRadius * std::sin(a));
            prim.normals.emplace_back(std::cos(a), 0.0f, std::sin(a));
            prim.uv0.emplace_back(static_cast<float>(s) / static_cast<float>(sides), y / kHeight);
            prim.joints.emplace_back(0, 1, 0, 0);
            prim.weights.emplace_back(1.0f - w, w, 0.0f, 0.0f);
        }
    }
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < sides; ++s)
        {
            const auto at = [&](int rr, int ss) { return static_cast<std::uint32_t>(rr * sides + (ss % sides)); };
            prim.indices.insert(prim.indices.end(), {at(r, s), at(r + 1, s), at(r + 1, s + 1), at(r, s), at(r + 1, s + 1), at(r, s + 1)});
        }
    prim.material = 0;
    m.meshes.push_back({"tube", {prim}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.materials.back().metallicFactor = 0.0f;
    m.nodes.resize(3);
    m.nodes[0].name = "mesh";
    m.nodes[0].mesh = 0;
    m.nodes[0].skin = 0;
    m.nodes[1].name = "low";
    m.nodes[1].children = {2};
    m.nodes[2].name = "high";
    m.nodes[2].parent = 1;
    m.nodes[2].translation = Vec3(0.0f, 0.9f, 0.0f);
    as::SkinData skin;
    skin.joints = {1, 2};
    skin.inverseBindMatrices = {Mat4(1.0f), glm::translate(Mat4(1.0f), Vec3(0.0f, -0.9f, 0.0f))};
    m.skins.push_back(skin);
    const auto clip = [](const char *name, const Vec3 &axis)
    {
        as::AnimationData anim;
        anim.name = name;
        anim.duration = 1.0f;
        as::AnimationChannel channel;
        channel.node = 2;
        channel.path = as::AnimationPath::kRotation;
        channel.interpolation = as::Interpolation::kLinear;
        channel.componentCount = 4;
        for (int i = 0; i <= 4; ++i)
        {
            const float t = static_cast<float>(i) / 4.0f;
            const glm::quat q = glm::angleAxis(0.8f * std::sin(6.2831853f * t), axis);
            channel.times.push_back(t);
            channel.values.insert(channel.values.end(), {q.x, q.y, q.z, q.w});
        }
        anim.channels.push_back(std::move(channel));
        return anim;
    };
    m.animations.push_back(clip("sway", Vec3(0.0f, 0.0f, 1.0f)));
    m.animations.push_back(clip("bow", Vec3(1.0f, 0.0f, 0.0f)));
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

rd::MeshBuilder ground(float size)
{
    rd::MeshBuilder builder(rd::MeshLayout::kColored);
    builder.setName("ground").addBox({size, 0.1f, size}, {0.8f, 0.8f, 0.8f, 1.0f});
    return builder;
}

// Sol récepteur : `Application::addMesh` garde le programme par défaut ; avec le plugin d'ombres, le sol prend le programme récepteur
// (comme les formes de l'API simple).
orosmo::core::Handle<rd::Mesh> receivingGround(app::Application &a, float size)
{
    auto floor = a.addMesh(ground(size));
    REQUIRE(floor.has_value());
    if (a.shadows() != nullptr)
    {
        a.mesh(*floor)->setProgram(a.shadows()->receiverProgram());
        a.mesh(*floor)->setMaterialGroup(a.shadows()->receiverGroup());
    }
    REQUIRE_FALSE(a.spawn(app::MeshRenderer{.mesh = *floor}, {.position = {0.0, -0.05, 0.0}}).isNull());
    return *floor;
}

// Débogage : OROSMO_TEST_DUMP=<dossier> écrit les images comparées.
void dumpL8c(const rd::Image &image, const std::string &name)
{
    if (const char *folder = std::getenv("OROSMO_TEST_DUMP"))
        (void)rd::savePng(image, std::filesystem::path(folder) / (name + ".png"));
}

// Pixels nettement plus sombres dans `with` que dans `without`, colonnes [x0, x1).
std::size_t darker(const rd::Image &with, const rd::Image &without, std::uint32_t x0, std::uint32_t x1)
{
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < with.height; ++y)
        for (std::uint32_t x = x0; x < x1 && x < with.width; ++x)
        {
            const std::size_t i = (static_cast<std::size_t>(y) * with.width + x) * 4;
            count += with.rgba[i] + 20 < without.rgba[i] ? 1u : 0u;
        }
    return count;
}

// Pixels assombris par l'une des deux ombres et pas par l'autre.
std::size_t shadowMaskDifference(const rd::Image &withA, const rd::Image &withoutA, const rd::Image &withB, const rd::Image &withoutB)
{
    std::size_t count = 0;
    for (std::size_t i = 0; i < withA.rgba.size(); i += 4)
    {
        const bool a = withA.rgba[i] + 20 < withoutA.rgba[i];
        const bool b = withB.rgba[i] + 20 < withoutB.rgba[i];
        count += a != b ? 1u : 0u;
    }
    return count;
}

enum class Members
{
    kNoShadow,  // castShadows faux (le défaut du composant)
    kOrdinary,  // castShadows vrai
    kHidden,    // castShadows vrai, visible faux
    kDedicated, // castShadows vrai, le membre du milieu à ombre dédiée
};

struct Shot
{
    rd::Image image;
    rd::ShadowStats stats;
    app::SceneRenderStats scene;
};

// Trois tubes en foule (x = -6, 0, 6), un sol, un soleil qui pousse les ombres vers +x, vus d'en haut et de face : chaque ombre reste
// dans le tiers de l'image de son membre. `shadows` : plugin d'ombres de l'application (sol récepteur avec lui).
Shot crowdShot(rhi::Backend backend, bool shadows, Members members, std::uint32_t clip = 0)
{
    auto settings = crowdSettings(backend, 192, 192);
    settings.shadows = shadows;
    auto application = createCrowdApp(settings);
    app::Application &a = *application;
    (void)receivingGround(a, 30.0f);
    REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {0.9f, -1.0f, 0.0f}, .castShadows = true}).isNull());
    auto tube = a.addAnimatedModel(makeTube(12, 12));
    REQUIRE(tube.has_value());
    for (int i = 0; i < 3; ++i)
    {
        app::AnimatedModelComponent c{.model = *tube, .mode = app::DrawMode::kCrowd, .clip = clip, .time = 0.25f};
        c.castShadows = members != Members::kNoShadow;
        c.visible = members != Members::kHidden;
        if (members == Members::kDedicated && i == 1)
            c.dedicatedRadius = 1.0f;
        REQUIRE_FALSE(a.spawn(c, {.position = {-6.0 + 6.0 * i, 0.0, 0.0}}).isNull());
    }
    a.camera().setPosition({0.0f, 14.0f, 8.0f});
    a.camera().setForward(glm::normalize(glm::vec3(0.0f, -14.0f, -8.0f)));
    for (int i = 0; i < 4; ++i)
    {
        auto frame = a.frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
    }
    auto image = a.readOutput();
    REQUIRE(image.has_value());
    CHECK(a.device().validationErrorCount() == 0);
    return {*image, shadows ? a.shadows()->stats() : rd::ShadowStats{}, a.sceneSystem().stats()};
}

bool crowdsSupported(rhi::Backend backend)
{
    auto application = createCrowdApp(crowdSettings(backend, 16, 16));
    return orosmo::anim::CrowdRenderer::supportedBy(application->device().capabilities());
}

struct TimerReset
{
    TimerReset() = default;
    TimerReset(const TimerReset &) = delete;
    TimerReset &operator=(const TimerReset &) = delete;
    ~TimerReset()
    {
        orosmo::core::Profiler::ClearGpuQueries();
        orosmo::core::Profiler::SetGpuTimerFactory(nullptr);
    }
};

} // namespace

TEST_SUITE("app/crowd-shadows/gpu") // tous les cas créent un device : suite GPU (*/gpu de GPU_TEST_SUITES)
{
    // Coût, avant (copie du modèle par membre à ombre dédiée, G940) et après (caster qui lit les palettes de la foule) : même cas,
    // mêmes API. Minuteries GPU du profileur (passe de l'atlas, passe de scène), temps CPU d'une image (`Application::frame`, GPU
    // attendu après chaque image), première image après l'inscription (création des copies avant), tampons vivants du périphérique.
    // Les membres s'animent à chaque image : toutes leurs vues sont redessinées. Valeurs indicatives (GPU partagé).
    TEST_CASE("M10-L8c crowd shadow cost: 1, 10 and 100 dedicated members and 500 ordinary, GPU timers and CPU time")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            struct Case
            {
                int members = 0;
                int dedicated = 0;
            };
            for (const Case k : {Case{1, 1}, Case{10, 10}, Case{100, 100}, Case{500, 0}})
            {
                CAPTURE(k.members);
                auto application = createCrowdApp(crowdSettings(backend, 1280, 720));
                app::Application &a = *application;
                if (!orosmo::anim::CrowdRenderer::supportedBy(a.device().capabilities()) || !a.device().capabilities().timestampQueries)
                {
                    MESSAGE("crowds or timestamp queries unsupported by this device: cost not measured");
                    break;
                }
                (void)receivingGround(a, 80.0f);
                REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {-0.4f, -1.0f, -0.3f}, .castShadows = true}).isNull());
                auto tube = a.addAnimatedModel(makeTube(40, 16));
                REQUIRE(tube.has_value());
                const int columns = static_cast<int>(std::ceil(std::sqrt(static_cast<float>(k.members))));
                std::vector<scn::Entity> members;
                for (int i = 0; i < k.members; ++i)
                {
                    const double x = (static_cast<double>(i % columns) - 0.5 * columns) * 1.5;
                    const double z = (static_cast<double>(i / columns) - 0.5 * columns) * 1.5;
                    app::AnimatedModelComponent c{.model = *tube,
                                                  .mode = app::DrawMode::kCrowd,
                                                  .clip = static_cast<std::uint32_t>(i % 2),
                                                  .time = 0.1f * static_cast<float>(i % 7),
                                                  .castShadows = true};
                    if (i < k.dedicated)
                    {
                        c.dedicatedCenter = {0.0f, 0.9f, 0.0f};
                        c.dedicatedRadius = 1.2f;
                    }
                    members.push_back(a.spawn(c, {.position = {x, 0.0, z}}));
                    REQUIRE_FALSE(members.back().isNull());
                }
                a.camera().setPosition({0.0f, 18.0f, 22.0f});
                a.camera().setForward(glm::normalize(glm::vec3(0.0f, -18.0f, -22.0f)));
                rd::ProfilerGpuTimerFactory timers(a.device());
                orosmo::core::Profiler::SetGpuTimerFactory(&timers);
                const TimerReset reset;
                a.onRender(
                    [&timers](app::Application &, app::RenderFrame &frame) -> orosmo::core::Result<>
                    {
                        timers.setEncoder(&frame.encoder);
                        return {};
                    });
                const std::string prefix = a.scene().renderGraph().profilePrefix();
                const auto ms = [&](const char *pass)
                { return std::chrono::duration<double, std::milli>(orosmo::core::Profiler::GetLastTime(prefix + pass)).count(); };
                const auto median = [](std::vector<double> v)
                {
                    std::sort(v.begin(), v.end());
                    return v.empty() ? 0.0 : v[v.size() / 2];
                };
                const auto buffersBefore = a.device().stats().buffers;
                std::vector<double> atlas;
                std::vector<double> scenePass;
                std::vector<double> cpu;
                double first = 0.0;
                constexpr int kFrames = 40;
                for (int frame = 0; frame < kFrames; ++frame)
                {
                    for (const scn::Entity e : members)
                        a.world().get(e, a.components().animatedModel)->time += 1.0f / 60.0f;
                    const auto t0 = std::chrono::steady_clock::now();
                    auto done = a.frame();
                    const auto t1 = std::chrono::steady_clock::now();
                    timers.setEncoder(nullptr);
                    INFO((done ? std::string() : done.error().message));
                    REQUIRE(done.has_value());
                    a.device().waitIdle();
                    orosmo::core::Profiler::Process();
                    const double frameMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
                    if (frame == 0)
                        first = frameMs;
                    if (frame >= kFrames - 10)
                    {
                        atlas.push_back(ms("shadow.atlas"));
                        scenePass.push_back(ms("scene"));
                        cpu.push_back(frameMs);
                    }
                }
                const rd::ShadowStats &stats = a.shadows()->stats();
                MESSAGE(std::string(tests::backendName(backend)), " 1280x720, ", k.members, " crowd members (", k.dedicated,
                        " dedicated, 656 vertices each), animated: atlas pass ", median(atlas), " ms, scene pass ", median(scenePass),
                        " ms, frame CPU ", median(cpu), " ms, first frame ", first, " ms; dedicated views ", stats.dedicatedViews,
                        ", redrawn ", stats.dedicatedUpdated, ", shadow draw calls ", stats.drawCalls, ", caster instances ",
                        stats.casterInstances, "; device buffers +",
                        static_cast<int>(a.device().stats().buffers) - static_cast<int>(buffersBefore));
                CHECK(a.device().validationErrorCount() == 0);
            }
        }
    }
    // G199 : chaque membre d'une foule qui demande une ombre la projette au sol, à sa place (un tiers de l'image par membre) ; rien ne
    // change par défaut (`castShadows` faux : même image que sans ombres) ; une foule cachée ne projette rien.
    TEST_CASE("M10-L8c each crowd member casts its shadow on the ground; none by default, none when hidden")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            if (!crowdsSupported(backend))
            {
                MESSAGE("crowds unsupported by this device: skipped");
                continue;
            }
            // Référence : le défaut (`castShadows` faux), plugin d'ombres compris : la foule ne projette rien, aucun dessin d'ombre.
            const Shot byDefault = crowdShot(backend, true, Members::kNoShadow);
            const Shot ordinary = crowdShot(backend, true, Members::kOrdinary);
            dumpL8c(byDefault.image, "l8c-members-default");
            dumpL8c(ordinary.image, "l8c-members-ordinary");
            CHECK(byDefault.scene.crowdCasters == 0);
            CHECK(byDefault.stats.casterInstances == 0);
            CHECK(ordinary.scene.crowdCasters == 3);
            CHECK(ordinary.scene.crowdAgents == 3);
            CHECK(ordinary.stats.casterInstances > 0);
            for (std::uint32_t band = 0; band < 3; ++band)
            {
                CAPTURE(band);
                CHECK(darker(ordinary.image, byDefault.image, band * 64, band * 64 + 64) >
                      20); // l'ombre de ce membre (une trentaine de pixels)
            }
            const Shot hidden = crowdShot(backend, true, Members::kHidden);
            CHECK(hidden.scene.crowdAgents == 0);
            CHECK(hidden.scene.crowdCasters == 0);
            CHECK(hidden.stats.casterInstances == 0);
        }
    }

    // G940 : l'ombre dédiée d'un membre passe par le caster de la foule (cadrée sur sa pose) : au même endroit que l'ordinaire, au
    // moins aussi nette ; le clip est pris par son indice (deux clips : deux ombres différentes).
    TEST_CASE("M10-L8c a crowd member's dedicated shadow falls where the ordinary one does; the clip is taken by index")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            if (!crowdsSupported(backend))
            {
                MESSAGE("crowds unsupported by this device: skipped");
                continue;
            }
            const Shot off = crowdShot(backend, true, Members::kNoShadow);
            const Shot ordinary = crowdShot(backend, true, Members::kOrdinary);
            const Shot dedicated = crowdShot(backend, true, Members::kDedicated);
            dumpL8c(dedicated.image, "l8c-members-dedicated");
            CHECK(dedicated.stats.dedicatedViews == 1);
            CHECK(ordinary.stats.dedicatedViews == 0);
            const std::size_t inOrdinary = darker(ordinary.image, off.image, 64, 128);
            const std::size_t inDedicated = darker(dedicated.image, off.image, 64, 128);
            CHECK(inDedicated > 20);
            CHECK(static_cast<double>(inDedicated) > 0.7 * static_cast<double>(inOrdinary));
            CHECK(static_cast<double>(inDedicated) < 1.3 * static_cast<double>(inOrdinary));
            CHECK(darker(dedicated.image, off.image, 0, 64) > 20); // les autres restent ordinaires
            CHECK(darker(dedicated.image, off.image, 128, 192) > 20);

            const Shot offBow = crowdShot(backend, true, Members::kNoShadow, 1);
            const Shot bow = crowdShot(backend, true, Members::kDedicated, 1);
            CHECK(shadowMaskDifference(dedicated.image, off.image, bow.image, offBow.image) > 20);
        }
    }

    // Images du journal (OROSMO_TEST_DUMP=<dossier>) : une foule de 48 membres animés, sans puis avec ombres (castShadows), 1280 × 720.
    TEST_CASE("M10-L8c a crowd without, then with shadows (journal pictures)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            rd::Image pictures[2];
            bool skipped = false;
            for (int casts = 0; casts < 2; ++casts)
            {
                auto application = createCrowdApp(crowdSettings(backend, 1280, 720));
                app::Application &a = *application;
                if (!orosmo::anim::CrowdRenderer::supportedBy(a.device().capabilities()))
                {
                    skipped = true;
                    break;
                }
                (void)receivingGround(a, 60.0f);
                // Soleil de côté : vu à peu près dans l'axe de la lumière, un membre cache sa propre ombre.
                REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {0.8f, -1.0f, 0.4f}, .castShadows = true}).isNull());
                auto tube = a.addAnimatedModel(makeTube(40, 16));
                REQUIRE(tube.has_value());
                for (int i = 0; i < 48; ++i)
                {
                    const app::AnimatedModelComponent c{.model = *tube,
                                                        .mode = app::DrawMode::kCrowd,
                                                        .clip = static_cast<std::uint32_t>(i % 2),
                                                        .time = 0.13f * static_cast<float>(i % 8),
                                                        .castShadows = casts == 1};
                    REQUIRE_FALSE(a.spawn(c, {.position = {-10.5 + 3.0 * (i % 8), 0.0, -9.0 + 3.0 * (i / 8)}}).isNull());
                }
                a.camera().setPosition({0.0f, 9.0f, 14.0f});
                a.camera().setForward(glm::normalize(glm::vec3(0.0f, -9.0f, -14.0f)));
                for (int i = 0; i < 4; ++i)
                    REQUIRE(a.frame().has_value());
                auto image = a.readOutput();
                REQUIRE(image.has_value());
                pictures[casts] = *image;
                CHECK(a.device().validationErrorCount() == 0);
            }
            if (skipped)
            {
                MESSAGE("crowds unsupported by this device: skipped");
                continue;
            }
            dumpL8c(pictures[0], std::string("l8c-crowd-without-shadows-") + tests::backendName(backend));
            dumpL8c(pictures[1], std::string("l8c-crowd-with-shadows-") + tests::backendName(backend));
            CHECK(darker(pictures[1], pictures[0], 0, 1280) > 5000);
        }
    }
}
