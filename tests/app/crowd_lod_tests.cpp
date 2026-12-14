// ANIM-07 : niveaux de détail des foules (`SceneRenderSystem::setCrowdLod`). Un membre `kCrowd` loin de la caméra est dessiné par la
// foule de son niveau (son propre `anim::CrowdRenderer`), avec le clip de même nom au même temps : (a) un tube réduit sans clip aux
// mêmes noms d'os, (b) un tube réduit à ses propres clips (autre ordre, autre durée). L'image est celle du niveau dessiné comme une
// foule à lui ; près de la caméra, le modèle ; 5 % de marge au retour ; ombres des membres par la foule de leur niveau ; refus
// (distances, poignée périmée, niveau incompatible). GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/test_support.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/anim/crowd.hpp>
#include <orosmo/app/application.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/renderer/image.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace app = orosmo::app;
namespace an = orosmo::anim;
namespace as = orosmo::assets;
namespace rd = orosmo::renderer;
namespace rhi = orosmo::rhi;
using orosmo::core::Handle;
using orosmo::core::Mat4;
using orosmo::core::Vec3;

namespace
{

as::AnimationData lean(const char *name, int node, const Vec3 &axis, float duration)
{
    as::AnimationData anim;
    anim.name = name;
    anim.duration = duration;
    as::AnimationChannel channel;
    channel.node = node;
    channel.path = as::AnimationPath::kRotation;
    channel.interpolation = as::Interpolation::kLinear;
    channel.componentCount = 4;
    for (int i = 0; i <= 4; ++i)
    {
        const float t = static_cast<float>(i) / 4.0f;
        const glm::quat q = glm::angleAxis(0.8f * std::sin(6.2831853f * t), axis);
        channel.times.push_back(t * duration);
        channel.values.insert(channel.values.end(), {q.x, q.y, q.z, q.w});
    }
    anim.channels.push_back(std::move(channel));
    return anim;
}

// Tube skinné de `rings` anneaux de `sides` côtés, haut de 1,8 m : os `low` et `high` (noms donnés), clips donnés.
as::Model tube(int rings, int sides, const char *low, const char *high, std::vector<as::AnimationData> clips)
{
    as::Model m;
    as::MeshPrimitive prim;
    for (int r = 0; r <= rings; ++r)
    {
        const float y = 1.8f * static_cast<float>(r) / static_cast<float>(rings);
        const float w = std::clamp((y - 0.6f) / 0.6f, 0.0f, 1.0f);
        for (int s = 0; s < sides; ++s)
        {
            const float a = 6.2831853f * static_cast<float>(s) / static_cast<float>(sides);
            prim.positions.emplace_back(0.3f * std::cos(a), y, 0.3f * std::sin(a));
            prim.normals.emplace_back(std::cos(a), 0.0f, std::sin(a));
            prim.uv0.emplace_back(static_cast<float>(s) / static_cast<float>(sides), y / 1.8f);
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
    m.nodes[1].name = low;
    m.nodes[1].children = {2};
    m.nodes[2].name = high;
    m.nodes[2].parent = 1;
    m.nodes[2].translation = Vec3(0.0f, 0.9f, 0.0f);
    as::SkinData skin;
    skin.joints = {1, 2};
    skin.inverseBindMatrices = {Mat4(1.0f), glm::translate(Mat4(1.0f), Vec3(0.0f, -0.9f, 0.0f))};
    m.skins.push_back(skin);
    m.animations = std::move(clips);
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

as::Model fullTube() { return tube(16, 16, "low", "high", {lean("sway", 2, Vec3(0, 0, 1), 1.0f), lean("bow", 2, Vec3(1, 0, 0), 1.0f)}); }
as::Model sameBonesTube() { return tube(3, 6, "low", "high", {}); } // (a)
as::Model ownClipsTube() { return tube(3, 6, "root", "top", {lean("bow", 2, Vec3(1, 0, 0), 2.0f), lean("sway", 2, Vec3(0, 0, 1), 2.0f)}); } // (b)

std::unique_ptr<app::Application> crowdApp(rhi::Backend backend, bool shadows)
{
    REQUIRE_GPU_ALLOWED();
    app::ApplicationSettings s;
    s.title = "anim-07 crowd test";
    s.width = 128;
    s.height = 96;
    s.backend = backend;
    s.backendFallback = false;
    s.headless = true;
    s.resourceDirectory = tests::repoRoot(__FILE__) / "res";
    s.shaderDirectory = tests::repoRoot(__FILE__) / "shaders" / "rhi";
    s.ui = false;
    s.frames = 0;
    s.shadows = shadows;
    auto created = app::Application::create(s);
    INFO((created ? std::string() : created.error().message));
    REQUIRE(created.has_value());
    return std::move(*created);
}

void frames(app::Application &a, int count)
{
    for (int i = 0; i < count; ++i)
    {
        auto frame = a.frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
    }
}

void lookFrom(app::Application &a, float z)
{
    a.camera().setPosition({0.0f, 1.0f, z});
    a.camera().setForward({0.0f, 0.0f, -1.0f});
}

// Trois membres (x = -1, 0, 1), clips `clips` du modèle `drawn`, temps 0,3 s.
void spawnMembers(app::Application &a, Handle<an::AnimatedModel> drawn, const std::vector<std::uint32_t> &clips, bool shadows)
{
    for (int i = 0; i < 3; ++i)
    {
        app::AnimatedModelComponent c{.model = drawn, .mode = app::DrawMode::kCrowd, .clip = clips[static_cast<std::size_t>(i)], .time = 0.3f};
        c.castShadows = shadows;
        REQUIRE_FALSE(a.spawn(c, {.position = {-1.0 + static_cast<double>(i), 0.0, 0.0}}).isNull());
    }
}

struct Shot
{
    std::vector<std::uint8_t> image;
    app::SceneRenderStats stats;
};

Shot shoot(app::Application &a)
{
    frames(a, 3);
    auto image = a.readOutput();
    REQUIRE(image.has_value());
    CHECK(a.device().validationErrorCount() == 0);
    return {image->rgba, a.sceneSystem().stats()};
}

// La foule du modèle avec un niveau à 10 m, vue de `z` ; et le niveau dessiné comme une foule à lui, aux clips de mêmes noms.
Shot throughLevel(rhi::Backend backend, as::Model level, float z, bool shadows)
{
    auto application = crowdApp(backend, shadows);
    app::Application &a = *application;
    REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {0.3f, -1.0f, -0.4f}, .castShadows = shadows}).isNull());
    auto model = a.addAnimatedModel(fullTube());
    auto reduced = a.addAnimatedModel(std::move(level));
    REQUIRE(model.has_value());
    REQUIRE(reduced.has_value());
    auto set = a.sceneSystem().setCrowdLod(*model, {{*reduced, 10.0f}});
    INFO((set ? std::string() : set.error().message));
    REQUIRE(set.has_value());
    spawnMembers(a, *model, {0, 1, 0}, shadows);
    lookFrom(a, z);
    return shoot(a);
}

Shot levelAlone(rhi::Backend backend, as::Model level, float z, bool shadows)
{
    auto application = crowdApp(backend, shadows);
    app::Application &a = *application;
    REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {0.3f, -1.0f, -0.4f}, .castShadows = shadows}).isNull());
    auto model = a.addAnimatedModel(fullTube());
    auto reduced = a.addAnimatedModel(std::move(level));
    REQUIRE(model.has_value());
    REQUIRE(reduced.has_value());
    an::AnimatedModel *drawn = a.animatedModel(*reduced);
    REQUIRE(drawn->useClipsOf(*a.animatedModel(*model)).has_value()); // ce que fait setCrowdLod
    const auto index = [drawn](const char *name) { return static_cast<std::uint32_t>(drawn->clipIndex(name)); };
    spawnMembers(a, *reduced, {index("sway"), index("bow"), index("sway")}, shadows);
    lookFrom(a, z);
    return shoot(a);
}

std::size_t litPixels(const std::vector<std::uint8_t> &image)
{
    std::size_t lit = 0;
    for (std::size_t i = 0; i < image.size(); i += 4)
        lit += image[i] > 0 ? 1u : 0u;
    return lit;
}

bool crowdsSupported(rhi::Backend backend)
{
    auto application = crowdApp(backend, false);
    return an::CrowdRenderer::supportedBy(application->device().capabilities());
}

} // namespace

TEST_SUITE("app/crowd-lod/gpu")
{
    TEST_CASE("ANIM-07 crowd LOD: far members are drawn by the crowd of their level, same picture as that level drawn alone ; (a) and (b)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            if (!crowdsSupported(backend))
            {
                MESSAGE("crowds unsupported by this device: skipped");
                continue;
            }
            for (const bool own : {false, true})
            {
                CAPTURE(own);
                const Shot lod = throughLevel(backend, own ? ownClipsTube() : sameBonesTube(), 14.0f, false);
                const Shot alone = levelAlone(backend, own ? ownClipsTube() : sameBonesTube(), 14.0f, false);
                CHECK(lod.stats.crowds == 1);
                CHECK(lod.stats.crowdAgents == 3);
                CHECK(lod.stats.crowdLodAgents == 3);
                CHECK(litPixels(lod.image) > 50);
                CHECK(lod.image == alone.image);
            }
        }
    }

    TEST_CASE("ANIM-07 crowd LOD: near members stay on the model, 5 % margin on the way back, shadows by the crowd of their level")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            if (!crowdsSupported(backend))
            {
                MESSAGE("crowds unsupported by this device: skipped");
                continue;
            }
            auto application = crowdApp(backend, true);
            app::Application &a = *application;
            REQUIRE_FALSE(a.spawn(app::LightComponent{.direction = {0.3f, -1.0f, -0.4f}, .castShadows = true}).isNull());
            auto model = a.addAnimatedModel(fullTube());
            auto reduced = a.addAnimatedModel(sameBonesTube());
            REQUIRE(model.has_value());
            REQUIRE(reduced.has_value());
            REQUIRE(a.sceneSystem().setCrowdLod(*model, {{*reduced, 10.0f}}).has_value());
            spawnMembers(a, *model, {0, 1, 0}, true);

            lookFrom(a, 5.0f); // 5 m du membre du milieu : le modèle
            Shot near = shoot(a);
            CHECK(near.stats.crowdLodAgents == 0);
            CHECK(near.stats.crowds == 1);
            CHECK(near.stats.crowdCasters == 3);

            lookFrom(a, 14.0f);
            Shot far = shoot(a);
            CHECK(far.stats.crowdLodAgents == 3);
            CHECK(far.stats.crowds == 1);
            CHECK(far.stats.crowdCasters == 3); // les ombres, par la foule du niveau

            lookFrom(a, 9.7f); // le milieu à 9,75 m (≥ 9,5 : 5 % de marge) : reste au niveau ; ceux des côtés (9,8 m) aussi
            CHECK(shoot(a).stats.crowdLodAgents == 3);
            lookFrom(a, 9.3f); // 9,35 et 9,4 m, en deçà de 9,5 m : retour au modèle
            CHECK(shoot(a).stats.crowdLodAgents == 0);
            lookFrom(a, 9.8f); // 9,85 et 9,9 m, en deçà de 10 m en venant du modèle : le modèle
            CHECK(shoot(a).stats.crowdLodAgents == 0);

            REQUIRE(a.sceneSystem().setCrowdLod(*model, {}).has_value()); // retirés
            lookFrom(a, 14.0f);
            const Shot plain = shoot(a);
            CHECK(plain.stats.crowdLodAgents == 0);
            CHECK(plain.stats.crowdAgents == 3);
            CHECK(a.device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("ANIM-07 crowd LOD refused: distances, stale handles, a model given twice, a level that cannot play the clips")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(std::string(tests::backendName(backend)));
            auto application = crowdApp(backend, false);
            app::Application &a = *application;
            auto model = a.addAnimatedModel(fullTube());
            auto reduced = a.addAnimatedModel(sameBonesTube());
            auto other = a.addAnimatedModel(tube(3, 6, "root", "top", {}));
            REQUIRE(model.has_value());
            REQUIRE(reduced.has_value());
            REQUIRE(other.has_value());
            app::SceneRenderSystem &system = a.sceneSystem();
            using orosmo::core::ErrorCode;
            CHECK((system.setCrowdLod(*model, {{*reduced, 0.0f}}).error().code == ErrorCode::kInvalidArgument));
            CHECK((system.setCrowdLod(*model, {{*reduced, 10.0f}, {*other, 5.0f}}).error().code == ErrorCode::kInvalidArgument));
            CHECK((system.setCrowdLod(*model, {{*reduced, 10.0f}, {*reduced, 20.0f}}).error().code == ErrorCode::kInvalidArgument));
            CHECK((system.setCrowdLod(*model, {{*model, 10.0f}}).error().code == ErrorCode::kInvalidArgument));
            CHECK((system.setCrowdLod(Handle<an::AnimatedModel>{}, {{*reduced, 10.0f}}).error().code == ErrorCode::kNotFound));
            CHECK((system.setCrowdLod(*model, {{Handle<an::AnimatedModel>{}, 10.0f}}).error().code == ErrorCode::kNotFound));
            auto refused = system.setCrowdLod(*model, {{*other, 10.0f}});
            REQUIRE_FALSE(refused.has_value());
            CHECK((refused.error().code == ErrorCode::kInvalidArgument));
            CHECK(refused.error().message.find("'root'") != std::string::npos);
            CHECK(refused.error().message.find("'sway', 'bow'") != std::string::npos);
            CHECK(a.animatedModel(*other)->clips().empty());
        }
    }
}
