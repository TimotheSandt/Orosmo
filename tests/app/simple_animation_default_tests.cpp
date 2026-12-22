// API-41 : animation par défaut (couche 0), fin de clip réglable (`AnimationEndPose`), `playWhile` (règles à condition).
// Numéros des couches : 0 l'animation par défaut (en boucle), 1 `play` (corps entier ; met la couche 0 en pause, qui reprend
// là où elle était, avec le fondu du `play`), 2 et plus `playOn` / `playOver`.
// Reprise au même temps, fondu de retour, `loop` qui garde la pause, `stopAnimation` / `stopAnimations`, `playOn` qui continue
// sur la couche 0, retrait de l'animation par défaut, réglage de fin (objet, groupe), `desyncStart` ; `playWhile` : priorité
// (déclarée en second mais plus haute, égalité, changement en cours de jeu), fondu direct entre deux règles, `play` explicite qui
// l'emporte puis règles réévaluées à sa fin, objet inactif, objet détruit, `stop()`.
// GPU (headless) : OpenGL et Vulkan. Harnais en `GameBuild::Debug`.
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

#include <chrono>
#include <fstream>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace an = orosmo::anim;
namespace rhi = orosmo::rhi;
using tests::makeArm39;

namespace
{

// Le bras de l'API-39, avec un troisième clip d'une seconde (« wave » : l'épaule autour de X).
orosmo::assets::Model makeArm41()
{
    orosmo::assets::Model m = makeArm39();
    m.animations.push_back(tests::clip39("wave", 1, orosmo::core::Vec3(1, 0, 0), 0.5f));
    return m;
}

std::size_t said41(const std::string &text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}

struct Steps41
{
    std::function<void(Scene &)> start;
    std::function<void(Scene &)> desync;
};

struct Probe41 : Scene
{
    void start() override
    {
        if (data<Steps41>().start)
            data<Steps41>().start(*this);
    }
    void desyncStart() override
    {
        if (data<Steps41>().desync)
            data<Steps41>().desync(*this);
    }
    using Scene::animation;
    using Scene::animationEndPoseOf;
    using Scene::defaultAnimation;
    using Scene::destroy;
    using Scene::group;
    using Scene::model;
    using Scene::object;
    using Scene::placeCamera;
    using Scene::play;
    using Scene::playOn;
    using Scene::playWhile;
    using Scene::ready;
    using Scene::setActive;
    using Scene::setAnimationEndPose;
    using Scene::setDefaultAnimation;
    using Scene::stopAnimation;
    using Scene::stopAnimations;
};

app::ApplicationSettings settings41(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-41 test";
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

struct Driven41
{
    tests::TempDir directory{"api41"};
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    explicit Driven41(rhi::Backend backend) : game(settings41(backend, &clock), 0, nullptr, GameBuild::Debug)
    {
        game.addScene<Probe41>("probe");
    }
    ~Driven41() { game.detach(); }
    Driven41(const Driven41 &) = delete;
    Driven41 &operator=(const Driven41 &) = delete;

    Steps41 &steps() { return game.data<Steps41>(); }
    Probe41 &scene() { return *static_cast<Probe41 *>(game.scene()); }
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
    // Images une à une jusqu'à ce que `done` soit vrai (au plus `limit`) ; le nombre d'images faites.
    int until(const std::function<bool()> &done, int limit = 200)
    {
        int count = 0;
        while (!done() && count < limit)
        {
            frames();
            ++count;
        }
        return count;
    }
};

constexpr float kFrame = 1.0f / 60.0f;

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE(
        "API-41 default animation: play pauses it, it goes on at the same time with the fade of the play ; loop keeps it paused ; stops")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven41 d(backend);
            Entity arm{}, box{};
            d.steps().start = [&](Scene &scene)
            {
                Probe41 &s = static_cast<Probe41 &>(scene);
                s.placeCamera({0, 1, 4}, {0, 1, 0});
                arm = s.model(makeArm41());
                box = s.model(makeArm41());
                CHECK(s.setDefaultAnimation(arm, "twist", 0.3f));
            };
            d.start();
            Probe41 &s = d.scene();
            const an::AnimatedModel *p = d.player(arm);
            REQUIRE(p != nullptr);
            CHECK(s.defaultAnimation(arm) == "twist");
            CHECK(s.animation(arm) == "twist");
            CHECK(s.animation(arm, 0) == "twist");
            CHECK(s.animation(arm, 1).empty());
            CHECK(p->playOptions().loop == an::LoopMode::kLoop);
            CHECK_FALSE(s.setDefaultAnimation(arm, "nope"));
            CHECK(s.defaultAnimation(arm) == "twist");
            CHECK(s.setDefaultAnimation(arm, "twist", 1.0f)); // the same : nothing changes
            d.frames(30);
            const float paused = p->currentTime();
            CHECK(paused == doctest::Approx(0.5f).epsilon(0.05));

            // play : layer 1 ; the default animation is paused where it is. At the end : back where it was, with the fade of play.
            std::vector<AnimationEnd> whys;
            REQUIRE(s.play(arm, "bend", 0.2f).speed(2.0f).onEnd([&whys](AnimationEnd why) { whys.push_back(why); }));
            CHECK(s.animation(arm) == "bend");
            CHECK(s.animation(arm, 0) == "twist"); // paused under it
            CHECK(s.animation(arm, 1) == "bend");
            CHECK(d.until([&] { return p->current() == "twist"; }) < 40);
            CHECK(whys == std::vector<AnimationEnd>{AnimationEnd::Finished});
            CHECK(std::abs(p->currentTime() - paused) <= 1.5f * kFrame); // where it was (and the picture of the return)
            CHECK(p->inTransition());
            CHECK(p->playback().from == "bend");
            CHECK(p->playback().fadeDuration == doctest::Approx(0.2f));
            CHECK(p->playOptions().loop == an::LoopMode::kLoop);
            CHECK(s.animation(arm, 1).empty());

            // play(...).loop() never ends : the default animation stays paused until a stop.
            d.frames(6);
            const float second = p->currentTime();
            s.play(arm, "wave").loop();
            d.frames(150);
            CHECK(s.animation(arm) == "wave");
            CHECK(s.stopAnimation(arm, "wave", 0.1f));
            CHECK(p->current() == "twist");
            CHECK(std::abs(p->currentTime() - second) <= 0.5f * kFrame);
            CHECK(p->playback().fadeDuration == doctest::Approx(0.1f));

            // playOn during a play : it stays over, and goes on over the default animation when the play ends.
            s.play(arm, "bend").speed(4.0f);
            REQUIRE(s.playOn(arm, "wave").loop());
            CHECK(p->layers() == std::vector<int>{2});
            CHECK(d.until([&] { return p->current() == "twist"; }) < 30);
            CHECK(p->layers() == std::vector<int>{2});
            CHECK(s.animation(arm, 2) == "wave");

            // stopAnimations : everything but the default animation, which goes on ; with only it : false.
            s.play(arm, "bend").loop();
            CHECK(s.stopAnimations(arm, 0.2f));
            CHECK(p->layers().empty());
            CHECK(p->current() == "twist");
            CHECK(s.defaultAnimation(arm) == "twist");
            CHECK_FALSE(s.stopAnimations(arm));
            d.frames(15);

            // Removed : by "" (fades to rest), or stopped by its name.
            CHECK(s.setDefaultAnimation(arm, "", 0.1f));
            CHECK(s.defaultAnimation(arm).empty());
            CHECK(p->current().empty());
            CHECK_FALSE(s.setDefaultAnimation(arm, ""));
            CHECK(s.setDefaultAnimation(arm, "bend"));
            CHECK(s.stopAnimation(arm, "bend"));
            CHECK(s.defaultAnimation(arm).empty());
            CHECK(s.animation(arm).empty());

            // Set while a play holds its last pose (no default animation then) : it takes its place.
            const an::AnimatedModel *q = d.player(box);
            REQUIRE(q != nullptr);
            s.play(box, "bend").speed(4.0f);
            d.frames(20);
            CHECK(q->finished());
            CHECK(s.animation(box) == "bend");
            CHECK(s.setDefaultAnimation(box, "twist"));
            CHECK(q->current() == "twist");
            CHECK(s.animation(box, 1).empty());
            // Set while a play runs : it waits under it, from its start.
            s.play(box, "wave").speed(2.0f);
            CHECK(s.setDefaultAnimation(box, "bend"));
            CHECK(q->current() == "wave");
            CHECK(d.until([&] { return q->current() == "bend"; }) < 40);
            CHECK(q->currentTime() <= 1.5f * kFrame);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "API-41 the end of a clip without a default animation : HoldLastPose by default, RestPose said once (object, group, file wins)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven41 d(backend);
            Entity held{}, rest{}, grouped{}, own{};
            d.steps().start = [&](Scene &scene)
            {
                Probe41 &s = static_cast<Probe41 &>(scene);
                held = s.model(makeArm41());
                rest = s.model(makeArm41()).setAnimationEndPose(AnimationEndPose::RestPose);
                const Group g = s.group("g");
                grouped = g.model(makeArm41());
                own = g.model(makeArm41()).setAnimationEndPose(AnimationEndPose::HoldLastPose);
                g.setAnimationEndPose(AnimationEndPose::RestPose);
            };
            d.start();
            Probe41 &s = d.scene();
            CHECK(held.animationEndPose() == AnimationEndPose::HoldLastPose);
            CHECK(rest.animationEndPose() == AnimationEndPose::RestPose);
            CHECK(grouped.animationEndPose() == AnimationEndPose::RestPose);
            CHECK(own.animationEndPose() == AnimationEndPose::HoldLastPose); // its own choice wins over its group
            int ends = 0;
            for (const Entity e : {held, rest, grouped, own})
                s.play(e, "bend", 0.1f).speed(4.0f).onEnd([&ends] { ++ends; });
            d.frames(20);
            CHECK(ends == 4);
            d.frames(10); // the fade to rest (0.1 s)
            for (const Entity e : {held, own})
            {
                CHECK(s.animation(e) == "bend");
                CHECK(d.player(e)->finished());
                CHECK(std::abs(d.player(e)->pose().nodes[2].rotation.w) < 0.9f); // the elbow stays bent
            }
            for (const Entity e : {rest, grouped})
            {
                CHECK(s.animation(e).empty());
                CHECK_FALSE(d.player(e)->inTransition());
                CHECK(std::abs(d.player(e)->pose().nodes[2].rotation.w) == doctest::Approx(1.0f)); // rest
            }
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-41 setDefaultAnimation asked before the model arrives (desyncStart) is made on arrival")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven41 d(backend);
            const std::string file = (d.directory.path / "arm41.gltf").string();
            REQUIRE(orosmo::assets::saveGltf(makeArm41(), file).has_value());
            Entity late{};
            std::string asked;
            d.steps().desync = [&](Scene &scene)
            {
                Probe41 &s = static_cast<Probe41 &>(scene);
                late = s.model(file);
                CHECK(s.setDefaultAnimation(late, "wave", 0.2f));
                asked = s.animation(late);
            };
            d.game.setPrepareBudget(0.0f);
            d.start();
            Probe41 &s = d.scene();
            CHECK(asked == "wave");
            for (int i = 0; i < 3000 && !s.ready(late) && d.game.error().empty(); ++i)
                d.frames();
            REQUIRE(s.ready(late));
            const an::AnimatedModel *p = d.player(late);
            REQUIRE(p != nullptr);
            CHECK(p->current() == "wave");
            CHECK(p->playOptions().loop == an::LoopMode::kLoop);
            CHECK(s.defaultAnimation(late) == "wave");
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-41 *.object.json : defaultAnimation (with its fade) and animationEndPose")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven41 d(backend);
            REQUIRE(orosmo::assets::saveGltf(makeArm41(), (d.directory.path / "arm41.gltf").string()).has_value());
            std::ofstream(d.directory.path / "arm.object.json")
                << R"({"version":1,"mesh":"arm41.gltf","defaultAnimation":"wave","defaultAnimationFade":0.2,"animationEndPose":"rest"})";
            std::ofstream(d.directory.path / "plain.object.json") << R"({"version":1,"mesh":"arm41.gltf"})";
            d.game.setAssetDirectory(d.directory.path).setAssetFiles(AssetFiles::Sources);
            Entity arm{}, plain{};
            d.steps().start = [&](Scene &scene)
            {
                Probe41 &s = static_cast<Probe41 &>(scene);
                arm = s.object("arm");
                plain = s.object("plain");
            };
            d.start();
            Probe41 &s = d.scene();
            REQUIRE(d.player(arm) != nullptr);
            CHECK(s.defaultAnimation(arm) == "wave");
            CHECK(d.player(arm)->current() == "wave");
            CHECK(arm.animationEndPose() == AnimationEndPose::RestPose);
            CHECK(s.defaultAnimation(plain).empty());
            CHECK(plain.animationEndPose() == AnimationEndPose::HoldLastPose);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "API-41 playWhile: the highest priority wins, the first declared between equals, priority changed while playing ; then the default")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven41 d(backend);
            Entity arm{};
            bool walk = false, run = false;
            int askedWalk = 0, askedRun = 0;
            PlayRule walking, running;
            d.steps().start = [&](Scene &scene)
            {
                Probe41 &s = static_cast<Probe41 &>(scene);
                arm = s.model(makeArm41());
                s.setDefaultAnimation(arm, "twist");
                walking = s.playWhile(
                    arm, "bend",
                    [&]
                    {
                        ++askedWalk;
                        return walk;
                    },
                    0.2f);
                running = s.playWhile(
                               arm, "wave",
                               [&]
                               {
                                   ++askedRun;
                                   return run;
                               },
                               0.1f)
                              .priority(1); // declared second, higher
            };
            d.start();
            Probe41 &s = d.scene();
            const an::AnimatedModel *p = d.player(arm);
            REQUIRE(p != nullptr);
            REQUIRE(walking);
            REQUIRE(running);
            d.frames(1);
            CHECK(askedRun >= 1); // both false : both asked, each picture
            CHECK(askedWalk == askedRun);
            CHECK(s.animation(arm) == "twist");

            d.frames(29);
            const float paused = p->currentTime();
            walk = run = true;
            d.frames(1);
            CHECK(s.animation(arm) == "wave"); // declared second, but of a higher priority
            CHECK(running.playing());
            CHECK_FALSE(walking.playing());
            CHECK(p->playOptions().loop == an::LoopMode::kLoop);
            const int walkBefore = askedWalk;
            d.frames(3);
            CHECK(askedWalk == walkBefore); // a true condition of a higher priority : the others are not asked

            // Equal priorities : the first declared wins ; a direct fade between the two clips (the fade of the new rule).
            running.priority(0);
            CHECK(s.animation(arm) == "wave"); // taken at the next picture
            d.frames(1);
            CHECK(s.animation(arm) == "bend");
            CHECK(walking.playing());
            CHECK(p->inTransition());
            CHECK(p->playback().from == "wave");
            CHECK(p->playback().fadeDuration == doctest::Approx(0.2f));
            running.priority(5);
            d.frames(1);
            CHECK(s.animation(arm) == "wave");

            // No condition true : the clip stops (its fade), the default animation goes on where it was.
            walk = run = false;
            d.frames(1);
            CHECK(p->current() == "twist");
            CHECK(std::abs(p->currentTime() - paused) <= 1.5f * kFrame);
            CHECK(p->playback().fadeDuration == doctest::Approx(0.1f));
            CHECK_FALSE(running.playing());
            CHECK(running); // still there

            // stop() : the rule is gone ; its clip, if it played, stops at the next picture.
            run = true;
            d.frames(1);
            CHECK(s.animation(arm) == "wave");
            running.stop();
            CHECK_FALSE(running);
            CHECK_FALSE(running.playing());
            d.frames(1);
            CHECK(s.animation(arm) == "twist");
            running.priority(3).speed(2.0f); // nothing (no message needed)
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-41 playWhile: an explicit play wins while it plays, the rules are asked again at its end ; inactive : not asked ; "
              "destroyed : gone")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven41 d(backend);
            Entity arm{};
            bool walk = true;
            int asked = 0;
            PlayRule walking;
            d.steps().start = [&](Scene &scene)
            {
                Probe41 &s = static_cast<Probe41 &>(scene);
                arm = s.model(makeArm41());
                s.setDefaultAnimation(arm, "twist");
                walking = s.playWhile(
                               arm, "bend",
                               [&]
                               {
                                   ++asked;
                                   return walk;
                               },
                               0.1f)
                              .speed(0.5f);
            };
            d.start();
            Probe41 &s = d.scene();
            const an::AnimatedModel *p = d.player(arm);
            REQUIRE(p != nullptr);
            d.frames(1); // asked after update
            CHECK(s.animation(arm) == "bend");
            CHECK(p->playOptions().speed == 0.5f);
            walking.speed(1.0f); // now too
            CHECK(p->playOptions().speed == 1.0f);

            // An explicit play : the rules are not asked while it plays ; at its end, the rule (still true) takes over, never
            // the default animation.
            REQUIRE(s.play(arm, "wave", 0.1f).speed(2.0f));
            const int before = asked;
            bool sawDefault = false;
            const int pictures = d.until(
                [&]
                {
                    sawDefault = sawDefault || s.animation(arm) == "twist";
                    return s.animation(arm) == "bend";
                });
            CHECK(pictures >= 28);
            CHECK(pictures < 40);
            CHECK_FALSE(sawDefault);
            CHECK(asked == before + 1); // asked once : at the end of the play
            CHECK(p->playback().from == "wave");

            // An explicit loop wins until it is stopped.
            s.play(arm, "wave").loop();
            d.frames(5);
            CHECK(asked == before + 1);
            CHECK(s.stopAnimation(arm, "wave"));
            CHECK(s.animation(arm) == "twist"); // the default animation, until the rules are asked
            d.frames(1);
            CHECK(s.animation(arm) == "bend");

            // Inactive : not asked ; active again : asked.
            const int seen = asked;
            s.setActive(arm, false);
            d.frames(5);
            CHECK(asked == seen);
            s.setActive(arm, true);
            d.frames(1);
            CHECK(asked == seen + 1);

            // Refused : no condition, no clip, not a model.
            const std::size_t noCondition = said41("no condition");
            CHECK_FALSE(s.playWhile(arm, "bend", {}));
            CHECK(said41("no condition") == noCondition + 1);
            CHECK_FALSE(s.playWhile(arm, "nope", [] { return true; }));
            CHECK_FALSE(s.playWhile(Entity{}, "bend", [] { return true; }));

            // Destroyed : the rule is gone, never asked again.
            s.destroy(arm);
            CHECK_FALSE(walking);
            CHECK_FALSE(walking.playing());
            const int last = asked;
            d.frames(3);
            CHECK(asked == last);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
