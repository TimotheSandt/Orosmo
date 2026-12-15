// API-32 : `Scene::desyncStart()`, appelée juste après `start()` dans la même image. Ce qu'elle demande (modèle, objet, forme
// texturée, groupe, musique) se lit en arrière-plan : les objets sont rendus tout de suite, à leur place, invisibles, et
// reçoivent leur maillage à l'arrivée ; le groupe est rendu vide puis rempli ; la musique joue quand son fichier est lu. Cas :
// arrivée sans lecture sur le fil principal (`LoadStats::fromFiles` inchangé), réglages demandés avant l'arrivée, `ready`,
// `desyncReady`, `need` (passe en tête), `loadNow` (fait tout de suite), son demandé dans `update` avant l'arrivée (sauté, un
// message), délai de débogage (`--desync-delay` fixe, tiré au sort et reproductible avec `--desync-seed`, `never`), option
// refusée sans les outils de débogage, scène quittée avant la fin, lecture trop tôt (un message par objet et par appel),
// fichier manquant (le jeu s'arrête comme `model`). Sans GPU : une valeur d'option fausse arrête `run`. GPU (headless) :
// OpenGL et Vulkan.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;

namespace
{

std::filesystem::path exampleAssets32() { return tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets"; }

struct Files32
{
    static inline std::string model;
    static inline std::string texture;
    static inline std::string sound;
};

// Ce que la scène demande et ce qu'elle a vu, gardé d'une scène à l'autre.
struct Seen32
{
    // Demandé par le test.
    std::string change;        // la scène courante la demande à son prochain `update`
    bool needBox = false;      // `need(box)` dans `desyncStart`
    bool loadNowRock = false;  // `loadNow(rock)` au premier `update`
    bool loadNowTree = false;  // `loadNow(tree)` au premier `update`
    bool playInUpdate = false; // `playSound(fichier de la musique)` au premier `update`, deux fois
    bool readEarly = false;    // `animations(tree)`, `members()` et `find` dans `desyncStart`, deux fois chacun
    // Vu dans `desyncStart`.
    int levelStarts = 0;
    int levelStops = 0;
    bool treeExistsAtStart = false;
    bool treeReadyAtStart = true;
    bool desyncReadyAtStart = true;
    bool rockVisibleAtStart = true;
    std::size_t membersAtStart = 99;
    bool musicAtStart = true; // `playMusic` a rendu un son
    Entity tree{};
    Entity rock{};
    Entity box{};
    Group decor{};
    // Vu dans `update`.
    int updates = 0;
    std::vector<int> arrivals; // 0 arbre, 1 rocher, 2 caisse, 3 groupe : dans l'ordre où ils deviennent prêts
    int musicArrivedAt = -1;   // l'`update` où la musique est prête
    std::size_t musicPlaying = 0;
    bool soundInUpdate = true; // le son demandé dans `update` a été joué
    bool rockReadyAfterLoadNow = false;
    bool treeReadyAfterLoadNow = false;
    int allReadyAt = -1; // l'`update` où `desyncReady()` devient vrai
    // Lu quand tout est arrivé.
    bool treeVisible = true;
    bool rockVisible = false;
    bool boxVisible = false;
    Position treePosition{0.0};
    std::size_t groupMembers = 0;
    std::string groupName;
    bool treeFound = false; // `find("tree")` rend le même objet
};

struct Menu32 : Scene
{
    void start() override { plane({.size = {10.0f, 1.0f, 10.0f}}); }
    void update(float) override
    {
        if (Seen32 &seen = data<Seen32>(); !seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

// L'essentiel dans `start` ; le décor, le reste et la musique dans `desyncStart`.
struct Level32 : Scene
{
    void start() override
    {
        ++data<Seen32>().levelStarts;
        sunLight({-0.5f, -0.8f, -0.4f});
        cube({.position = {0.0f, 0.5f, -3.0f}});
    }
    void desyncStart() override
    {
        Seen32 &seen = data<Seen32>();
        seen.tree = model(Files32::model, {.position = {-2.0f, 0.0f, 0.0f}}).setName("tree");
        seen.tree.setVisible(false); // gardé, fait à l'arrivée
        seen.rock = object("props/rocher", {.position = {2.0f, 0.0f, 0.0f}});
        seen.box = cube({.position = {0.0f, 0.5f, 2.0f}, .texture = Files32::texture});
        seen.decor = loadGroup("rochers");
        seen.musicAtStart = static_cast<bool>(playMusic(Files32::sound));
        if (seen.needBox)
            (void)need(seen.box);
        seen.treeExistsAtStart = seen.tree.exists();
        seen.treeReadyAtStart = ready(seen.tree);
        seen.desyncReadyAtStart = desyncReady();
        seen.rockVisibleAtStart = seen.rock.visible();
        seen.membersAtStart = seen.decor.members().size();
        if (seen.readEarly)
            for (int i = 0; i < 2; ++i)
            {
                (void)animations(seen.tree);
                (void)seen.decor.members();
                (void)find("no_such_object_api32");
            }
    }
    void update(float) override
    {
        Seen32 &seen = data<Seen32>();
        ++seen.updates;
        if (seen.updates == 1)
        {
            seen.tree.setPosition({-3.0f, 0.0f, 0.0f}); // déplacé avant d'avoir son maillage : la place reste
            if (seen.playInUpdate)
            {
                seen.soundInUpdate = static_cast<bool>(playSound(Files32::sound));
                seen.soundInUpdate = static_cast<bool>(playSound(Files32::sound)) || seen.soundInUpdate;
            }
            if (seen.loadNowRock)
            {
                loadNow(seen.rock);
                seen.rockReadyAfterLoadNow = ready(seen.rock) && seen.rock.visible();
            }
            if (seen.loadNowTree)
            {
                loadNow(seen.tree);
                seen.treeReadyAfterLoadNow = ready(seen.tree);
            }
        }
        const bool now[] = {ready(seen.tree), ready(seen.rock), ready(seen.box), ready(seen.decor)};
        for (int i = 0; i < 4; ++i)
            if (now[i] && std::ranges::find(seen.arrivals, i) == seen.arrivals.end())
                seen.arrivals.push_back(i);
        if (seen.musicArrivedAt < 0 && ready(Files32::sound))
        {
            seen.musicArrivedAt = seen.updates;
            seen.musicPlaying = playingSounds(Mix::Music).size();
        }
        if (seen.allReadyAt < 0 && desyncReady())
        {
            seen.allReadyAt = seen.updates;
            seen.treeVisible = seen.tree.visible();
            seen.rockVisible = seen.rock.visible();
            seen.boxVisible = seen.box.visible();
            seen.treePosition = seen.tree.position();
            seen.groupMembers = seen.decor.members().size();
            seen.groupName = seen.decor.name();
            seen.treeFound = find("tree") == seen.tree;
        }
        if (!seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
    void stop() override { ++data<Seen32>().levelStops; }
};

// Le modèle qui existe d'abord, le manquant ensuite.
struct Broken32 : Scene
{
    void desyncStart() override
    {
        model(Files32::model);
        model("no_such_model_api32.glb");
    }
};

app::ApplicationSettings settings32(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-32 test";
    s.width = 96;
    s.height = 64;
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

struct Driven32
{
    tests::TempDir directory{"api32"};
    orosmo::core::ManualClock clock;
    std::vector<std::string> args;
    std::vector<char *> argv;
    std::unique_ptr<Game> game;
    std::unique_ptr<app::Application> application;

    // `options` : les options de lancement (`--desync-delay 3`) ; `debugTools` : `setDebugTools` ; `build` : la version du jeu
    // (API-35 ; les tests sont compilés avec NDEBUG : sans elle, le jeu serait une version finale et l'option refusée).
    explicit Driven32(rhi::Backend backend, std::vector<std::string> options = {}, bool debugTools = true,
                      GameBuild build = GameBuild::Debug)
    {
        args.emplace_back("api32");
        for (std::string &option : options)
            args.push_back(std::move(option));
        for (std::string &arg : args)
            argv.push_back(arg.data());
        argv.push_back(nullptr);
        game = std::make_unique<Game>(settings32(backend, &clock), static_cast<int>(args.size()), argv.data(), build);
        Files32::model = (exampleAssets32() / "props" / "rocher_loin.glb").string();
        Files32::texture = (exampleAssets32() / "props" / "pierre.png").string();
        Files32::sound = (directory.path / "tone.wav").string();
        tests::writeConstantWav(Files32::sound, 0.5f);
        game->setAssetDirectory(exampleAssets32()).setAssetFiles(AssetFiles::Sources);
        game->enableShadows();
        game->setDebugTools(debugTools);
        game->setPrepareBudget(0.0f); // un pas par image : la lecture dure plusieurs images
        game->addScene<Menu32>("menu").addScene<Level32>("level").addScene<Broken32>("broken");
    }
    ~Driven32() { game->detach(); }
    Driven32(const Driven32 &) = delete;
    Driven32 &operator=(const Driven32 &) = delete;

    Seen32 &seen() { return game->data<Seen32>(); }
    void start(const std::string &scene)
    {
        auto created = app::Application::create(game->settings());
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        application = std::move(*created);
        auto attached = game->attach(*application, scene);
        INFO((attached ? std::string() : attached.error().message));
        REQUIRE(attached.has_value());
    }
    void frame()
    {
        clock.advance(std::chrono::microseconds(16667));
        auto frame = application->frame();
        INFO((frame ? std::string() : frame.error().message));
        REQUIRE(frame.has_value());
    }
    void frames(int n)
    {
        for (int i = 0; i < n; ++i)
            frame();
    }
    // Jusqu'à ce que tout soit arrivé (au plus `limit` images).
    void untilReady(int limit = 3000)
    {
        for (int i = 0; i < limit && seen().allReadyAt < 0 && game->error().empty(); ++i)
            frame();
    }
    std::size_t models() const { return application->resources().animatedModels.size(); }
};

// Les messages qui contiennent `text`, répétitions comprises (un message identique à un précédent, d'un autre cas ou de l'autre
// backend, est regroupé avec lui : on compte la différence).
std::size_t said32(std::string_view text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}

struct Said32
{
    std::string text;
    std::size_t before = said32(text);
    std::size_t now() const { return said32(text) - before; }
};

// L'ordre d'arrivée de l'arbre, du rocher, de la caisse et du groupe avec `--desync-delay 1..4 --desync-seed <seed>`.
std::vector<int> arrivalOrder32(rhi::Backend backend, const std::string &seed)
{
    Driven32 d(backend, {"--desync-delay", "1..4", "--desync-seed", seed});
    d.start("level");
    d.frames(60); // une seconde : rien encore
    CHECK(d.seen().arrivals.empty());
    d.untilReady();
    CHECK(d.game->error().empty());
    return d.seen().arrivals;
}

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-32 run: --desync-delay and --desync-seed are taken, a wrong value stops before the window")
    {
        char program[] = "game";
        char delay[] = "--desync-delay";
        char seed[] = "--desync-seed";
        for (const char *wrong : {"soon", "-1", "4..1", "1..x", ""})
        {
            CAPTURE(wrong);
            std::string value = wrong;
            char *argv[] = {program, delay, value.data(), nullptr};
            Game game("api-32", 3, argv);
            game.addScene("level", [] { return std::make_unique<Scene>(); });
            CHECK(game.run("level") == EXIT_FAILURE);
        }
        {
            char wrong[] = "x7";
            char *argv[] = {program, seed, wrong, nullptr};
            Game game("api-32", 3, argv);
            game.addScene("level", [] { return std::make_unique<Scene>(); });
            CHECK(game.run("level") == EXIT_FAILURE);
        }
        {
            char *argv[] = {program, delay, nullptr};
            Game game("api-32", 2, argv);
            game.addScene("level", [] { return std::make_unique<Scene>(); });
            CHECK(game.run("level") == EXIT_FAILURE); // sans valeur
        }
        CHECK(LoadStats{}.arrivedLate == 0);
        CHECK(LoadStats{}.soundsSkipped == 0);
        CHECK(LoadStats{}.loadedNow == 0);
    }
}

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-32 desyncStart: objects given at once and filled on arrival, the music on arrival, nothing read here")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven32 d(backend);
            d.start("menu");
            d.frame();
            const LoadStats before = d.game->loadStats();
            d.seen().change = "level";
            d.frame();
            d.frame();
            REQUIRE(d.game->sceneName() == "level");
            Seen32 &seen = d.seen();
            CHECK(seen.levelStarts == 1);
            // Rendus tout de suite, à leur place, invisibles ; le groupe vide ; la musique pas encore.
            CHECK(seen.treeExistsAtStart);
            CHECK_FALSE(seen.treeReadyAtStart);
            CHECK_FALSE(seen.desyncReadyAtStart);
            CHECK_FALSE(seen.rockVisibleAtStart);
            CHECK(seen.membersAtStart == 0);
            CHECK_FALSE(seen.musicAtStart);
            CHECK(d.game->loadingTarget().empty()); // rien n'attend

            d.untilReady();
            REQUIRE(seen.allReadyAt > 1);                         // la scène a joué pendant ce temps
            CHECK(seen.arrivals == std::vector<int>{0, 1, 2, 3}); // dans l'ordre des appels
            CHECK(seen.musicArrivedAt > 0);
            CHECK(seen.musicPlaying == 1); // jouée à son arrivée
            const LoadStats after = d.game->loadStats();
            CHECK(after.fromFiles == before.fromFiles); // rien lu sur le fil principal
            CHECK(after.fromPreparation > before.fromPreparation);
            CHECK(after.arrivedLate - before.arrivedLate == 5); // l'arbre, le rocher, la caisse, le groupe, la musique
            CHECK(after.loadedNow == 0);
            // Arrivés : le même objet, son maillage greffé ; caché avant, il le reste ; déplacé avant, il est là ; le groupe plein.
            CHECK_FALSE(seen.treeVisible);
            CHECK(seen.rockVisible);
            CHECK(seen.boxVisible);
            CHECK(seen.treePosition.x == doctest::Approx(-3.0));
            CHECK(seen.groupMembers == 4);
            CHECK(seen.groupName == "rochers");
            CHECK(seen.treeFound);
            CHECK(d.game->error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-32 need puts an object first, loadNow makes it at once")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven32 d(backend);
                d.seen().needBox = true;
                d.start("level");
                d.untilReady();
                REQUIRE_FALSE(d.seen().arrivals.empty());
                CHECK(d.seen().arrivals.front() == 2); // la caisse, troisième demandée, arrive la première
                CHECK(d.seen().arrivals.size() == 4);
                CHECK(d.game->error().empty());
            }
            {
                Driven32 d(backend);
                d.seen().loadNowRock = true;
                d.start("level");
                const Said32 forced{"loaded by force at picture"};
                d.frame();                             // le premier `update`
                CHECK(d.seen().rockReadyAfterLoadNow); // dans le même appel
                CHECK(d.game->loadStats().loadedNow == 1);
                CHECK(forced.now() == 1);
                d.untilReady();
                CHECK(d.seen().arrivals.size() == 4);
                CHECK(d.seen().groupMembers == 4);
                CHECK(d.game->error().empty());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
        }
    }

    TEST_CASE("API-32 --desync-delay 3: nothing before 3 s, a sound asked in update meanwhile is skipped and said once")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven32 d(backend, {"--desync-delay", "3"});
            d.seen().playInUpdate = true;
            d.start("level");
            const Said32 skipped{"has not arrived yet"};
            d.frames(170); // 2,83 s
            Seen32 &seen = d.seen();
            CHECK(seen.arrivals.empty());
            CHECK(seen.musicArrivedAt < 0);
            CHECK_FALSE(seen.soundInUpdate); // pas encore arrivé : sauté
            CHECK(d.game->loadStats().soundsSkipped == 2);
            CHECK(skipped.now() == 1); // une fois par son
            d.frames(20);              // 3,17 s
            CHECK(seen.arrivals.size() == 4);
            CHECK(seen.musicArrivedAt > 0);
            CHECK(seen.musicPlaying == 1);
            CHECK(seen.allReadyAt > 170);
            CHECK(d.game->error().empty());
        }
    }

    TEST_CASE("API-32 --desync-delay 1..4: the order changes, the same seed gives the same order")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            const std::vector<int> first = arrivalOrder32(backend, "7");
            const std::vector<int> again = arrivalOrder32(backend, "7");
            const std::vector<int> other = arrivalOrder32(backend, "3");
            REQUIRE(first.size() == 4);
            CHECK(first == again);
            CHECK(first != std::vector<int>{0, 1, 2, 3}); // tiré au sort : plus l'ordre des appels
            CHECK(other.size() == 4);
            CHECK(other != first);
        }
    }

    TEST_CASE("API-32 --desync-delay never: nothing arrives but through loadNow ; refused without the debug tools")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            {
                Driven32 d(backend, {"--desync-delay", "never"});
                d.seen().loadNowTree = true;
                d.start("level");
                d.frames(600); // 10 s
                CHECK(d.seen().treeReadyAfterLoadNow);
                CHECK(d.seen().arrivals == std::vector<int>{0}); // l'arbre seul
                CHECK(d.seen().allReadyAt < 0);
                CHECK(d.seen().musicArrivedAt < 0);
                CHECK(d.game->loadStats().loadedNow == 1);
                CHECK(d.game->error().empty());
            }
            {
                const Said32 refused{"the debug tools are off"};
                Driven32 d(backend, {"--desync-delay", "never"}, false); // outils coupés par le jeu : refusée
                d.start("level");
                CHECK(refused.now() == 1);
                d.untilReady();
                CHECK(d.seen().arrivals.size() == 4);
                CHECK(d.game->error().empty());
            }
        }
    }

    TEST_CASE("API-35 --desync-delay is refused in the final build of the game, even with setDebugTools(true)")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            for (const bool tools : {true, false})
            {
                CAPTURE(tools);
                const Said32 refused{"not in the final build of the game"};
                const Said32 off{"the debug tools are off"};
                Driven32 d(backend, {"--desync-delay", "never", "--desync-seed", "3"}, tools, GameBuild::Final);
                CHECK(d.game->build() == GameBuild::Final);
                CHECK(d.game->debugToolsEnabled() == tools); // `setDebugTools(true)` les garde, l'option reste refusée
                d.start("level");
                CHECK(refused.now() == 1);
                CHECK(off.now() == 0); // un seul message : la version finale d'abord
                d.untilReady();        // ignorée : tout arrive
                CHECK(d.seen().arrivals.size() == 4);
                CHECK(d.game->error().empty());
            }
            {
                // La même chose dans une version de debug du jeu : prise (rien n'arrive sans `loadNow`).
                const Said32 refused{"not in the final build of the game"};
                Driven32 d(backend, {"--desync-delay", "never"}, true, GameBuild::Debug);
                d.start("level");
                d.frames(120);
                CHECK(refused.now() == 0);
                CHECK(d.seen().arrivals.empty());
                CHECK(d.seen().allReadyAt < 0);
                CHECK(d.game->error().empty());
            }
        }
    }

    TEST_CASE("API-32 leaving the scene before the end: the reading stops, nothing arrives afterwards")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven32 d(backend, {"--desync-delay", "never"});
            d.start("menu");
            d.frame();
            const std::size_t models = d.models();
            const LoadStats before = d.game->loadStats();
            d.seen().change = "level";
            d.frames(30); // lu et fait, pas arrivé
            REQUIRE(d.game->sceneName() == "level");
            d.seen().change = "menu";
            d.frames(2);
            REQUIRE(d.game->sceneName() == "menu");
            CHECK(d.seen().levelStops == 1);
            d.frames(30);
            CHECK(d.game->loadStats().arrivedLate == before.arrivedLate);
            CHECK(d.game->loadStats().fromFiles == before.fromFiles);
            CHECK(d.seen().arrivals.empty());
            CHECK(d.models() == models); // ce que la lecture avait fait est libéré
            CHECK(d.game->error().empty());
            CHECK(d.application->device().validationErrorCount() == 0);
        }
    }

    TEST_CASE("API-32 reading too early what the file gives: one line per object and call, start() suggested")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            const Said32 animations{"animations at picture"};
            const Said32 members{"Group::members at picture"};
            const Said32 find{"find(\"no_such_object_api32\") at picture"};
            const Said32 suggested{"create it in start()"};
            Driven32 d(backend);
            d.seen().readEarly = true;
            d.start("level");
            CHECK(animations.now() == 1);
            CHECK(members.now() == 1);
            CHECK(find.now() == 1);
            CHECK(suggested.now() == 3);
            d.untilReady();
            CHECK(d.game->error().empty());
        }
    }

    TEST_CASE("API-32 a file missing: the scene starts, the game stops on its arrival as model() would")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Driven32 d(backend);
            d.start("broken");
            CHECK(d.game->error().empty()); // démarrée : les deux modèles attendent
            for (int i = 0; i < 3000 && d.game->error().empty(); ++i)
                d.frame();
            CHECK(d.game->error().find("no_such_model_api32.glb") != std::string::npos);
        }
    }
}
