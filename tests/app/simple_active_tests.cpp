// API-34 : `Entity::setActive(bool)` / `active()`, aussi sur `Group`. Un objet inactif reste dans la scène, gardé tel quel, sans
// effet : caché et sans ombre (image identique à `setVisible(false)`), ses sons en pause (ceux lancés pendant ce temps attendent
// aussi), plus un obstacle pour le son, son animation figée ; il reste listé (`objects`, `find`, outils de debug). Actif de
// nouveau : là où il était (sons repris, animation au même temps, visibilité demandée entre-temps). Groupe : l'objet qui règle
// lui-même l'emporte ; `inherit`, `unset`. Avec `desyncStart` (API-32) : demandé avant l'arrivée, rejoué à l'arrivée.
// GPU (headless) : OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/assets/model.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/scene/world.hpp>
#include <orosmo/ui/debug_tools.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

// Un bras de deux os qui plie (clip « bend », 1 s) : un modèle animé construit par le programme.
orosmo::assets::Model makeArm34()
{
    namespace as = orosmo::assets;
    using orosmo::core::Vec3;
    as::AnimationData bend;
    bend.name = "bend";
    bend.duration = 1.0f;
    as::AnimationChannel channel;
    channel.node = 2;
    channel.path = as::AnimationPath::kRotation;
    channel.interpolation = as::Interpolation::kLinear;
    channel.componentCount = 4;
    for (int i = 0; i <= 4; ++i)
    {
        const float t = static_cast<float>(i) / 4.0f;
        const glm::quat q = glm::angleAxis(1.5f * t, Vec3(0, 0, 1));
        channel.times.push_back(t);
        channel.values.insert(channel.values.end(), {q.x, q.y, q.z, q.w});
    }
    bend.channels.push_back(std::move(channel));
    as::Model m;
    as::MeshPrimitive prim;
    for (int y = 0; y <= 3; ++y)
        for (int x = 0; x <= 1; ++x)
        {
            prim.positions.emplace_back(static_cast<float>(x) * 0.5f - 0.25f, static_cast<float>(y) * 0.5f, 0.0f);
            prim.normals.emplace_back(0.0f, 0.0f, 1.0f);
            prim.uv0.emplace_back(static_cast<float>(x), static_cast<float>(y) / 3.0f);
            const float w = y <= 1 ? 0.0f : (y == 2 ? 0.5f : 1.0f);
            prim.joints.emplace_back(0, 1, 0, 0);
            prim.weights.emplace_back(1.0f - w, w, 0.0f, 0.0f);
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
    m.animations.push_back(std::move(bend));
    m.scenes.push_back({"s", {0, 1}});
    m.defaultScene = 0;
    return m;
}

// Ce que les scènes du test font, donné par le test.
struct Steps34
{
    std::function<void(Scene &)> start;
    std::function<void(Scene &)> desync;
};

struct Probe34 : Scene
{
    void start() override
    {
        if (data<Steps34>().start)
            data<Steps34>().start(*this);
    }
    void desyncStart() override
    {
        if (data<Steps34>().desync)
            data<Steps34>().desync(*this);
    }
    // Les appels protégés, pour le test.
    using Scene::activeOf;
    using Scene::ambientLight;
    using Scene::animations;
    using Scene::app;
    using Scene::cube;
    using Scene::destroy;
    using Scene::find;
    using Scene::group;
    using Scene::loadGroup;
    using Scene::model;
    using Scene::pauseSounds;
    using Scene::placeCamera;
    using Scene::plane;
    using Scene::play;
    using Scene::playingSoundsOf;
    using Scene::playSoundOn;
    using Scene::pointLight;
    using Scene::ready;
    using Scene::resumeSounds;
    using Scene::resumeSoundsOf;
    using Scene::setAcoustic;
    using Scene::setActive;
    using Scene::sphere;
    using Scene::sunLight;
    using Scene::visibleOf;
};

app::ApplicationSettings settings34(rhi::Backend backend, const orosmo::core::IClock *clock, bool ui = false)
{
    app::ApplicationSettings s;
    s.title = "api-34 test";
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

struct Driven34
{
    tests::TempDir directory{"api34"};
    orosmo::core::ManualClock clock;
    Game game;
    std::unique_ptr<app::Application> application;
    std::string tone; // 0.5, un dixième de seconde

    explicit Driven34(rhi::Backend backend, bool ui = false) : game(settings34(backend, &clock, ui))
    {
        tone = (directory.path / "tone.wav").string();
        tests::writeConstantWav(tone, 0.5f);
        game.addScene<Probe34>("probe");
    }
    ~Driven34() { game.detach(); }
    Driven34(const Driven34 &) = delete;
    Driven34 &operator=(const Driven34 &) = delete;

    Steps34 &steps() { return game.data<Steps34>(); }
    Probe34 &scene() { return *static_cast<Probe34 *>(game.scene()); }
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
    // Le niveau de l'oreille gauche, une fois les changements de volume finis.
    float heard() { return tests::rendered(game.mixer(), 1000)[1998]; }
    // Images jusqu'à ce que le fil des obstacles ait dit au mélangeur : l'oreille gauche entend alors `level`.
    void hears(float level)
    {
        for (int i = 0; i < 2000 && std::abs(heard() - level) > 0.001f; ++i)
        {
            frames();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(heard() == doctest::Approx(level).epsilon(0.001));
    }
    // Le lecteur du modèle animé d'un objet.
    const orosmo::anim::AnimatedModel *player(Entity entity)
    {
        const app::AnimatedModelComponent *model = std::as_const(application->world()).get(entity, application->components().animatedModel);
        return model != nullptr ? application->animatedModel(model->model) : nullptr;
    }
    bool drawn(Entity entity)
    {
        const orosmo::scene::World &world = std::as_const(application->world());
        if (const app::MeshRenderer *mesh = world.get(entity, application->components().mesh))
            return mesh->visible;
        const app::AnimatedModelComponent *model = world.get(entity, application->components().animatedModel);
        return model != nullptr && model->visible;
    }
};

// Le plus grand écart d'un canal entre deux images de même taille.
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

std::filesystem::path exampleAssets34() { return tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets"; }

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-34 an inactive shape is hidden without a shadow, as setVisible(false) shows it ; back as it was")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend);
            d.game.enableShadows();
            Entity box{};
            d.steps().start = [&box](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                s.plane({.size = {12.0f, 1.0f, 12.0f}});
                box = s.cube({.position = {0.0f, 2.0f, 0.0f}, .size = {2.0f, 0.5f, 2.0f}}).setName("box");
                s.sunLight({-0.5f, -1.0f, 0.0f}); // l'ombre tombe à côté du cube, à gauche
                s.ambientLight(0.2f);
                s.placeCamera({0.0f, 10.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
            };
            d.start();
            const auto active = d.picture();
            CHECK(box.active());

            box.setActive(false);
            CHECK_FALSE(box.active());
            CHECK(box.visible()); // `setVisible` n'a pas changé
            CHECK(box.exists());
            CHECK_FALSE(d.drawn(box));
            const auto inactive = d.picture();
            CHECK(darkerPixels(active, inactive) > 100);     // son ombre est partie
            CHECK(box.position().y == doctest::Approx(2.0)); // sa place reste

            box.setActive(true).setVisible(false); // caché seulement : la même image
            const auto hidden = d.picture();
            CHECK(largestDifference(inactive, hidden) <= 2);
            box.setVisible(true);
            const auto back = d.picture();
            CHECK(largestDifference(active, back) <= 2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-34 setVisible and setActive stay apart : what is asked while inactive shows when active again")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend);
            Entity box{}, arm{}, sun{};
            d.steps().start = [&](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                box = s.cube();
                arm = s.model(makeArm34());
                sun = s.sunLight({0.0f, -1.0f, 0.0f});
            };
            d.start();
            d.frames();
            for (const Entity e : {box, arm})
            {
                e.setVisible(false).setActive(false);
                CHECK_FALSE(e.visible());
                CHECK_FALSE(e.active());
                e.setVisible(true); // asked while inactive : kept, not shown
                CHECK(e.visible());
                CHECK_FALSE(d.drawn(e));
                e.setActive(true);
                CHECK(d.drawn(e));
                e.setVisible(false).setActive(false).setActive(true); // hidden it was, hidden it stays
                CHECK_FALSE(d.drawn(e));
                CHECK_FALSE(e.visible());
                e.setVisible(true);
                CHECK(d.drawn(e));
                // The `Scene` calls do the same.
                d.scene().setActive(e, false);
                CHECK_FALSE(d.scene().activeOf(e));
                CHECK(d.scene().visibleOf(e));
                d.scene().setActive(e, false); // twice : nothing more
                d.scene().setActive(e, true);
                CHECK(d.drawn(e));
            }
            // API-40 : a light is made inactive too (API-34 : refused) ; a destroyed object : not active.
            sun.setActive(false);
            CHECK_FALSE(sun.active());
            sun.setActive(true);
            CHECK(sun.active());
            d.scene().destroy(box);
            CHECK_FALSE(box.active());
            box.setActive(true); // logged, nothing breaks
            d.frames(2);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-34 the sounds of an inactive object wait, paused ; they go on when it is active again")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend);
            Entity car{}, other{};
            d.steps().start = [&](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                s.placeCamera({0, 0, 0}, {0, 0, -1});
                car = s.cube({.position = {0, 0, -8}});
                other = s.cube({.position = {0, 0, -8}});
            };
            d.start();
            d.frames();
            Probe34 &s = d.scene();
            Sound engine = s.playSoundOn(d.tone, car, Loop);
            CHECK(d.heard() == doctest::Approx(0.125f).epsilon(0.01)); // 8 m ahead : 2 / 8 of it

            car.setActive(false);
            CHECK(engine.playing());
            CHECK(engine.paused());
            CHECK(d.heard() == 0.0f);
            // Paused and resumed by the game meanwhile (a pause menu) : it keeps waiting for its object.
            s.pauseSounds();
            s.resumeSounds();
            s.resumeSoundsOf(car);
            engine.resume();
            CHECK(engine.paused());
            CHECK(d.heard() == 0.0f);
            // Played on it while inactive : it waits too.
            Sound horn = s.playSoundOn(d.tone, car, Loop);
            CHECK(horn.playing());
            CHECK(horn.paused());
            CHECK(s.playingSoundsOf(car).size() == 2);
            CHECK(d.heard() == 0.0f);

            car.setActive(true);
            CHECK_FALSE(engine.paused());
            CHECK_FALSE(horn.paused());
            CHECK(d.heard() == doctest::Approx(0.25f).epsilon(0.01));
            // Paused by the game before : still paused once active again.
            horn.pause();
            car.setActive(false);
            car.setActive(true);
            CHECK(horn.paused());
            CHECK_FALSE(engine.paused());
            horn.resume();
            CHECK_FALSE(horn.paused());
            horn.stop();

            // Destroyed while inactive : its sounds, silent, stop (they would never go on).
            Sound third = s.playSoundOn(d.tone, other, {.loop = true, .afterDestroy = AfterDestroy{.keep = true}});
            other.setActive(false);
            s.destroy(other);
            d.frames(2);
            CHECK_FALSE(third.playing());
            CHECK(engine.playing());
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-34 an inactive object is no obstacle for the sound ; active again, it is one as before")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend);
            Entity car{}, wall{};
            d.steps().start = [&](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                s.placeCamera({0, 0, 0}, {0, 0, -1});
                car = s.cube({.position = {0, 0, -8}});
                wall = s.cube({.position = {0, 0, -4}, .size = {20, 20, 0.4f}});
            };
            d.start();
            d.frames();
            Probe34 &s = d.scene();
            (void)s.playSoundOn(d.tone, car, Loop);
            const float clear = 0.125f;
            s.setAcoustic(wall, {.transmission = 0.4f});
            d.hears(0.4f * clear);
            wall.setActive(false);
            d.hears(clear);
            wall.setActive(true);
            d.hears(0.4f * clear);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-34 the animation of an inactive model stops where it is and goes on from the same time")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend);
            Entity arm{};
            d.steps().start = [&arm](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                s.placeCamera({0, 1, 4}, {0, 1, 0});
                s.ambientLight(1.0f);
                arm = s.model(makeArm34());
                REQUIRE(s.play(arm, "bend").loop().speed(0.25f)); // 4 s per turn : no loop back during the test
            };
            d.start();
            d.frames(10);
            const orosmo::anim::AnimatedModel *player = d.player(arm);
            REQUIRE(player != nullptr);
            CHECK(player->current() == "bend");
            const float before = player->currentTime();
            CHECK(before > 0.0f);

            arm.setActive(false);
            d.frames(30);
            CHECK(player->currentTime() == before);          // frozen
            d.scene().play(arm, "bend").loop().speed(0.25f); // asked while inactive : from 0, still frozen
            d.frames(5);
            CHECK(player->currentTime() == 0.0f);
            arm.setActive(true);
            d.frames(4);
            CHECK(player->currentTime() == doctest::Approx(4 * 0.25f * 0.016667f).epsilon(0.05));
            const float moving = player->currentTime();
            arm.setActive(false);
            d.frames(20);
            arm.setActive(true);
            d.frames(1);
            CHECK(player->currentTime() == doctest::Approx(moving + 0.25f * 0.016667f).epsilon(0.05)); // from the same time
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-34 an inactive object is still listed : objects(), find, the debug tools (F12) say inactive")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend, true);
            d.game.setDebugTools(true);
            Entity boss{};
            d.steps().start = [&boss](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                boss = s.model(makeArm34()).setName("boss").setActive(false);
                s.cube().setName("crate");
                s.sunLight({0.0f, -1.0f, 0.0f});
            };
            d.start();
            d.frames();
            Probe34 &s = d.scene();
            const std::vector<ObjectInfo> list = s.objects();
            REQUIRE(list.size() == 3);
            CHECK(list[0].name == "boss");
            CHECK_FALSE(list[0].active);
            CHECK(list[0].visible); // hidden by being inactive, not by `setVisible`
            CHECK(list[1].active);
            CHECK(list[2].active); // a light : always
            CHECK(s.find("boss") == boss);
            CHECK(s.animations(boss) == std::vector<std::string>{"bend"});

            orosmo::ui::debug::DebugTools *tools = d.game.debugTools();
            REQUIRE(tools != nullptr);
            const auto listed = tools->console().execute("objects");
            REQUIRE(listed.has_value());
            const auto lineOf = [&listed](const std::string &name)
            {
                const std::size_t at = listed->find("\"" + name + "\"");
                return at == std::string::npos ? std::string() : listed->substr(at, listed->find('\n', at) - at);
            };
            CHECK(lineOf("boss").find("(inactive)") != std::string::npos);
            CHECK(lineOf("boss").find("(hidden)") == std::string::npos);
            CHECK_FALSE(lineOf("crate").empty());
            CHECK(lineOf("crate").find("(inactive)") == std::string::npos);
            tools->open();
            tools->selectTab(orosmo::ui::debug::DebugTab::kEntities);
            d.frames(2);
            boss.setActive(true);
            CHECK(s.objects()[0].active);
            CHECK(tools->console().execute("objects").value_or("").find("(inactive)") == std::string::npos);
            d.frames(2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-34 a group : every member that did not choose itself ; the object wins ; inherit, unset ; with setVisible")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend);
            Group boss;
            Entity body{}, arm{}, own{}, outside{}, lamp{};
            d.steps().start = [&](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                boss = s.group("boss");
                body = boss.cube();
                arm = boss.model(makeArm34());
                own = boss.sphere().setActive(true); // its own choice
                outside = s.cube();
                lamp = s.pointLight({0, 3, 0});
                (void)boss.add(lamp); // API-40 : a light of the group follows it too
            };
            d.start();
            d.frames();
            CHECK(boss.active());
            boss.setActive(false);
            CHECK_FALSE(boss.active());
            for (const Entity e : {body, arm})
            {
                CHECK_FALSE(e.active());
                CHECK_FALSE(d.drawn(e));
            }
            CHECK(own.active()); // chose itself
            CHECK(outside.active());
            CHECK_FALSE(lamp.active());      // API-40 (API-34 : not concerned)
            const Entity late = boss.cube(); // made after : inactive like the group
            CHECK_FALSE(late.active());

            // The group's visibility and its activity stay apart.
            boss.setVisible(false);
            CHECK_FALSE(body.visible());
            boss.setActive(true);
            CHECK(body.active());
            CHECK_FALSE(d.drawn(body)); // hidden by the group
            boss.setVisible(true);
            CHECK(d.drawn(body));

            // The object's own choice wins, `inherit` gives it back to the group.
            body.setActive(false);
            boss.setActive(true);
            CHECK_FALSE(body.active());
            body.inherit(GroupSetting::Active);
            CHECK(body.active());
            own.inherit(GroupSetting::Active);
            boss.setActive(false);
            CHECK_FALSE(own.active());
            // `unset` : they keep what they have ; leaving the group too.
            boss.unset(GroupSetting::Active);
            CHECK(boss.active());
            CHECK_FALSE(arm.active());
            CHECK(boss.remove(arm));
            CHECK_FALSE(arm.active());
            arm.setActive(true);
            CHECK(arm.active());
            d.frames(2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }

    TEST_CASE("API-34 desyncStart : setActive(false) asked before the arrival is made on arrival, for an object and a group")
    {
        REQUIRE_GPU_ALLOWED();
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven34 d(backend);
            d.game.setAssetDirectory(exampleAssets34()).setAssetFiles(AssetFiles::Sources);
            d.game.setPrepareBudget(0.0f); // un pas par image : la lecture dure plusieurs images
            const std::string rock = (exampleAssets34() / "props" / "rocher_loin.glb").string();
            Entity boss{}, waiting{};
            Group decor;
            bool activeMeanwhile = true;
            bool groupActiveMeanwhile = true;
            d.steps().desync = [&](Scene &scene)
            {
                Probe34 &s = static_cast<Probe34 &>(scene);
                boss = s.model(rock).setName("boss").setActive(false);
                waiting = s.model(rock).setActive(false);
                waiting.setActive(true); // the last one asked wins
                decor = s.loadGroup("rochers");
                decor.setActive(false);
                activeMeanwhile = boss.active();
                groupActiveMeanwhile = decor.active();
            };
            d.start();
            d.frames();
            Probe34 &s = d.scene();
            CHECK_FALSE(activeMeanwhile);
            CHECK_FALSE(groupActiveMeanwhile);
            REQUIRE_FALSE(s.ready(boss));
            CHECK_FALSE(boss.active()); // read before the arrival : what it will be
            for (int i = 0; i < 3000 && !(s.ready(boss) && s.ready(waiting) && s.ready(decor)) && d.game.error().empty(); ++i)
                d.frames();
            REQUIRE(s.ready(boss));
            REQUIRE(s.ready(decor));
            CHECK_FALSE(boss.active());
            CHECK(boss.visible());
            CHECK_FALSE(d.drawn(boss));
            CHECK(waiting.active());
            CHECK(d.drawn(waiting));
            const std::vector<Entity> members = decor.members();
            REQUIRE_FALSE(members.empty());
            for (const Entity &member : members)
            {
                CHECK_FALSE(member.active());
                CHECK_FALSE(d.drawn(member));
            }
            boss.setActive(true);
            decor.setActive(true);
            CHECK(d.drawn(boss));
            for (const Entity &member : members)
                CHECK(d.drawn(member));
            d.frames(2);
            CHECK(d.application->device().validationErrorCount() == 0);
            CHECK(d.game.error().empty());
        }
    }
}
