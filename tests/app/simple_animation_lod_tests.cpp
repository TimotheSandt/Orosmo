// ANIM-07 : niveaux de détail des modèles animés dans l'API simple (`Entity::setLod` / `Scene::setLod`, même écriture que pour un
// modèle fixe). (a) Un niveau sans clip, au squelette aux mêmes noms d'os (moins d'os) : il joue les clips du modèle. (b) Un niveau
// à ses propres clips aux mêmes noms, d'une autre durée : étirés à celle du modèle (même temps normalisé, même fin, un seul
// `onEnd`). Choix du niveau par la distance, temps continu au changement, `play`, l'animation par défaut et `playWhile` sur un
// niveau ; un niveau incompatible est refusé à l'appel (journal : os et clips en cause) ; un modèle animé dont les niveaux ne sont
// pas montrés donne les mêmes octets que sans niveaux. GPU (headless) : OpenGL et Vulkan. Harnais en `GameBuild::Debug`.
#include <doctest/doctest.h>

#include "app/animated_arm.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/scene/world.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace an = orosmo::anim;
namespace as = orosmo::assets;
namespace rhi = orosmo::rhi;
using orosmo::core::Mat4;
using orosmo::core::Vec3;
using tests::kBendAngle;
using tests::kTwistAngle;
using tests::makeArm39;

namespace
{

float angleOf(const glm::quat &q) { return 2.0f * std::acos(std::min(1.0f, std::abs(q.w))); }

std::size_t saidLod(const std::string &text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}

// Un bras réduit d'un seul segment, skinné sur les os `bones` (racine d'abord, chacun pendu au précédent), `clips` à lui.
as::Model reducedArm(std::vector<const char *> bones, std::vector<as::AnimationData> clips = {})
{
    as::Model m;
    as::MeshPrimitive prim;
    for (int y = 0; y <= 1; ++y)
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 0.5f - 0.25f, static_cast<float>(y) * 1.5f, 0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y));
            prim.joints.emplace_back(static_cast<std::uint16_t>(y == 0 ? 0 : bones.size() - 1), 0, 0, 0);
            prim.weights.emplace_back(1.0f, 0.0f, 0.0f, 0.0f);
        }
    prim.indices = {0, 1, 3, 0, 3, 2};
    prim.material = 0;
    m.meshes.push_back({"arm", {prim}});
    m.materials.push_back({});
    m.materials.back().doubleSided = true;
    m.nodes.resize(1 + bones.size());
    m.nodes[0].name = "mesh";
    m.nodes[0].mesh = 0;
    m.nodes[0].skin = 0;
    as::SkinData skin;
    for (std::size_t b = 0; b < bones.size(); ++b)
    {
        m.nodes[1 + b].name = bones[b];
        if (b > 0)
        {
            m.nodes[1 + b].parent = static_cast<int>(b);
            m.nodes[1 + b].translation = Vec3(0.0f, 0.75f, 0.0f);
            m.nodes[b].children.push_back(static_cast<int>(1 + b));
        }
        skin.joints.push_back(static_cast<int>(1 + b));
        skin.inverseBindMatrices.push_back(glm::translate(Mat4(1.0f), Vec3(0.0f, -0.75f * static_cast<float>(b), 0.0f)));
    }
    m.skins.push_back(skin);
    m.animations = std::move(clips);
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

// Cas (b) : autre squelette (« a » > « b »), ses propres « bend » et « twist » de deux secondes (mêmes angles au même temps
// normalisé que ceux du modèle).
as::Model ownClipsArm()
{
    as::AnimationData bend = tests::clip39("bend", 2, Vec3(0, 0, 1), kBendAngle);
    as::AnimationData twist = tests::clip39("twist", 1, Vec3(0, 1, 0), kTwistAngle);
    for (as::AnimationData *clip : {&bend, &twist})
    {
        clip->duration = 2.0f;
        for (float &t : clip->channels[0].times)
            t *= 2.0f;
    }
    return reducedArm({"a", "b"}, {bend, twist});
}

struct StepsLod
{
    std::function<void(Scene &)> start;
    std::function<void(Scene &)> desync;
};

struct ProbeLod : Scene
{
    void start() override
    {
        if (data<StepsLod>().start)
            data<StepsLod>().start(*this);
    }
    void desyncStart() override
    {
        if (data<StepsLod>().desync)
            data<StepsLod>().desync(*this);
    }
    using Scene::ambientLight;
    using Scene::animation;
    using Scene::animationTime;
    using Scene::app;
    using Scene::model;
    using Scene::placeCamera;
    using Scene::play;
    using Scene::playWhile;
    using Scene::ready;
    using Scene::setDefaultAnimation;
    using Scene::setLod;
};

app::ApplicationSettings settingsLod(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "anim-07 test";
    s.width = 96;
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

struct DrivenLod
{
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit DrivenLod(rhi::Backend backend) : game(settingsLod(backend, &clock), 0, nullptr, GameBuild::Debug)
    {
        game.addScene<ProbeLod>("probe");
    }
    ~DrivenLod() { game.detach(); }
    DrivenLod(const DrivenLod &) = delete;
    DrivenLod &operator=(const DrivenLod &) = delete;

    StepsLod &steps() { return game.data<StepsLod>(); }
    ProbeLod &scene() { return *static_cast<ProbeLod *>(game.scene()); }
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
    const an::AnimatedModel *player(Entity entity)
    {
        const app::AnimatedModelComponent *model = std::as_const(application->world()).get(entity, application->components().animatedModel);
        return model != nullptr ? application->animatedModel(model->model) : nullptr;
    }
    // Le niveau montré, reconnu à son nombre de nœuds (le bras du modèle en a 3).
    std::size_t shownNodes(Entity entity)
    {
        const an::AnimatedModel *shown = player(entity);
        return shown != nullptr ? shown->model().nodes.size() : 0;
    }
    std::vector<std::uint8_t> picture()
    {
        auto image = application->readOutput();
        REQUIRE(image.has_value());
        return image->rgba;
    }
};

constexpr float kFrame = 1.0f / 60.0f;

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("ANIM-07 (a) setLod with a level without clips and fewer bones: chosen by distance, same clip, same time across the change")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            DrivenLod d(backend);
            Entity arm{};
            d.steps().start = [&](Scene &scene)
            {
                ProbeLod &s = static_cast<ProbeLod &>(scene);
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                s.ambientLight(1.0f);
                arm = s.model(makeArm39(), {.position = {0.0f, 0.0f, -5.0f}});
                CHECK(arm.setLod({{mesh(reducedArm({"shoulder"})), 2.0f}}).exists()); // l'écriture des modèles fixes
                CHECK(s.play(arm, "twist").loop());
            };
            d.start();
            ProbeLod &s = d.scene();
            d.frames(20);
            REQUIRE(d.shownNodes(arm) == 2); // 5 m : le niveau
            const an::AnimatedModel *level = d.player(arm);
            CHECK(level->current() == "twist");
            const float far = level->currentTime();
            CHECK(far > 0.25f);
            CHECK(angleOf(level->pose().nodes[1].rotation) == doctest::Approx(kTwistAngle * far).epsilon(0.02));
            CHECK(s.animationTime(arm) == doctest::Approx(far));

            s.placeCamera({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, -1.0f}); // 1 m : le modèle
            d.frames(1);
            REQUIRE(d.shownNodes(arm) == 3);
            const an::AnimatedModel *own = d.player(arm);
            CHECK(own->current() == "twist");
            CHECK(own->currentTime() == doctest::Approx(far + kFrame).epsilon(0.01));
            CHECK(angleOf(own->pose().nodes[1].rotation) == doctest::Approx(kTwistAngle * own->currentTime()).epsilon(0.02));

            s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}); // le niveau, sans saut
            d.frames(1);
            REQUIRE(d.shownNodes(arm) == 2);
            CHECK(d.player(arm)->currentTime() == doctest::Approx(far + 2.0f * kFrame).epsilon(0.01));

            // `play` d'un clip qui n'anime que l'os absent du niveau (le coude) : accepté, il joue (pas de saut au retour).
            CHECK(s.play(arm, "bend").loop());
            d.frames(6);
            CHECK(d.player(arm)->current() == "bend");
            CHECK(s.animation(arm) == "bend");
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("ANIM-07 (b) setLod with a level with its own clips of another length: same normalized time, one onEnd at the same moment")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            DrivenLod d(backend);
            Entity arm{};
            int ended = 0;
            d.steps().start = [&](Scene &scene)
            {
                ProbeLod &s = static_cast<ProbeLod &>(scene);
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                s.ambientLight(1.0f);
                arm = s.model(makeArm39(), {.position = {0.0f, 0.0f, -5.0f}});
                CHECK(s.setLod(arm, {{mesh(ownClipsArm()), 2.0f}}));
                CHECK(s.play(arm, "bend").onEnd([&ended] { ++ended; }));
            };
            d.start();
            ProbeLod &s = d.scene();
            d.frames(30);
            REQUIRE(d.shownNodes(arm) == 3); // « mesh », « a », « b »
            const an::AnimatedModel *level = d.player(arm);
            REQUIRE(level->model().nodes[1].name == "a");
            REQUIRE(level->clipIndex("bend") >= 0);
            CHECK(level->clips()[static_cast<std::size_t>(level->clipIndex("bend"))].duration() == doctest::Approx(1.0f));
            const float far = level->currentTime();
            CHECK(far == doctest::Approx(30.0f * kFrame).epsilon(0.05));
            CHECK(angleOf(level->pose().nodes[2].rotation) == doctest::Approx(kBendAngle * far).epsilon(0.02));

            s.placeCamera({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, -1.0f});
            d.frames(1);
            REQUIRE(d.player(arm)->model().nodes[1].name == "shoulder");
            CHECK(d.player(arm)->currentTime() == doctest::Approx(far + kFrame).epsilon(0.01));
            CHECK(angleOf(d.player(arm)->pose().nodes[2].rotation) == doctest::Approx(kBendAngle * (far + kFrame)).epsilon(0.02));

            s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}); // la fin vient sur le niveau, à 1 s comme sur le modèle
            d.frames(25);                                           // 56 images : 0,93 s
            CHECK(ended == 0);
            CHECK_FALSE(d.player(arm)->finished());
            d.frames(6); // 62 images : 1,03 s
            CHECK(d.player(arm)->finished());
            CHECK(ended == 1);
            s.placeCamera({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, -1.0f});
            d.frames(3);
            CHECK(d.player(arm)->finished()); // le modèle, à sa fin aussi, sans second onEnd
            CHECK(ended == 1);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("ANIM-07 the default animation and playWhile go on across a change of level")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            DrivenLod d(backend);
            Entity arm{};
            bool bending = false;
            d.steps().start = [&](Scene &scene)
            {
                ProbeLod &s = static_cast<ProbeLod &>(scene);
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                arm = s.model(makeArm39(), {.position = {0.0f, 0.0f, -5.0f}});
                CHECK(s.setLod(arm, {{mesh(reducedArm({"shoulder", "elbow"})), 2.0f}}));
                CHECK(s.setDefaultAnimation(arm, "twist"));
                (void)s.playWhile(arm, "bend", [&bending] { return bending; });
            };
            d.start();
            ProbeLod &s = d.scene();
            d.frames(12);
            REQUIRE(d.shownNodes(arm) == 3);
            REQUIRE(d.player(arm)->model().nodes[1].name == "shoulder"); // le niveau (un seul segment)
            CHECK(d.player(arm)->model().meshes[0].primitives[0].positions.size() == 4);
            CHECK(d.player(arm)->current() == "twist");
            const float twist = d.player(arm)->currentTime();
            s.placeCamera({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, -1.0f});
            d.frames(1);
            CHECK(d.player(arm)->model().meshes[0].primitives[0].positions.size() == 8); // le modèle
            CHECK(d.player(arm)->current() == "twist");
            CHECK(d.player(arm)->currentTime() == doctest::Approx(twist + kFrame).epsilon(0.02));

            bending = true; // la règle joue « bend » ; au niveau, le même clip
            d.frames(3);
            CHECK(s.animation(arm) == "bend");
            s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
            d.frames(10);
            CHECK(d.player(arm)->model().meshes[0].primitives[0].positions.size() == 4);
            CHECK(d.player(arm)->current() == "bend");
            CHECK(angleOf(d.player(arm)->pose().nodes[2].rotation) ==
                  doctest::Approx(kBendAngle * d.player(arm)->currentTime()).epsilon(0.03));
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("ANIM-07 a level that can play the clips neither way is refused when setLod is called, with the bones and clips at fault")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            DrivenLod d(backend);
            Entity arm{}, plate{};
            const std::size_t before = saidLod("is refused, it cannot play the animations of the model");
            const std::size_t hand = saidLod("'hand'");
            d.steps().start = [&](Scene &scene)
            {
                ProbeLod &s = static_cast<ProbeLod &>(scene);
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                arm = s.model(makeArm39(), {.position = {0.0f, 0.0f, -5.0f}});
                CHECK(s.setLod(arm, {{mesh(reducedArm({"shoulder"})), 2.0f}}));
                // Un os que le modèle n'a pas : refusé, les niveaux d'avant restent.
                CHECK_FALSE(s.setLod(arm, {{mesh(reducedArm({"shoulder"})), 2.0f}, {mesh(reducedArm({"shoulder", "hand"})), 4.0f}}));
                // Ses propres clips, mais pas tous les noms, sur un autre squelette : refusé.
                CHECK_FALSE(s.setLod(arm, {{mesh(reducedArm({"a", "b"}, {tests::clip39("bend", 2, Vec3(0, 0, 1), 1.0f)})), 2.0f}}));
                // Un modèle sans animation garde des niveaux de toute forme.
                as::Model still = reducedArm({"x"});
                plate = s.model(std::move(still), {.position = {1.0f, 0.0f, -5.0f}});
                CHECK(s.setLod(plate, {{mesh(reducedArm({"y", "z"})), 2.0f}}));
            };
            d.start();
            d.frames(2);
            CHECK(saidLod("is refused, it cannot play the animations of the model") == before + 2);
            CHECK(saidLod("'hand'") > hand);
            CHECK(saidLod("the clips 'twist' of the model") >= 1);
            REQUIRE(d.shownNodes(arm) == 2); // le niveau d'avant : « mesh », « shoulder »
            CHECK(d.player(arm)->model().nodes[1].name == "shoulder");
            CHECK(d.player(plate)->model().nodes[1].name == "y");
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("ANIM-07 setLod on a model that waits for its file (desyncStart): kept (true), checked on arrival, the refusal is in the log "
              "(review of #167)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            DrivenLod d(backend);
            tests::TempDir directory{"anim07"};
            const std::string file = (directory.path / "arm39.gltf").string();
            REQUIRE(orosmo::assets::saveGltf(makeArm39(), file).has_value());
            Entity late{}, kept{};
            bool asked = false, keptAsked = false;
            const std::size_t before = saidLod("is refused, it cannot play the animations of the model");
            d.steps().start = [&](Scene &scene) { static_cast<ProbeLod &>(scene).placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}); };
            d.steps().desync = [&](Scene &scene)
            {
                ProbeLod &s = static_cast<ProbeLod &>(scene);
                late = s.model(file, {.position = {0.0f, 0.0f, -5.0f}});
                asked = s.setLod(late, {{mesh(reducedArm({"shoulder", "hand"})), 2.0f}}); // « hand » : pas un os du modèle
                kept = s.model(file, {.position = {1.0f, 0.0f, -5.0f}});
                keptAsked = s.setLod(kept, {{mesh(reducedArm({"shoulder"})), 2.0f}});
            };
            d.game.setPrepareBudget(0.0f); // un pas par image : la lecture dure plusieurs images
            d.start();
            ProbeLod &s = d.scene();
            CHECK(asked); // gardé : rien à vérifier tant que le modèle n'est pas là
            CHECK(keptAsked);
            CHECK(saidLod("is refused, it cannot play the animations of the model") == before);
            for (int i = 0; i < 3000 && !(s.ready(late) && s.ready(kept)) && d.game.error().empty(); ++i)
                d.frames();
            REQUIRE(s.ready(late));
            REQUIRE(s.ready(kept));
            d.frames(2);
            CHECK(saidLod("is refused, it cannot play the animations of the model") == before + 1);
            CHECK(d.shownNodes(late) == 3); // 5 m, mais aucun niveau : le modèle
            CHECK(d.shownNodes(kept) == 2); // le niveau accepté à l'arrivée
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("ANIM-07 an animated model whose levels are not shown draws the same bytes as without levels")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            std::vector<std::vector<std::uint8_t>> pictures;
            for (const bool levels : {false, true})
            {
                DrivenLod d(backend);
                d.steps().start = [levels](Scene &scene)
                {
                    ProbeLod &s = static_cast<ProbeLod &>(scene);
                    s.placeCamera({0.0f, 0.8f, 3.0f}, {0.0f, 0.8f, 0.0f});
                    s.ambientLight(1.0f);
                    const Entity arm = s.model(makeArm39());
                    if (levels)
                        CHECK(s.setLod(arm, {{mesh(reducedArm({"shoulder"})), 50.0f}, {mesh(ownClipsArm()), 80.0f}}));
                    CHECK(s.play(arm, "bend").loop());
                };
                d.start();
                d.frames(24);
                pictures.push_back(d.picture());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            REQUIRE(pictures[0].size() == pictures[1].size());
            CHECK(pictures[0] == pictures[1]);
            std::size_t lit = 0;
            for (std::size_t i = 0; i < pictures[0].size(); i += 4)
                lit += pictures[0][i] > 0 ? 1u : 0u;
            CHECK(lit > 50);
        }
    }
}
