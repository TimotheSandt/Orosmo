// API-33 : le préchargement appris en jouant. Sans GPU : le fichier (écrit, relu, déterministe, erreurs), la fusion de deux passes
// (ordre de priorité start / desyncStart / update, affinage, remise à zéro quand plus de la moitié de ce que font start et
// desyncStart a changé, fichiers disparus retirés), le réglage OROSMO_PRELOAD (config.mk, config.local.mk, environnement),
// `learnedPreload` / `sceneAnalysed` / `scenesNotAnalysed` avant `run`, `--check-preload` (sans fenêtre). GPU (headless, OpenGL et
// Vulkan) : ce que chargent `start`, `desyncStart` et `update` est noté dans l'ordre de première utilisation et écrit à la fin de
// la scène ; affinage d'une partie à l'autre ; fichier supprimé à la main ; avertissement pour une scène jamais analysée ; test
// automatique (`testScenes`) ; préparation d'après le fichier (`prepareScene`, `changeScene` avec `StartAnyway`) : rien n'est lu
// au démarrage de la scène, ni dans son `update`.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/app/simple_learn.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace oro;
namespace app = orosmo::app;
namespace rhi = orosmo::rhi;
namespace fs = std::filesystem;
using detail::LearnedItem;
using detail::LearnedWhen;
using Kind = Preload::Kind;

namespace
{

LearnedItem item33(Kind kind, std::string name, LearnedWhen when, int copies = 1)
{
    return {.kind = kind, .name = std::move(name), .copies = copies, .when = when};
}

std::vector<std::string> names33(const std::vector<LearnedItem> &items)
{
    std::vector<std::string> out;
    for (const LearnedItem &item : items)
        out.push_back(item.name);
    return out;
}

std::string readFile33(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void writeFile33(const fs::path &file, std::string_view text)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// Les messages qui contiennent `text`, répétitions comprises (on compte la différence).
std::size_t said33(std::string_view text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}

struct Said33
{
    std::string text;
    std::size_t before = said33(text);
    std::size_t now() const { return said33(text) - before; }
};

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-33 the learned file: written in a stable order, read back the same, wrong files refused")
    {
        detail::LearnedScenes scenes;
        scenes["level"] = {item33(Kind::Model, "models/tree.glb", LearnedWhen::Start, 3), item33(Kind::Group, "rocks", LearnedWhen::Desync),
                           item33(Kind::Sound, "sounds/wind \"loud\".ogg", LearnedWhen::Update)};
        scenes["menu"] = {};
        scenes["a-first"] = {item33(Kind::Texture, "textures/ground.png", LearnedWhen::Start), item33(Kind::Object, "props/rock", LearnedWhen::Update, 2)};
        const std::string text = detail::writeLearned(scenes);
        CHECK(text == detail::writeLearned(scenes)); // pas d'horloge, pas d'ordre de hachage
        CHECK(text.find("\"version\": 1") != std::string::npos);
        CHECK(text.find("a-first") < text.find("level")); // scènes par nom
        CHECK(text.find("level") < text.find("menu"));
        CHECK(text.find("models/tree.glb") < text.find("rocks")); // éléments dans leur ordre de priorité
        CHECK(text.find("\"menu\": []") != std::string::npos);
        CHECK(text.back() == '\n');
        auto read = detail::parseLearned(text);
        REQUIRE(read.has_value());
        CHECK(*read == scenes);
        CHECK(detail::writeLearned(*read) == text);

        CHECK_FALSE(detail::parseLearned("not json").has_value());
        CHECK_FALSE(detail::parseLearned(R"({"version": 2, "scenes": {}})").has_value());
        CHECK_FALSE(detail::parseLearned(R"({"version": 1})").has_value());
        CHECK_FALSE(detail::parseLearned(R"({"version": 1, "scenes": {"a": [{"kind": "mesh", "name": "x"}]}})").has_value());
        CHECK_FALSE(detail::parseLearned(R"({"version": 1, "scenes": {"a": [{"kind": "model", "name": "x", "copies": 0}]}})").has_value());
        CHECK_FALSE(detail::parseLearned(R"({"version": 1, "scenes": {"a": [{"kind": "model", "name": "x", "when": "later"}]}})").has_value());
        // Écrit à la main : `copies` et `when` facultatifs, un élément listé deux fois une seule fois.
        auto hand = detail::parseLearned(R"({"version": 1, "scenes": {"a": [{"kind": "model", "name": "x"}, {"kind": "model", "name": "x"}]}})");
        REQUIRE(hand.has_value());
        REQUIRE(hand->at("a").size() == 1);
        CHECK(hand->at("a")[0] == item33(Kind::Model, "x", LearnedWhen::Start));
    }

    TEST_CASE("API-33 merge: priority start, desyncStart, update ; a pass refines the file ; files gone are dropped")
    {
        const auto always = [](const LearnedItem &) { return true; };
        // Première passe sur un fichier vide : l'ordre de première utilisation.
        std::vector<LearnedItem> file;
        const std::vector<LearnedItem> first = {item33(Kind::Model, "ground.glb", LearnedWhen::Start), item33(Kind::Model, "player.glb", LearnedWhen::Start, 2),
                                                item33(Kind::Group, "decor", LearnedWhen::Desync), item33(Kind::Sound, "jump.ogg", LearnedWhen::Update),
                                                item33(Kind::Object, "props/door", LearnedWhen::Update)};
        detail::LearnedMerge merged = detail::mergeLearned(file, first, always);
        CHECK_FALSE(merged.reset);
        CHECK(names33(file) == std::vector<std::string>{"ground.glb", "player.glb", "decor", "jump.ogg", "props/door"});
        CHECK(file[1].copies == 2);

        // Deuxième passe : même début, le joueur va ailleurs : la porte n'est pas vue, une clé et une musique le sont.
        const std::vector<LearnedItem> second = {item33(Kind::Model, "ground.glb", LearnedWhen::Start), item33(Kind::Model, "player.glb", LearnedWhen::Start, 2),
                                                 item33(Kind::Group, "decor", LearnedWhen::Desync), item33(Kind::Object, "props/key", LearnedWhen::Update),
                                                 item33(Kind::Sound, "jump.ogg", LearnedWhen::Update), item33(Kind::Sound, "boss.ogg", LearnedWhen::Update)};
        merged = detail::mergeLearned(file, second, always);
        CHECK_FALSE(merged.reset);
        CHECK(merged.differ == 0);
        CHECK(merged.added == 2);
        // La clé, vue juste après le début, passe en tête du reste ; la musique vient après le saut ; la porte reste.
        CHECK(names33(file) == std::vector<std::string>{"ground.glb", "player.glb", "decor", "props/key", "jump.ogg", "boss.ogg", "props/door"});
        CHECK(file[3].when == LearnedWhen::Update);

        // Un élément du début ajouté (moins de la moitié change) : affinage ; ce qui n'est plus au début passe plus tard.
        const std::vector<LearnedItem> third = {item33(Kind::Model, "ground.glb", LearnedWhen::Start), item33(Kind::Model, "player.glb", LearnedWhen::Start, 4),
                                                item33(Kind::Texture, "sky.png", LearnedWhen::Start)};
        merged = detail::mergeLearned(file, third, always);
        CHECK_FALSE(merged.reset);
        CHECK(merged.differ == 2); // le ciel est nouveau, le décor n'est plus dans desyncStart
        CHECK(merged.compared == 4);
        CHECK(names33(file) == std::vector<std::string>{"ground.glb", "player.glb", "sky.png", "decor", "props/key", "jump.ogg", "boss.ogg", "props/door"});
        CHECK(file[1].copies == 4); // ce que fait `start` : celui de la passe
        CHECK(file[3].when == LearnedWhen::Update);

        // Un fichier disparu, pas vu dans la passe : retiré.
        const auto noDoor = [](const LearnedItem &item) { return item.name != "props/door"; };
        merged = detail::mergeLearned(file, third, noDoor);
        CHECK(merged.pruned == 1);
        CHECK(names33(file) == std::vector<std::string>{"ground.glb", "player.glb", "sky.png", "decor", "props/key", "jump.ogg", "boss.ogg"});
    }

    TEST_CASE("API-33 merge: more than half of start / desyncStart changed : learned again from the pass")
    {
        std::vector<LearnedItem> file = {item33(Kind::Model, "a.glb", LearnedWhen::Start), item33(Kind::Model, "b.glb", LearnedWhen::Start),
                                         item33(Kind::Sound, "late.ogg", LearnedWhen::Update)};
        // {a, b} contre {a, c, d} : b, c, d diffèrent sur 4 : remise à zéro.
        const std::vector<LearnedItem> pass = {item33(Kind::Model, "a.glb", LearnedWhen::Start), item33(Kind::Model, "c.glb", LearnedWhen::Start),
                                               item33(Kind::Model, "d.glb", LearnedWhen::Desync)};
        const detail::LearnedMerge merged = detail::mergeLearned(file, pass, {});
        CHECK(merged.reset);
        CHECK(merged.differ == 3);
        CHECK(merged.compared == 4);
        CHECK(file == pass); // le son appris plus tard est oublié aussi

        // Moitié exacte : affinage (plus de la moitié seulement).
        std::vector<LearnedItem> half = {item33(Kind::Model, "a.glb", LearnedWhen::Start)};
        CHECK_FALSE(detail::mergeLearned(half, {item33(Kind::Model, "a.glb", LearnedWhen::Start), item33(Kind::Model, "b.glb", LearnedWhen::Start)}, {}).reset);
        // Une scène qui ne charge plus rien au début : tout diffère.
        std::vector<LearnedItem> empty = {item33(Kind::Model, "a.glb", LearnedWhen::Start)};
        CHECK(detail::mergeLearned(empty, {}, {}).reset);
        CHECK(empty.empty());
    }

    TEST_CASE("API-33 OROSMO_PRELOAD: read as make does (config.mk, config.local.mk, environment)")
    {
        CHECK(detail::makeVariable({"OROSMO_PRELOAD ?= learn test # comment\n"}, "OROSMO_PRELOAD", std::nullopt) == "learn test");
        CHECK(detail::makeVariable({"OROSMO_PRELOAD ?= learn test\n", "OROSMO_PRELOAD := off\n"}, "OROSMO_PRELOAD", std::nullopt) == "off");
        CHECK(detail::makeVariable({"OROSMO_PRELOAD ?= learn test\n"}, "OROSMO_PRELOAD", "learn") == "learn"); // l'environnement d'abord
        CHECK(detail::makeVariable({"OROSMO_PRELOAD := learn\n"}, "OROSMO_PRELOAD", "off") == "learn");        // `:=` l'emporte
        CHECK(detail::makeVariable({"OROSMO_PRELOAD = learn\nOROSMO_PRELOAD += test\n"}, "OROSMO_PRELOAD", std::nullopt) == "learn test");
        CHECK_FALSE(detail::makeVariable({"OROSMO_PRELOADED := x\n# OROSMO_PRELOAD := off\n"}, "OROSMO_PRELOAD", std::nullopt).has_value());

        const detail::PreloadSetting both = detail::parsePreloadSetting("learn test");
        CHECK((both.learn && both.test && both.unknown.empty()));
        const detail::PreloadSetting off = detail::parsePreloadSetting("off");
        CHECK((!off.learn && !off.test));
        const detail::PreloadSetting odd = detail::parsePreloadSetting("learn tset");
        CHECK((odd.learn && !odd.test));
        CHECK(odd.unknown == std::vector<std::string>{"tset"});
    }

    TEST_CASE("API-33 Game: what was learned, before run ; --check-preload names the scenes never analysed, without a window")
    {
        tests::TempDir directory{"api33"};
        const fs::path assets = directory.path / "assets";
        writeFile33(assets / "preload.learned.json",
                    R"({"version": 1, "scenes": {"level": [{"kind": "model", "name": "tree.glb", "copies": 2, "when": "start"},)"
                    R"( {"kind": "sound", "name": "wind.ogg", "when": "update"}], "menu": []}})");
        char program[] = "game";
        char check[] = "--check-preload";
        char *argv[] = {program, check, nullptr};
        Game game("api-33", 2, argv);
        game.setAssetDirectory(assets);
        game.addScene("menu", [] { return std::make_unique<Scene>(); });
        game.addScene("level", [] { return std::make_unique<Scene>(); });
        game.addScene("credits", [] { return std::make_unique<Scene>(); });
        CHECK(game.learnedPreloadFile() == assets / "preload.learned.json");
        const Preload level = game.learnedPreload("level");
        REQUIRE(level.items().size() == 2);
        CHECK(level.items()[0].kind == Kind::Model);
        CHECK(level.items()[0].name == "tree.glb");
        CHECK(level.items()[0].copies == 2);
        CHECK(level.items()[1].kind == Kind::Sound);
        CHECK(game.sceneAnalysed("menu"));
        CHECK_FALSE(game.sceneAnalysed("credits"));
        CHECK(game.scenesNotAnalysed() == std::vector<std::string>{"credits"});

        std::ostringstream err;
        std::streambuf *old = std::cerr.rdbuf(err.rdbuf());
        const int code = game.run("menu");
        std::cerr.rdbuf(old);
        CHECK(code == EXIT_SUCCESS);
        CHECK(err.str().find("never analysed") != std::string::npos);
        CHECK(err.str().find("credits") != std::string::npos);
        CHECK(err.str().find("level") == std::string::npos);
    }
}

// ── GPU : une partie qui apprend ─────────────────────────────────────────────

namespace
{

struct Files33
{
    static inline std::string tree;  // modèle de `start`, deux fois
    static inline std::string far;   // modèle de `update`
    static inline std::string stone; // texture de `start`
    static inline std::string music; // son de `update`
    static inline const Game *game = nullptr; // pour lire `loadStats` depuis la scène
};

struct Seen33
{
    std::string change;     // demandé au prochain `update`
    bool other = false;     // `start` charge autre chose (remise à zéro)
    bool lateObject = true; // `update` charge l'objet de la borne
    int updates = 0;
    LoadStats atStart{};    // `loadStats` vus au début de `start`
    LoadStats afterUpdate{}; // après le troisième `update`
};

struct Menu33 : Scene
{
    void start() override { plane({.size = {10.0f, 1.0f, 10.0f}}); }
    void update(float) override
    {
        if (Seen33 &seen = data<Seen33>(); !seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

// `start` : un modèle deux fois et une forme texturée ; `desyncStart` : un objet et un groupe ; au troisième `update` : un autre
// modèle, la musique et l'objet de la borne.
struct Level33 : Scene
{
    void start() override
    {
        Seen33 &seen = data<Seen33>();
        seen.atStart = Files33::game->loadStats();
        seen.updates = 0;
        sunLight({-0.5f, -0.8f, -0.4f});
        if (seen.other)
        {
            model(Files33::far);
            return;
        }
        model(Files33::tree, {.position = {-2.0f, 0.0f, 0.0f}});
        model(Files33::tree, {.position = {2.0f, 0.0f, 0.0f}});
        cube({.position = {0.0f, 0.5f, -3.0f}, .texture = Files33::stone});
    }
    void desyncStart() override
    {
        if (data<Seen33>().other)
            return;
        object("props/rocher", {.position = {3.0f, 0.0f, 0.0f}});
        loadGroup("rochers");
    }
    void update(float) override
    {
        Seen33 &seen = data<Seen33>();
        if (++seen.updates == 3)
        {
            model(Files33::far, {.position = {0.0f, 0.0f, 4.0f}});
            playMusic(Files33::music);
            if (seen.lateObject)
                object("props/borne");
            seen.afterUpdate = Files33::game->loadStats();
        }
        if (!seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

app::ApplicationSettings settings33(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-33 test";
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

// Un dossier d'assets à soi (le fichier appris y est écrit), copié de l'exemple complet.
struct Project33
{
    tests::TempDir directory{"api33"};
    fs::path assets = directory.path / "assets";
    Project33()
    {
        fs::copy(tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets", assets, fs::copy_options::recursive);
        Files33::tree = (assets / "props" / "rocher.glb").string();
        Files33::far = (assets / "props" / "rocher_loin.glb").string();
        Files33::stone = (assets / "props" / "pierre.png").string();
        Files33::music = (directory.path / "tone.wav").string();
        tests::writeConstantWav(Files33::music, 0.5f);
    }
    fs::path file() const { return assets / "preload.learned.json"; }
    detail::LearnedScenes learned() const
    {
        auto read = detail::parseLearned(readFile33(file()));
        REQUIRE(read.has_value());
        return *read;
    }
};

struct Driven33
{
    orosmo::core::ManualClock clock;
    std::unique_ptr<Game> game;
    std::unique_ptr<app::Application> application;

    Driven33(rhi::Backend backend, const Project33 &project, bool learn = true)
    {
        game = std::make_unique<Game>(settings33(backend, &clock));
        game->setAssetDirectory(project.assets).setAssetFiles(AssetFiles::Sources);
        game->enableShadows();
        game->setLearnPreload(learn);
        game->addScene<Menu33>("menu").addScene<Level33>("level");
        Files33::game = game.get();
    }
    ~Driven33() { game->detach(); }
    Driven33(const Driven33 &) = delete;
    Driven33 &operator=(const Driven33 &) = delete;

    Seen33 &seen() { return game->data<Seen33>(); }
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
    // Le niveau joué quelques images (son `update` 3 charge le reste), puis le menu : la passe est écrite.
    void playLevel()
    {
        seen().change = "level";
        frames(2);
        REQUIRE(game->sceneName() == "level");
        frames(30);
        seen().change = "menu";
        frames(2);
        REQUIRE(game->sceneName() == "menu");
    }
};

std::vector<std::pair<Kind, LearnedWhen>> shape33(const std::vector<LearnedItem> &items)
{
    std::vector<std::pair<Kind, LearnedWhen>> out;
    for (const LearnedItem &item : items)
        out.emplace_back(item.kind, item.when);
    return out;
}

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-33 learning: start, desyncStart and update noted in order of first use, written when the scene ends")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project33 project;
            {
                Driven33 d(backend, project);
                const Said33 never{"never analysed"};
                d.start("menu");
                CHECK(never.now() == 1); // ni menu ni niveau dans un fichier qui n'existe pas
                d.frame();
                CHECK_FALSE(fs::exists(project.file())); // écrit à la fin d'une scène
                d.playLevel();
                REQUIRE(fs::exists(project.file()));
                const detail::LearnedScenes learned = project.learned();
                REQUIRE(learned.contains("level"));
                REQUIRE(learned.contains("menu")); // quitté : analysé, rien à charger
                CHECK(learned.at("menu").empty());
                const std::vector<LearnedItem> &level = learned.at("level");
                CHECK(names33(level) == std::vector<std::string>{Files33::tree, Files33::stone, "props/rocher", "rochers", Files33::far,
                                                                  Files33::music, "props/borne"});
                CHECK(shape33(level) == std::vector<std::pair<Kind, LearnedWhen>>{
                                            {Kind::Model, LearnedWhen::Start},    {Kind::Texture, LearnedWhen::Start},
                                            {Kind::Object, LearnedWhen::Desync},  {Kind::Group, LearnedWhen::Desync},
                                            {Kind::Model, LearnedWhen::Update},   {Kind::Sound, LearnedWhen::Update},
                                            {Kind::Object, LearnedWhen::Update}});
                CHECK(level[0].copies == 2); // deux `model` dans `start`
                CHECK(d.game->sceneAnalysed("level"));
                CHECK(d.game->scenesNotAnalysed().empty());
                CHECK(d.game->error().empty());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            // Le même jeu, sans apprendre : le fichier ne change pas (le jeu final ne l'écrit jamais).
            const std::string before = readFile33(project.file());
            {
                Driven33 d(backend, project, false);
                d.seen() = {};
                d.seen().lateObject = false;
                d.start("menu");
                d.frame();
                d.playLevel();
                CHECK(d.game->error().empty());
            }
            CHECK(readFile33(project.file()) == before);
        }
    }

    TEST_CASE("API-33 refined from one run to the next ; learned again when start changed too much or the file was deleted")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project33 project;
            Driven33 d(backend, project);
            d.seen().lateObject = false; // première partie : pas la borne
            d.start("menu");
            d.frame();
            d.playLevel();
            CHECK(names33(project.learned().at("level")).size() == 6);
            const std::string first = readFile33(project.file());

            // La même partie : rien de neuf, le fichier n'est pas réécrit (mêmes octets).
            d.playLevel();
            CHECK(readFile33(project.file()) == first);

            // Le joueur atteint la borne : ajoutée, le reste gardé.
            d.seen().lateObject = true;
            d.playLevel();
            const std::vector<LearnedItem> refined = project.learned().at("level");
            CHECK(refined.size() == 7);
            CHECK(refined.back().name == "props/borne");

            // `start` ne charge plus du tout la même chose : appris de nouveau depuis cette partie.
            const Said33 tooMuch{"changed too much"};
            d.seen().other = true;
            d.seen().lateObject = false;
            d.playLevel();
            CHECK(tooMuch.now() == 1);
            CHECK(names33(project.learned().at("level")) == std::vector<std::string>{Files33::far, Files33::music});

            // Le fichier supprimé à la main : on repart de rien (la première fin de scène, celle du menu, écrit le menu seul).
            fs::remove(project.file());
            const Said33 deleted{"was deleted"};
            d.seen().other = false;
            d.seen().change = "level";
            d.frames(2);
            REQUIRE(d.game->sceneName() == "level");
            CHECK(deleted.now() == 1);
            const detail::LearnedScenes alone = project.learned();
            CHECK(alone.size() == 1);
            CHECK(alone.contains("menu"));
            d.frames(30);
            d.seen().change = "menu";
            d.frames(2);
            CHECK(deleted.now() == 1);
            const detail::LearnedScenes again = project.learned();
            CHECK(again.size() == 2);
            CHECK(again.at("level").size() == 6);
            CHECK(d.game->error().empty());
        }
    }

    TEST_CASE("API-33 the automatic test plays every scene, learns them, then quits")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project33 project;
            Driven33 d(backend, project, false); // le test apprend même quand l'apprentissage est coupé
            d.game->testScenes(5);
            d.start("menu");
            CHECK(d.game->testingScenes());
            for (int i = 0; i < 200 && d.game->testingScenes(); ++i)
                d.frame();
            CHECK_FALSE(d.game->testingScenes());
            CHECK(d.game->error().empty());
            const detail::LearnedScenes learned = project.learned();
            CHECK(learned.size() == 2);
            REQUIRE(learned.contains("level"));
            // Cinq images sans entrée : `start`, `desyncStart` et le troisième `update` ; rien n'est manqué ici.
            CHECK(names33(learned.at("level")).size() == 7);
            CHECK(d.game->sceneName() == "level");
        }
    }

    TEST_CASE("API-33 a scene is prepared from the learned file : nothing is read when it starts, nor later in its update")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project33 project;
            {
                Driven33 d(backend, project);
                d.start("menu");
                d.frame();
                d.playLevel();
            }
            for (const bool startAnyway : {false, true})
            {
                CAPTURE(startAnyway);
                Driven33 d(backend, project, false); // comme le jeu final : il lit le fichier, il n'apprend pas
                d.game->setPrepareBudget(0.0f);
                d.seen() = {};
                d.start("menu");
                d.frame();
                const LoadStats before = d.game->loadStats();
                if (startAnyway)
                {
                    // Le changement attend la préparation (rien dans `preload` : seul le fichier appris la demande).
                    d.game->setWhileLoading(WhileLoading::StartAnyway);
                    d.seen().change = "level";
                    d.frames(2);
                    CHECK(d.game->loadingTarget() == "level");
                }
                else
                {
                    d.game->prepareScene("level");
                    for (int i = 0; i < 3000 && !d.game->sceneReady("level"); ++i)
                        d.frame();
                    REQUIRE(d.game->sceneReady("level"));
                    d.seen().change = "level";
                }
                for (int i = 0; i < 3000 && d.seen().updates < 4; ++i)
                    d.frame();
                REQUIRE(d.seen().updates >= 4);
                CHECK(d.seen().atStart.fromFiles == before.fromFiles);
                CHECK(d.seen().afterUpdate.fromFiles == before.fromFiles); // le modèle et l'objet de `update` aussi
                CHECK(d.seen().afterUpdate.fromPreparation > before.fromPreparation);
                CHECK(d.game->error().empty());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
        }
    }
}
