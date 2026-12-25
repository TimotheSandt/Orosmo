// API-39 (lot 1) : animation d'un modèle dans l'API simple. `play` (une fois par défaut, rupture : il bouclait) rend une
// `Animation` réglée par appels chaînés (`loop`, `speed`, `onEnd`) appliqués ensemble dans la même image ; le fondu est un
// argument (`play(e, clip, 0.2f)`) ; `if (!play(...))` reste.
// Fondu (pose entre les deux clips), fin d'un clip joué une fois (`onEnd` une fois, pas après `stopAnimation`, pas après un
// changement de scène ; `Stopped` pour la forme à deux cas), arrêt par nom (un nom qui ne joue pas : rien, un message en
// debug) et `stopAnimations`, `animation`, `animationTime`, pause, modèle arrivé après `desyncStart`, niveaux de détail en phase (fondu et
// fin). Lot 2 (couches) : `playOn` (os du clip, `.bones`), `playOver` (additif, poids), plus petite couche libre, `.layer(n)`, `play` qui
// arrête tout sauf `.keep(...)`, arrêt par nom sur toute couche, fin d'une couche (fondu de sortie, `onEnd`), chaîne dans
// n'importe quel ordre, os inconnu, pause, niveaux de détail et `desyncStart` avec des couches.
// API-41 : numéros des couches (0 l'animation par défaut, 1 `play`, 2 et plus `playOn` / `playOver`) : les tests du lot 2 suivent.
// GPU (headless) : OpenGL et Vulkan. Harnais en `GameBuild::Debug` (les messages de debug sont dits).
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
using tests::kBendAngle;
using tests::kTwistAngle;
using tests::makeArm39;

namespace
{

// Angle d'une rotation (radians).
float angleOf(const glm::quat &q) { return 2.0f * std::acos(std::min(1.0f, std::abs(q.w))); }

std::size_t said39(const std::string &text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}
struct Said39
{
    std::string text;
    std::size_t before = said39(text);
    std::size_t now() const { return said39(text) - before; }
};

// Ce que les scènes du test font, donné par le test.
struct Steps39
{
    std::function<void(Scene &)> start;
    std::function<void(Scene &)> desync;
};

struct Probe39 : Scene
{
    void start() override
    {
        if (data<Steps39>().start)
            data<Steps39>().start(*this);
    }
    void desyncStart() override
    {
        if (data<Steps39>().desync)
            data<Steps39>().desync(*this);
    }
    using Scene::ambientLight;
    using Scene::animation;
    using Scene::animationPaused;
    using Scene::animations;
    using Scene::animationTime;
    using Scene::app;
    using Scene::changeScene;
    using Scene::cube;
    using Scene::destroy;
    using Scene::model;
    using Scene::pauseAnimation;
    using Scene::placeCamera;
    using Scene::play;
    using Scene::playOn;
    using Scene::playOver;
    using Scene::ready;
    using Scene::resumeAnimation;
    using Scene::setLod;
    using Scene::stopAnimation;
    using Scene::stopAnimations;
};

app::ApplicationSettings settings39(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-39 test";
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

struct Driven39
{
    tests::TempDir directory{"api39"};
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;

    // Version de debug du jeu (les tests sont compilés avec NDEBUG : sans elle, le jeu serait une version finale).
    explicit Driven39(rhi::Backend backend) : game(settings39(backend, &clock), 0, nullptr, GameBuild::Debug)
    {
        game.addScene<Probe39>("probe").addScene<Probe39>("other");
    }
    ~Driven39() { game.detach(); }
    Driven39(const Driven39 &) = delete;
    Driven39 &operator=(const Driven39 &) = delete;

    Steps39 &steps() { return game.data<Steps39>(); }
    Probe39 &scene() { return *static_cast<Probe39 *>(game.scene()); }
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
    // Le lecteur du modèle dessiné pour un objet (lui-même, ou le niveau de détail montré).
    const an::AnimatedModel *player(Entity entity)
    {
        const app::AnimatedModelComponent *model = std::as_const(application->world()).get(entity, application->components().animatedModel);
        return model != nullptr ? application->animatedModel(model->model) : nullptr;
    }
    std::uint64_t shownHandle(Entity entity)
    {
        const app::AnimatedModelComponent *model = std::as_const(application->world()).get(entity, application->components().animatedModel);
        return model != nullptr ? (static_cast<std::uint64_t>(model->model.generation) << 32) | model->model.index : 0;
    }
};

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-39 fade (argument of play): a pose between the two clips, then the new one ; once by default ; if (!play(...))")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity arm{}, box{};
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                s.placeCamera({0, 1, 4}, {0, 1, 0});
                s.ambientLight(1.0f);
                arm = s.model(makeArm39());
                box = s.cube();
                REQUIRE(s.play(arm, "bend").loop().speed(0.5f)); // loops, half speed
            };
            d.start();
            Probe39 &s = d.scene();
            const an::AnimatedModel *player = d.player(arm);
            REQUIRE(player != nullptr);
            CHECK(player->playOptions().loop == an::LoopMode::kLoop);
            CHECK(player->playOptions().speed == 0.5f);
            d.frames(60); // 0.5 s of the clip
            const float bendTime = player->currentTime();
            CHECK(bendTime == doctest::Approx(0.5f).epsilon(0.05));

            // Unknown clip, not a model : false, logged, nothing changes.
            const Said39 noClip{"no clip named 'nope'"};
            CHECK_FALSE(s.play(arm, "nope"));
            CHECK(noClip.now() == 1);
            if (!s.play(box, "bend"))
                CHECK(s.animation(box).empty());
            CHECK(s.animation(arm) == "bend");

            // The fade : from bend (it goes on during the fade) to twist, in 0.5 s.
            const Animation twist = s.play(arm, "twist", 0.5f);
            CHECK(static_cast<bool>(twist));
            CHECK(s.animation(arm) == "twist");
            CHECK(player->inTransition());
            CHECK(player->blendWeight() == doctest::Approx(0.0f));
            CHECK(angleOf(player->pose().nodes[2].rotation) == doctest::Approx(kBendAngle * bendTime).epsilon(0.02)); // same picture : bend
            d.frames(15);                                                                                             // 0.25 s : half way
            CHECK(player->inTransition());
            CHECK(player->blendWeight() == doctest::Approx(0.5f).epsilon(0.05));
            const float elbow = angleOf(player->pose().nodes[2].rotation);    // bend fading out
            const float shoulder = angleOf(player->pose().nodes[1].rotation); // twist fading in
            CHECK(elbow > 0.1f);
            CHECK(elbow < kBendAngle * (bendTime + 0.125f) * 0.75f);
            CHECK(shoulder > 0.02f);
            CHECK(shoulder < kTwistAngle * 0.25f * 0.75f);
            d.frames(16);
            CHECK_FALSE(player->inTransition());
            CHECK(player->current() == "twist");
            CHECK(angleOf(player->pose().nodes[2].rotation) == doctest::Approx(0.0f).epsilon(0.001)); // bend gone
            CHECK(player->playOptions().loop == an::LoopMode::kOnce); // `play` : once (API-39 ; it looped before)
            CHECK(s.play(arm, "bend").loop());
            CHECK(player->playOptions().loop == an::LoopMode::kLoop);
            CHECK(s.play(arm, "bend", 1).loop().speed(2)); // ints : the fade, then the speed ; no ambiguity
            CHECK(player->inTransition());
            CHECK(player->playOptions().speed == 2.0f);
            CHECK(s.play(arm, "twist"));
            CHECK(player->playOptions().loop == an::LoopMode::kOnce);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "API-39 play once and onEnd: run once at the end, at most one picture after it ; never for a loop ; the chain in the same picture")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity arm{}, looping{};
            int ended = 0, loopEnded = 0;
            int endedAt = -1;
            int picture = 0;
            std::vector<AnimationEnd> whys;
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                arm = s.model(makeArm39());
                looping = s.model(makeArm39());
                // 0.5 s once (speed 2), then « twist » once, from the onEnd.
                Probe39 *self = &s;
                s.play(arm, "bend")
                    .speed(2.0f)
                    .onEnd(
                        [&ended, &endedAt, &picture, &arm, self]
                        {
                            ++ended;
                            endedAt = picture;
                            self->play(arm, "twist").onEnd([](AnimationEnd) {});
                        });
                s.play(looping, "bend")
                    .loop()
                    .speed(4.0f)
                    .onEnd(
                        [&loopEnded](AnimationEnd why)
                        {
                            ++loopEnded;
                            CHECK(why == AnimationEnd::Stopped);
                        });
            };
            d.start();
            Probe39 &s = d.scene();
            const an::AnimatedModel *player = d.player(arm);
            REQUIRE(player != nullptr);
            CHECK(player->playOptions().loop == an::LoopMode::kOnce); // set in the picture of play
            CHECK(player->playOptions().speed == 2.0f);
            for (picture = 1; picture <= 40; ++picture)
                d.frames();
            CHECK(ended == 1);
            // 0.5 s at 1/60 s a picture : the end is seen in picture 30 or 31, said at most one picture later.
            CHECK(endedAt >= 30);
            CHECK(endedAt <= 32);
            CHECK(s.animation(arm) == "twist");
            d.frames(120); // twist ends : its onEnd (empty form) ; bend not again
            CHECK(ended == 1);
            CHECK(loopEnded == 0);              // 2 s at speed 4 : 8 turns, never an end
            CHECK(s.animation(arm) == "twist"); // ended : its last pose is held
            CHECK(player->finished());

            // The second form : Finished once.
            s.play(arm, "bend").onEnd([&whys](AnimationEnd why) { whys.push_back(why); });
            d.frames(70);
            CHECK(whys == std::vector<AnimationEnd>{AnimationEnd::Finished});
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 stopAnimation by name: rest pose, at once or faded ; onEnd not run (Stopped for the second form) ; another name does "
              "nothing")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity first{}, second{};
            int finished = 0;
            std::vector<AnimationEnd> whys;
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                first = s.model(makeArm39());
                second = s.model(makeArm39());
                s.play(first, "bend").onEnd([&finished] { ++finished; });
                s.play(second, "bend").onEnd([&whys](AnimationEnd why) { whys.push_back(why); });
            };
            d.start();
            d.frames(20);
            Probe39 &s = d.scene();
            const an::AnimatedModel *one = d.player(first);
            const an::AnimatedModel *two = d.player(second);
            REQUIRE(one != nullptr);
            REQUIRE(two != nullptr);

            // A name that is not playing : nothing, said once in the debug build.
            const Said39 notPlaying{"stopAnimation: the model does not play \"twist\""};
            CHECK_FALSE(s.stopAnimation(first, "twist"));
            CHECK(notPlaying.now() == 1);
            CHECK(s.animation(first) == "bend");

            // At once : the rest pose in this picture.
            CHECK(s.stopAnimation(first, "bend"));
            CHECK(s.animation(first).empty());
            CHECK_FALSE(one->inTransition());
            CHECK(angleOf(one->pose().nodes[2].rotation) == doctest::Approx(0.0f));

            // Faded : still bent, less and less, then at rest.
            const float bent = angleOf(two->pose().nodes[2].rotation);
            CHECK(bent > 0.3f);
            CHECK(s.stopAnimation(second, "bend", 0.3f));
            CHECK(s.animation(second).empty());
            CHECK(two->inTransition());
            d.frames(9); // 0.15 s
            CHECK(angleOf(two->pose().nodes[2].rotation) > 0.1f);
            CHECK(angleOf(two->pose().nodes[2].rotation) < bent);
            d.frames(12);
            CHECK_FALSE(two->inTransition());
            CHECK(angleOf(two->pose().nodes[2].rotation) == doctest::Approx(0.0f));
            CHECK_FALSE(s.stopAnimation(second, "bend")); // already stopped

            d.frames(80); // past the end the clips would have had
            CHECK(finished == 0);
            CHECK(whys == std::vector<AnimationEnd>{AnimationEnd::Stopped});

            // Replaced by another play, or the model destroyed : Stopped too.
            whys.clear();
            s.play(second, "bend").onEnd([&whys](AnimationEnd why) { whys.push_back(why); });
            s.play(second, "twist");
            s.play(first, "twist").onEnd([&whys](AnimationEnd why) { whys.push_back(why); });
            s.destroy(first);
            d.frames(2);
            CHECK(whys == std::vector<AnimationEnd>{AnimationEnd::Stopped, AnimationEnd::Stopped});

            // stopAnimations : whatever plays, faded to the rest pose ; nothing played : false.
            whys.clear();
            s.play(second, "twist").loop().onEnd([&whys](AnimationEnd why) { whys.push_back(why); });
            d.frames(20);
            CHECK(angleOf(two->pose().nodes[1].rotation) > 0.1f);
            CHECK(s.stopAnimations(second, 0.2f));
            CHECK(s.animation(second).empty());
            CHECK_FALSE(s.stopAnimations(second));
            d.frames(15);
            CHECK(angleOf(two->pose().nodes[1].rotation) == doctest::Approx(0.0f));
            CHECK(whys == std::vector<AnimationEnd>{AnimationEnd::Stopped});
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "API-39 the settings of the chain apply together in the picture of play, whatever their order ; later, loop and speed in place")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity a{}, b{};
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                a = s.model(makeArm39());
                b = s.model(makeArm39());
                s.play(a, "bend").loop();
                s.play(b, "bend").loop();
            };
            d.start();
            d.frames(30);
            Probe39 &s = d.scene();
            const an::AnimatedModel *pa = d.player(a);
            const an::AnimatedModel *pb = d.player(b);
            REQUIRE(pa != nullptr);
            REQUIRE(pb != nullptr);
            // The same settings in two orders : the same play, the same pose after the picture.
            s.play(a, "twist", 0.4f).speed(2.0f).loop();
            s.play(b, "twist", 0.4f).loop().speed(2.0f);
            for (const an::AnimatedModel *p : {pa, pb})
            {
                CHECK(p->current() == "twist");
                CHECK(p->inTransition());
                CHECK(p->playOptions().loop == an::LoopMode::kLoop);
                CHECK(p->playOptions().speed == 2.0f);
                CHECK(p->currentTime() == 0.0f);
            }
            d.frames(12);
            CHECK(pa->blendWeight() == doctest::Approx(pb->blendWeight()));
            CHECK(pa->currentTime() == doctest::Approx(pb->currentTime()));
            CHECK((pa->pose().nodes[1].rotation == pb->pose().nodes[1].rotation));
            CHECK((pa->pose().nodes[2].rotation == pb->pose().nodes[2].rotation));
            // Later : `loop(false)` where it is (time kept), then it ends and holds.
            const Animation kept = s.play(a, "bend");
            d.frames(6);
            const float time = pa->currentTime();
            kept.loop(true);
            CHECK(pa->currentTime() == time);
            CHECK(pa->playOptions().loop == an::LoopMode::kLoop);
            kept.loop(false);
            d.frames(70);
            CHECK(pa->finished());
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 onEnd is dropped when the scene is left (never run after it)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            int ended = 0;
            bool made = false;
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                if (std::exchange(made, true))
                    return; // the scene « other » : nothing
                const Entity arm = s.model(makeArm39());
                s.play(arm, "bend").speed(2.0f).onEnd([&ended](AnimationEnd) { ++ended; });
            };
            d.start();
            d.frames(10);
            d.scene().changeScene("other");
            d.frames(60);
            CHECK(d.game.sceneName() == "other");
            CHECK(ended == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 animation(), animationTime(), pause and resume ; a setter later, or after another play")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity arm{};
            Animation kept;
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                arm = s.model(makeArm39());
                CHECK(s.animation(arm).empty());
                CHECK(s.animationTime(arm) == 0.0f);
                kept = s.play(arm, "bend").speed(0.5f);
            };
            d.start();
            Probe39 &s = d.scene();
            d.frames(30);
            CHECK(s.animation(arm) == "bend");
            CHECK(s.animationTime(arm) == doctest::Approx(0.25f).epsilon(0.05));
            s.pauseAnimation(arm);
            CHECK(s.animationPaused(arm));
            const float paused = s.animationTime(arm);
            d.frames(30);
            CHECK(s.animationTime(arm) == paused);
            s.resumeAnimation(arm);
            CHECK_FALSE(s.animationPaused(arm));
            d.frames(30);
            CHECK(s.animationTime(arm) == doctest::Approx(paused + 0.25f).epsilon(0.05));

            // Kept : `speed` still changes it, where it is.
            kept.speed(0.0f);
            const float still = s.animationTime(arm);
            d.frames(10);
            CHECK(s.animationTime(arm) == still);

            // `play` lifts a pause ; the old handle no longer changes anything (said in the debug build).
            s.pauseAnimation(arm);
            s.play(arm, "twist");
            CHECK_FALSE(s.animationPaused(arm));
            const Said39 replaced{"Animation::speed: this play of the model was replaced"};
            kept.speed(3.0f);
            CHECK(replaced.now() == 1);
            CHECK(d.player(arm)->playOptions().speed == 1.0f);
            d.frames(6);
            CHECK(s.animationTime(arm) == doctest::Approx(0.1f).epsilon(0.05));
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 desyncStart: play and its chain asked before the model arrives are made on arrival")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            const std::string file = (d.directory.path / "arm39.gltf").string();
            REQUIRE(orosmo::assets::saveGltf(makeArm39(), file).has_value());
            d.game.setPrepareBudget(0.0f); // one step a picture : the reading lasts several pictures
            Entity arm{}, stopped{};
            int ended = 0;
            std::string asked;
            d.steps().desync = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                arm = s.model(file);
                stopped = s.model(file);
                CHECK(static_cast<bool>(s.play(arm, "bend").speed(2.0f).onEnd([&ended] { ++ended; })));
                s.play(stopped, "twist");
                CHECK(s.stopAnimation(stopped, "twist")); // asked and stopped before the arrival : nothing plays
                asked = s.animation(arm);
            };
            d.start();
            Probe39 &s = d.scene();
            CHECK(asked == "bend");
            REQUIRE_FALSE(s.ready(arm));
            for (int i = 0; i < 3000 && !(s.ready(arm) && s.ready(stopped)) && d.game.error().empty(); ++i)
                d.frames();
            REQUIRE(s.ready(arm));
            REQUIRE(s.ready(stopped));
            const an::AnimatedModel *player = d.player(arm);
            REQUIRE(player != nullptr);
            CHECK(player->current() == "bend");
            CHECK(player->playOptions().loop == an::LoopMode::kOnce);
            CHECK(player->playOptions().speed == 2.0f);
            CHECK(s.animation(stopped).empty());
            d.frames(40);
            CHECK(ended == 1);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 levels of detail: the same clip, the fade and the end go on in step across a change of level")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity tree{};
            int ended = 0;
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                tree = s.model(makeArm39(), {.position = {0.0f, 0.0f, -5.0f}});
                CHECK(s.setLod(tree, {{mesh(makeArm39()), 2.0f}}));
                CHECK(s.play(tree, "bend").loop());
            };
            d.start();
            Probe39 &s = d.scene();
            d.frames(2);
            const std::uint64_t far = d.shownHandle(tree);
            d.frames(20);
            s.play(tree, "twist", 0.6f).onEnd([&ended] { ++ended; });
            d.frames(12); // 0.2 s into the fade, on the far level
            const an::AnimatedModel *level = d.player(tree);
            REQUIRE(level != nullptr);
            CHECK(level->inTransition());
            const float weight = level->blendWeight();
            CHECK(weight == doctest::Approx(1.0f / 3.0f).epsilon(0.1));

            s.placeCamera({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, -1.0f}); // 1 m : the model itself
            d.frames(1);
            REQUIRE(d.shownHandle(tree) != far);
            const an::AnimatedModel *own = d.player(tree);
            REQUIRE(own != nullptr);
            CHECK(own->current() == "twist");
            CHECK(own->inTransition()); // the fade goes on, it does not jump
            CHECK(own->blendWeight() > weight);
            CHECK(own->blendWeight() < weight + 0.1f);
            d.frames(30); // the fade ends on this level
            CHECK_FALSE(own->inTransition());

            s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}); // back to the far level, before the end
            d.frames(1);
            REQUIRE(d.shownHandle(tree) == far);
            CHECK(d.player(tree)->current() == "twist");
            CHECK(d.player(tree)->currentTime() == doctest::Approx(own->currentTime()).epsilon(0.05));
            d.frames(40); // the end comes on the far level : said once
            CHECK(ended == 1);
            CHECK(d.player(tree)->finished());
            s.placeCamera({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, -1.0f});
            d.frames(3);
            CHECK(d.player(tree)->finished()); // the model itself : at the end too, no second onEnd
            CHECK(ended == 1);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 (frozen before the layers) several plays in one picture, the order of the Stopped ends, stopAnimations and a "
              "replaced handle")
    {
        // Règle 2 : le comportement du lot 1 que les couches (lot 2) ne doivent pas changer pour un jeu qui ne s'en sert pas.
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity one{}, two{};
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                one = s.model(makeArm39());
                two = s.model(makeArm39());
            };
            d.start();
            Probe39 &s = d.scene();
            const an::AnimatedModel *p1 = d.player(one);
            const an::AnimatedModel *p2 = d.player(two);
            REQUIRE(p1 != nullptr);
            REQUIRE(p2 != nullptr);
            CHECK_FALSE(s.stopAnimations(one)); // nothing played

            // Ends that are not natural, said in the order they happened : the replaced « two », then the stopped « one ».
            std::vector<int> order;
            s.play(one, "bend").loop().onEnd([&order](AnimationEnd why) { order.push_back(why == AnimationEnd::Stopped ? 1 : -1); });
            const Animation first =
                s.play(two, "bend").onEnd([&order](AnimationEnd why) { order.push_back(why == AnimationEnd::Stopped ? 2 : -2); });
            d.frames(5);
            s.play(two, "twist", 0.2f);
            CHECK(s.stopAnimation(one, "bend"));
            d.frames(1);
            CHECK(order == std::vector<int>{2, 1});

            // Three plays in one picture : the last one wins, with its chain ; the first handle no longer changes anything.
            s.play(two, "bend").loop();
            s.play(two, "twist").speed(2.0f);
            const Animation last = s.play(two, "bend", 0.3f).speed(0.5f);
            CHECK(s.animation(two) == "bend");
            CHECK(p2->playOptions().speed == 0.5f);
            CHECK(p2->playOptions().loop == an::LoopMode::kOnce);
            CHECK(p2->inTransition());
            const Said39 replaced{"Animation::loop: this play of the model was replaced"};
            first.loop();
            CHECK(replaced.now() == 1);
            CHECK(p2->playOptions().loop == an::LoopMode::kOnce);
            last.loop();
            CHECK(p2->playOptions().loop == an::LoopMode::kLoop);

            // stopAnimations : true, then false (fading to rest) ; the handle of the stopped play does nothing.
            d.frames(3);
            CHECK(s.stopAnimations(two, 0.2f));
            CHECK_FALSE(s.stopAnimations(two, 0.2f));
            CHECK(p2->inTransition());
            const Said39 stopped{"Animation::speed: this play of the model was replaced"};
            last.speed(3.0f);
            CHECK(stopped.now() == 1);
            d.frames(20);
            CHECK_FALSE(p2->inTransition());
            CHECK(s.animation(two).empty());
            CHECK(s.animationTime(two) == 0.0f);
            CHECK(p1->current().empty());
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 layers: playOn moves the bones of its clip only, playOver adds with a weight, the smallest free layer, stopAnimation "
              "on any layer")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity arm{};
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                s.placeCamera({0, 1, 4}, {0, 1, 0});
                arm = s.model(makeArm39());
                REQUIRE(s.play(arm, "twist").loop()); // the whole body : the shoulder turns
            };
            d.start();
            Probe39 &s = d.scene();
            const an::AnimatedModel *p = d.player(arm);
            REQUIRE(p != nullptr);
            d.frames(30);

            // playOn : the elbow only (the bone « bend » animates), on layer 2 (API-41 : the smallest free from 2) ; the shoulder goes on
            // with « twist ».
            const Animation on = s.playOn(arm, "bend");
            REQUIRE(on);
            CHECK(p->layers() == std::vector<int>{2});
            CHECK(s.animation(arm) == "twist");
            CHECK(s.animation(arm, 1) == "twist"); // API-41 : layer 1, the play of the whole body
            CHECK(s.animation(arm, 0).empty());    // no default animation
            CHECK(s.animation(arm, 2) == "bend");
            CHECK(s.animation(arm, 3).empty());
            const float shoulder = angleOf(p->pose().nodes[1].rotation);
            d.frames(15);
            CHECK(angleOf(p->pose().nodes[2].rotation) == doctest::Approx(kBendAngle * p->layerTime(2)).epsilon(0.01));
            CHECK(angleOf(p->pose().nodes[1].rotation) == doctest::Approx(shoulder + kTwistAngle * 0.25f).epsilon(0.05));

            // playOver : « twist » added to the shoulder at half its weight (layer 3), over the whole body's « twist ».
            REQUIRE(s.playOver(arm, "twist", 0.5f));
            CHECK(p->layers() == std::vector<int>{2, 3});
            d.frames(12);
            CHECK(angleOf(p->pose().nodes[1].rotation) ==
                  doctest::Approx(kTwistAngle * (p->currentTime() + 0.5f * p->layerTime(3))).epsilon(0.01));

            // By name, on whatever layer : « bend » (layer 2), then « twist » (the whole body and layer 3).
            CHECK(s.stopAnimation(arm, "bend"));
            CHECK(p->layers() == std::vector<int>{3});
            CHECK(angleOf(p->pose().nodes[2].rotation) == doctest::Approx(0.0f));
            CHECK(s.stopAnimation(arm, "twist"));
            CHECK(s.animation(arm).empty());
            CHECK(p->layers().empty());
            CHECK(angleOf(p->pose().nodes[1].rotation) == doctest::Approx(0.0f));
            const Said39 notPlaying{"stopAnimation: the model does not play \"bend\""};
            CHECK_FALSE(s.stopAnimation(arm, "bend"));
            CHECK(notPlaying.now() == 1);

            // The smallest free layer from 2, unless `.layer(n)` ; `.layer(0)` and `.layer(1)` are refused for playOn (logged, it
            // stays where it is).
            CHECK(s.playOn(arm, "bend").layer(4));
            CHECK(s.playOn(arm, "twist"));
            CHECK(s.playOver(arm, "bend", 1.0f));
            CHECK(p->layers() == std::vector<int>{2, 3, 4});
            const Said39 layer0{"goes on layer 2 or above, not 0"};
            const Said39 layer1{"goes on layer 2 or above, not 1"};
            s.playOn(arm, "bend").layer(0);
            s.playOver(arm, "bend", 1.0f).layer(1);
            CHECK(layer0.now() == 1);
            CHECK(layer1.now() == 1);
            CHECK(p->layers() == std::vector<int>{2, 3, 4, 5, 6});
            CHECK_FALSE(s.playOver(arm, "bend", -1.0f));
            CHECK_FALSE(s.playOn(arm, "nope"));
            CHECK(p->layers() == std::vector<int>{2, 3, 4, 5, 6});
            CHECK(s.stopAnimations(arm));
            CHECK(p->layerStack().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 layers: play stops every layer but .keep, .layer(n) replaces that layer only, Stopped said ; the chain in any order "
              "; a bone it has not")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity arm{}, a{}, b{};
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                arm = s.model(makeArm39());
                a = s.model(makeArm39());
                b = s.model(makeArm39());
                for (const Entity e : {arm, a, b})
                    s.play(e, "twist").loop();
            };
            d.start();
            Probe39 &s = d.scene();
            const an::AnimatedModel *p = d.player(arm);
            REQUIRE(p != nullptr);
            std::vector<AnimationEnd> whys;
            d.frames(10);
            s.playOn(arm, "bend").loop().onEnd([&whys](AnimationEnd why) { whys.push_back(why); });
            d.frames(5);

            // `keep` : the whole body fades to « twist » again, the layer of « bend » goes on (several names : keep("a", "b")).
            s.play(arm, "twist", 0.2f).loop().keep("bend", std::string("regard"));
            CHECK(p->layers() == std::vector<int>{2});
            CHECK(s.animation(arm, 2) == "bend");
            CHECK(p->inTransition());
            d.frames(2);
            CHECK(whys.empty());

            // `.layer(2)` : only layer 2 is replaced (its play is told Stopped), the whole body goes on. `.layer(0)` : refused.
            const Said39 layer0{"layer 0 is the default animation"};
            s.play(arm, "bend").layer(2).loop().layer(0);
            CHECK(layer0.now() == 1);
            CHECK(s.animation(arm) == "twist");
            CHECK(s.animation(arm, 2) == "bend");
            CHECK(p->layerStack().playback().front().clips.back().options.bones == an::LayerBones::kAll);
            d.frames(2);
            CHECK(whys == std::vector<AnimationEnd>{AnimationEnd::Stopped});

            // Without `keep` : every layer fades out over the fade of `play`.
            CHECK(s.playOn(arm, "bend").layer(3).loop());
            CHECK(p->layers() == std::vector<int>{2, 3});
            s.play(arm, "bend", 0.2f);
            CHECK(p->layers().empty());
            CHECK(p->layerInTransition(2));
            CHECK(p->layerInTransition(3));
            d.frames(15);
            CHECK(p->layerStack().empty());
            CHECK(s.animation(arm) == "bend");

            // The same settings in two orders : the same layer, the same play, the same pose.
            s.playOn(a, "bend", 0.2f).layer(3).bones({"elbow"}).loop();
            s.playOn(b, "bend", 0.2f).loop().bones({"elbow"}).layer(3);
            const an::AnimatedModel *pa = d.player(a);
            const an::AnimatedModel *pb = d.player(b);
            for (const an::AnimatedModel *x : {pa, pb})
            {
                CHECK(x->layers() == std::vector<int>{3});
                const an::LayerClip c = x->layerStack().playback().front().clips.back(); // une copie : playback() rend une valeur
                CHECK(c.clip == "bend");
                CHECK(c.options.play.loop == an::LoopMode::kLoop);
                CHECK(c.options.only == std::vector<std::string>{"elbow"});
                CHECK(c.options.bones == an::LayerBones::kAnimated);
            }
            d.frames(10);
            CHECK((pa->pose().nodes[2].rotation == pb->pose().nodes[2].rotation));
            CHECK(angleOf(pa->pose().nodes[2].rotation) > 0.1f);

            // A bone the model has not : the play is undone, false, logged ; `.bones` on play : refused, logged.
            const Said39 noBone{"no bone named 'nope'"};
            CHECK_FALSE(s.playOn(a, "twist").bones({"nope"}));
            CHECK(noBone.now() == 1);
            CHECK(pa->layers() == std::vector<int>{3});
            const Said39 whole{"moves the whole body"};
            s.play(b, "twist").loop().bones({"elbow"});
            CHECK(whole.now() == 1);
            CHECK(pb->layers().empty());
            // Later, `.layer` changes nothing (said in the debug build).
            const Animation kept = s.playOn(b, "bend").loop();
            d.frames(1);
            const Said39 late{"Animation::layer: only in the picture of playOn"};
            kept.layer(5);
            CHECK(late.now() == 1);
            CHECK(pb->layers() == std::vector<int>{2});
            kept.speed(2.0f); // in place
            CHECK(pb->layerStack().playback().front().clips.back().options.play.speed == 2.0f);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE(
        "API-39 layers: a layer played once fades out at its end (onEnd Finished) ; stopAnimations stops every layer ; pause holds them")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            Entity arm{};
            int ended = 0;
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                arm = s.model(makeArm39());
                s.play(arm, "twist").loop();
            };
            d.start();
            Probe39 &s = d.scene();
            const an::AnimatedModel *p = d.player(arm);
            REQUIRE(p != nullptr);
            d.frames(5);
            s.playOn(arm, "bend", 0.1f).speed(2.0f).onEnd([&ended] { ++ended; });
            d.frames(25);
            CHECK(ended == 0);
            CHECK(angleOf(p->pose().nodes[2].rotation) > 1.0f);
            d.frames(8); // 0.5 s at speed 2 : the end, said at most one picture later ; then it fades out over 0.1 s
            CHECK(ended == 1);
            d.frames(8);
            CHECK(p->layerStack().empty());
            CHECK(s.animation(arm, 2).empty());
            CHECK(angleOf(p->pose().nodes[2].rotation) == doctest::Approx(0.0f));
            CHECK(s.animation(arm) == "twist");

            // Pause : every layer stands still ; resume.
            s.playOn(arm, "bend").loop();
            s.playOver(arm, "bend", 0.5f).loop();
            d.frames(3);
            s.pauseAnimation(arm);
            const float t1 = p->layerTime(2);
            const float t2 = p->layerTime(3);
            d.frames(5);
            CHECK(p->layerTime(2) == t1);
            CHECK(p->layerTime(3) == t2);
            s.resumeAnimation(arm);
            d.frames(2);
            CHECK(p->layerTime(2) > t1);

            // stopAnimations : the whole body and every layer, faded ; then nothing.
            CHECK(s.stopAnimations(arm, 0.2f));
            CHECK(p->layers().empty());
            CHECK(s.animation(arm).empty());
            CHECK_FALSE(s.stopAnimations(arm));
            d.frames(15);
            CHECK(p->layerStack().empty());
            CHECK(angleOf(p->pose().nodes[2].rotation) == doctest::Approx(0.0f));
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-39 layers: levels of detail carry the layers across a change of level ; asked before the model arrives (desyncStart)")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven39 d(backend);
            const std::string file = (d.directory.path / "arm39.gltf").string();
            REQUIRE(orosmo::assets::saveGltf(makeArm39(), file).has_value());
            Entity tree{}, late{};
            std::string asked;
            d.steps().start = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
                tree = s.model(makeArm39(), {.position = {0.0f, 0.0f, -5.0f}});
                CHECK(s.setLod(tree, {{mesh(makeArm39()), 2.0f}}));
                CHECK(s.play(tree, "twist").loop());
            };
            d.steps().desync = [&](Scene &scene)
            {
                Probe39 &s = static_cast<Probe39 &>(scene);
                late = s.model(file);
                CHECK(static_cast<bool>(s.playOn(late, "bend").layer(2).loop()));
                asked = s.animation(late, 2);
            };
            d.game.setPrepareBudget(0.0f);
            d.start();
            Probe39 &s = d.scene();
            CHECK(asked == "bend");
            d.frames(2);
            const std::uint64_t far = d.shownHandle(tree);
            s.playOn(tree, "bend").loop();
            d.frames(12);
            const an::AnimatedModel *level = d.player(tree);
            REQUIRE(level != nullptr);
            CHECK(level->layers() == std::vector<int>{2});
            const float time = level->layerTime(2);
            CHECK(time > 0.1f);

            s.placeCamera({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, -1.0f}); // 1 m : the model itself
            d.frames(1);
            REQUIRE(d.shownHandle(tree) != far);
            const an::AnimatedModel *own = d.player(tree);
            REQUIRE(own != nullptr);
            CHECK(own->layers() == std::vector<int>{2});
            CHECK(own->layerTime(2) == doctest::Approx(time + 1.0f / 60.0f).epsilon(0.05));
            CHECK(own->current() == "twist");
            CHECK(s.stopAnimation(tree, "bend"));
            s.placeCamera({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
            d.frames(1);
            CHECK(d.player(tree)->layers().empty());

            for (int i = 0; i < 3000 && !s.ready(late) && d.game.error().empty(); ++i)
                d.frames();
            REQUIRE(s.ready(late));
            const an::AnimatedModel *arrived = d.player(late);
            REQUIRE(arrived != nullptr);
            CHECK(arrived->layers() == std::vector<int>{2});
            CHECK(arrived->layerClip(2) == "bend");
            CHECK(s.animation(late, 2) == "bend");
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
