// API-33 / API-36 : le préchargement appris en jouant, un fichier par scène. Sans GPU : la fusion de deux passes (`start` et
// `desyncStart` remplacés par la passe, appris de nouveau quand plus d'un tiers change ou avec `relearn`, sinon le plus grand
// `copies`), l'ancien fichier unique (ce que `update` utilisait oublié), le réglage OROSMO_PRELOAD (config.mk, config.local.mk,
// environnement), `learnedPreload` / `sceneAnalysed` / `scenesNotAnalysed` avant `run`, `--check-preload` (sans fenêtre ; sources et
// `.asset`, fichiers d'aucune scène). GPU (headless, OpenGL et Vulkan) : ce que chargent `start` et `desyncStart` est noté dans
// l'ordre de première utilisation et écrit à la fin de la scène dans son fichier, rien de `update` ; affinage d'une partie à l'autre,
// `relearn`, fichier supprimé à la main ; ancien fichier converti et fichier d'aucune scène signalé au démarrage ; test automatique
// (`testScenes`, `testNewScenes`) ; préparation d'après le fichier : la scène n'attend que la partie `start`, la partie `desyncStart`
// arrive en arrière-plan, plus lentement (`setPrepareDesyncBudget`) tant que la scène n'est pas la scène courante.
#include <doctest/doctest.h>

#include "audio/test_sounds.hpp"
#include "renderer/repo_paths.hpp"
#include "rhi/backends.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/app/simple_learn.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/time.hpp>
#include <orosmo/orosmo.hpp>

#include <algorithm>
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
namespace as = orosmo::assets;
namespace rhi = orosmo::rhi;
namespace fs = std::filesystem;
using detail::LearnedItem;
using detail::LearnedScene;
using AKind = orosmo::assets::PreloadKind;

namespace
{

LearnedItem item36(AKind kind, std::string name, int copies = 1) { return {.kind = kind, .name = std::move(name), .copies = copies}; }

LearnedScene scene36(std::vector<LearnedItem> start, std::vector<LearnedItem> desync = {})
{
    LearnedScene out;
    out.scene = "level";
    out.start = std::move(start);
    out.desync = std::move(desync);
    return out;
}

std::vector<std::string> names36(const std::vector<LearnedItem> &items)
{
    std::vector<std::string> out;
    for (const LearnedItem &item : items)
        out.push_back(item.name);
    return out;
}

std::string readFile36(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void writeFile36(const fs::path &file, std::string_view text)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

// Les messages qui contiennent `text`, répétitions comprises (on compte la différence).
std::size_t said36(std::string_view text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
        count += record.message.find(text) != std::string::npos ? record.repetition : 0;
    return count;
}

struct Said36
{
    std::string text;
    std::size_t before = said36(text);
    std::size_t now() const { return said36(text) - before; }
};

} // namespace

TEST_SUITE("app/simple")
{
    TEST_CASE("API-36 merge: start and desyncStart those of the pass ; more than a third changed or relearn : learned again")
    {
        const LearnedItem a = item36(AKind::Model, "a.glb", 2);
        const LearnedItem b = item36(AKind::Texture, "b.png");
        const LearnedItem c = item36(AKind::Group, "c");
        const LearnedItem d = item36(AKind::Sound, "d.ogg");

        // Première fois : la passe telle quelle.
        LearnedScene file = scene36({});
        detail::LearnedMerge merged = detail::mergeLearned(file, scene36({a, b}, {c}));
        CHECK_FALSE(merged.reset); // rien de connu : on ajoute
        CHECK(merged.added == 3);
        CHECK(file == scene36({a, b}, {c}));

        // Un élément ajouté, ordre et partie de la passe ; `copies` : le plus grand des deux (moins d'un tiers change).
        merged = detail::mergeLearned(file, scene36({b, item36(AKind::Model, "a.glb", 1)}, {c, d}));
        CHECK_FALSE(merged.reset);
        CHECK(merged.differ == 1);
        CHECK(merged.compared == 4);
        CHECK(names36(file.start) == std::vector<std::string>{"b.png", "a.glb"});
        CHECK(file.start[1].copies == 2); // la partie précédente en faisait deux
        CHECK(names36(file.desync) == std::vector<std::string>{"c", "d.ogg"});

        // Ce que la passe n'a pas utilisé est retiré (un jeu qui ne charge qu'une voiture garde la dernière) ; un tiers pile :
        // affinage.
        file = scene36({a, b}, {c});
        merged = detail::mergeLearned(file, scene36({a, b}));
        CHECK_FALSE(merged.reset);
        CHECK(merged.dropped == 1);
        CHECK(merged.differ * 3 == merged.compared);
        CHECK(file == scene36({a, b}));

        // Plus d'un tiers : appris de nouveau, `copies` de la passe.
        file = scene36({a, b}, {c});
        merged = detail::mergeLearned(file, scene36({item36(AKind::Model, "a.glb", 1), d}));
        CHECK(merged.reset);
        CHECK(merged.differ == 3);
        CHECK(merged.compared == 4);
        CHECK(file == scene36({item36(AKind::Model, "a.glb", 1), d}));
        // Un remplacé sur trois : 2 sur 4 diffèrent, plus d'un tiers (l'ancienne règle, la moitié, ne l'aurait pas vu).
        file = scene36({a, b, c});
        CHECK(detail::mergeLearned(file, scene36({a, b, d})).reset);
        // Un remplacé sur six : 2 sur 7.
        file = scene36({a, b, c, item36(AKind::Model, "e.glb"), item36(AKind::Model, "f.glb"), item36(AKind::Model, "g.glb")});
        CHECK_FALSE(detail::mergeLearned(file, scene36({a, b, c, item36(AKind::Model, "e.glb"), item36(AKind::Model, "f.glb"), d})).reset);
        // `relearn` : la passe, même sans changement (copies comprises).
        file = scene36({a, b}, {c});
        merged = detail::mergeLearned(file, scene36({item36(AKind::Model, "a.glb", 1), b}, {c}), true);
        CHECK(merged.reset);
        CHECK(merged.differ == 0);
        CHECK(file.start[0].copies == 1);
        // Une scène qui ne charge plus rien : tout diffère.
        file = scene36({a});
        CHECK(detail::mergeLearned(file, scene36({})).reset);
        CHECK(file.start.empty());
    }

    TEST_CASE("API-36 the old file (one for all scenes) : read to be converted, what update used dropped")
    {
        auto old = detail::parseLegacyLearned(
            R"({"version": 1, "about": "x", "scenes": {"level": [{"kind": "model", "name": "tree.glb", "copies": 2, "when": "start"},)"
            R"( {"kind": "group", "name": "rocks", "when": "desync"}, {"kind": "sound", "name": "wind.ogg", "when": "update"},)"
            R"( {"kind": "texture", "name": "t.png"}], "menu": []}})");
        REQUIRE(old.has_value());
        REQUIRE(old->size() == 2);
        const LearnedScene &level = old->at("level");
        CHECK(level.scene == "level");
        CHECK(level.start == std::vector<LearnedItem>{item36(AKind::Model, "tree.glb", 2), item36(AKind::Texture, "t.png")});
        CHECK(level.desync == std::vector<LearnedItem>{item36(AKind::Group, "rocks")});
        CHECK(old->at("menu").start.empty());
        CHECK_FALSE(detail::parseLegacyLearned("not json").has_value());
        CHECK_FALSE(detail::parseLegacyLearned(R"({"version": 2, "scenes": {}})").has_value());
        CHECK_FALSE(detail::parseLegacyLearned(R"({"version": 1, "scenes": {"a": [{"kind": "model", "name": "x", "when": "later"}]}})")
                        .has_value());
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

    TEST_CASE("API-36 Game: one file per scene, before run ; --check-preload names the scenes never analysed and the files of no scene")
    {
        tests::TempDir directory{"api36"};
        const fs::path assets = directory.path / "assets";
        LearnedScene level = scene36({item36(AKind::Model, "tree.glb", 2)}, {item36(AKind::Sound, "wind.ogg")});
        LearnedScene menu;
        menu.scene = "menu";
        LearnedScene gone;
        gone.scene = "old-level";
        writeFile36(assets / "preload" / "level.preload.json", as::writePreloadSource(level));
        writeFile36(assets / "preload" / "menu.preload.json", as::writePreloadSource(menu));
        writeFile36(assets / "preload" / "old-level.preload.json", as::writePreloadSource(gone));
        fs::create_directories(directory.path / "out" / "preload");
        for (const LearnedScene *scene : {&level, &menu, &gone})
        {
            const auto bytes = as::compilePreload(*scene);
            REQUIRE(bytes.has_value());
            std::ofstream(directory.path / "out" / "preload" / (scene->scene + ".preload.asset"), std::ios::binary)
                .write(reinterpret_cast<const char *>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        }

        for (const bool compiled : {false, true})
        {
            CAPTURE(compiled);
            char program[] = "game";
            char check[] = "--check-preload";
            char *argv[] = {program, check, nullptr};
            Game game("api-36", 2, argv);
            game.setAssetDirectory(compiled ? directory.path / "out" : assets);
            game.setAssetFiles(compiled ? AssetFiles::Compiled : AssetFiles::Sources);
            game.addScene("menu", [] { return std::make_unique<Scene>(); });
            game.addScene("level", [] { return std::make_unique<Scene>(); });
            game.addScene("credits", [] { return std::make_unique<Scene>(); });
            game.addScene("Boss 2", [] { return std::make_unique<Scene>(); });
            CHECK(game.learnedPreloadFile("level") ==
                  (compiled ? directory.path / "out" / "preload" / "level.preload.asset" : assets / "preload" / "level.preload.json"));
            CHECK(game.learnedPreloadFile("Boss 2").filename().string().starts_with("Boss 2.preload.")); // API-38 : le nom lisible
            const Preload learned = game.learnedPreload("level");                                        // `start`, puis `desyncStart`
            REQUIRE(learned.items().size() == 2);
            CHECK(learned.items()[0].kind == Preload::Kind::Model);
            CHECK(learned.items()[0].name == "tree.glb");
            CHECK(learned.items()[0].copies == 2);
            CHECK(learned.items()[1].kind == Preload::Kind::Sound);
            CHECK(game.sceneAnalysed("menu"));
            CHECK_FALSE(game.sceneAnalysed("credits"));
            CHECK(game.scenesNotAnalysed() == std::vector<std::string>{"Boss 2", "credits"});

            std::ostringstream err;
            std::streambuf *old = std::cerr.rdbuf(err.rdbuf());
            const int code = game.run("menu");
            std::cerr.rdbuf(old);
            CHECK(code == EXIT_SUCCESS);
            CHECK(err.str().find("never analysed") != std::string::npos);
            CHECK(err.str().find("credits") != std::string::npos);
            CHECK(err.str().find("level,") == std::string::npos);
            CHECK(err.str().find("old-level.preload.") != std::string::npos); // le fichier d'aucune scène
            CHECK(err.str().find("the file of no scene") != std::string::npos);
        }
    }

    TEST_CASE(
        "API-38 run refuses, before the window, scene names that differ only by case or cannot be file names, and says what to change")
    {
        const auto refused = [](const std::vector<std::string> &names, const std::vector<std::string> &said)
        {
            CAPTURE(names.size());
            Game game("api-38");
            for (const std::string &name : names)
                game.addScene(name, [] { return std::make_unique<Scene>(); });
            std::ostringstream err;
            std::streambuf *old = std::cerr.rdbuf(err.rdbuf());
            const int code = game.run(names.front());
            std::cerr.rdbuf(old);
            CAPTURE(err.str());
            CHECK(code == EXIT_FAILURE);
            for (const std::string &text : said)
                CHECK(err.str().find(text) != std::string::npos);
        };
        refused({"menu", "Menu"}, {"\"Menu\" and \"menu\"", "differ only by case", "rename one of them"});
        refused({"Niveau \xC3\xA9t\xC3\xA9", "NIVEAU \xC3\x89T\xC3\x89"}, {"differ only by case"});
        refused({"menu", "menu/options"}, {"\"menu/options\"", "'/'", "remove or replace it"});
        refused({"menu", "con"}, {"a reserved file name on Windows", "\"con_\" for instance"});
        refused({"menu", "level "}, {"ends with a space"});
        refused({"menu", "a..b", ".."}, {"\"..\"", "starts with '.'"});
    }

    TEST_CASE("API-38 a compiled build reads an old %XX .preload.asset when the new one is not there")
    {
        tests::TempDir directory{"api38"};
        const fs::path out = directory.path / "out";
        LearnedScene boss = scene36({item36(AKind::Model, "boss.glb", 3)});
        boss.scene = "Boss 2";
        const auto bytes = as::compilePreload(boss);
        REQUIRE(bytes.has_value());
        fs::create_directories(out / "preload");
        std::ofstream(out / "preload" / "%42oss%202.preload.asset", std::ios::binary)
            .write(reinterpret_cast<const char *>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        Game game("api-38");
        game.setAssetDirectory(out).setAssetFiles(AssetFiles::Compiled);
        game.addScene("Boss 2", [] { return std::make_unique<Scene>(); });
        CHECK(game.learnedPreloadFile("Boss 2") == out / "preload" / "%42oss%202.preload.asset");
        const Preload learned = game.learnedPreload("Boss 2");
        REQUIRE(learned.items().size() == 1);
        CHECK(learned.items()[0].name == "boss.glb");
        CHECK(learned.items()[0].copies == 3);
        // Compilé de nouveau sous le nouveau nom : celui-là est lu.
        std::ofstream(out / "preload" / "Boss 2.preload.asset", std::ios::binary)
            .write(reinterpret_cast<const char *>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        CHECK(game.learnedPreloadFile("Boss 2") == out / "preload" / "Boss 2.preload.asset");
        CHECK(game.learnedPreloadFile("a/b").empty()); // un nom refusé : pas de fichier
    }
}

// ── GPU : une partie qui apprend ─────────────────────────────────────────────

namespace
{

struct Files36
{
    static inline std::string tree;           // modèle de `start`, deux fois
    static inline std::string far;            // modèle de `update`
    static inline std::string stone;          // texture de `start`
    static inline std::string music;          // son de `update`
    static inline const Game *game = nullptr; // pour lire `loadStats` depuis la scène
};

struct Seen36
{
    std::string change; // demandé au prochain `update`
    bool other = false; // `start` charge autre chose (remise à zéro)
    bool fewer = false; // `start` fait l'arbre une fois au lieu de deux
    bool late = true;   // `update` charge un modèle, la musique et l'objet de la borne
    int updates = 0;
    LoadStats atStart{};              // `loadStats` vus au début de `start`
    bool desyncAtFirstUpdate = false; // `desyncReady()` au premier `update`
    bool desyncDone = false;
    LoadStats afterDesync{}; // quand `desyncReady()` est devenu vrai
    // API-40 (G810) : `desyncStart` ne demande que l'objet ; au troisième `update`, l'objet puis le groupe, comptés.
    bool onlyObject = false;
    int objectFromFiles = -1; // fichiers lus par `object("props/rocher")` au troisième `update`
    int groupFromFiles = -1;  // et par `loadGroup("rochers")`
};

struct Menu36 : Scene
{
    void start() override { plane({.size = {10.0f, 1.0f, 10.0f}}); }
    void update(float) override
    {
        if (Seen36 &seen = data<Seen36>(); !seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

// `start` : un modèle deux fois et une forme texturée ; `desyncStart` : un objet et un groupe ; au troisième `update` : un autre
// modèle, la musique et l'objet de la borne (jamais appris).
struct Level36 : Scene
{
    void start() override
    {
        Seen36 &seen = data<Seen36>();
        seen.atStart = Files36::game->loadStats();
        seen.updates = 0;
        seen.desyncDone = false;
        sunLight({-0.5f, -0.8f, -0.4f});
        if (seen.other)
        {
            model(Files36::far);
            return;
        }
        model(Files36::tree, {.position = {-2.0f, 0.0f, 0.0f}});
        if (!seen.fewer)
            model(Files36::tree, {.position = {2.0f, 0.0f, 0.0f}});
        cube({.position = {0.0f, 0.5f, -3.0f}, .texture = Files36::stone});
    }
    void desyncStart() override
    {
        if (data<Seen36>().other)
            return;
        object("props/rocher", {.position = {3.0f, 0.0f, 0.0f}});
        if (!data<Seen36>().onlyObject)
            loadGroup("rochers");
    }
    void update(float) override
    {
        Seen36 &seen = data<Seen36>();
        if (++seen.updates == 1)
            seen.desyncAtFirstUpdate = desyncReady();
        if (!seen.desyncDone && desyncReady())
        {
            seen.desyncDone = true;
            seen.afterDesync = Files36::game->loadStats();
        }
        if (seen.updates == 3 && seen.onlyObject)
        {
            const std::uint64_t before = Files36::game->loadStats().fromFiles;
            object("props/rocher", {.position = {-3.0f, 0.0f, 0.0f}});
            const std::uint64_t between = Files36::game->loadStats().fromFiles;
            loadGroup("rochers", Placement{.position = Vec3{0.0f, 0.0f, -6.0f}});
            seen.objectFromFiles = static_cast<int>(between - before);
            seen.groupFromFiles = static_cast<int>(Files36::game->loadStats().fromFiles - between);
        }
        if (seen.updates == 3 && seen.late)
        {
            model(Files36::far, {.position = {0.0f, 0.0f, 4.0f}});
            playMusic(Files36::music);
            object("props/borne");
        }
        if (!seen.change.empty())
            changeScene(std::exchange(seen.change, {}));
    }
};

app::ApplicationSettings settings36(rhi::Backend backend, const orosmo::core::IClock *clock)
{
    app::ApplicationSettings s;
    s.title = "api-36 test";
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

// Un dossier d'assets à soi (les fichiers appris y sont écrits), copié de l'exemple complet.
struct Project36
{
    tests::TempDir directory{"api36"};
    fs::path assets = directory.path / "assets";
    Project36()
    {
        fs::copy(tests::repoRoot(__FILE__) / "tools" / "engine-sdk" / "examples" / "complet" / "assets", assets,
                 fs::copy_options::recursive);
        fs::remove_all(assets / "preload"); // l'exemple a les siens
        Files36::tree = (assets / "props" / "rocher.glb").string();
        Files36::far = (assets / "props" / "rocher_loin.glb").string();
        Files36::stone = (assets / "props" / "pierre.png").string();
        Files36::music = (directory.path / "tone.wav").string();
        tests::writeConstantWav(Files36::music, 0.5f);
    }
    fs::path file(std::string_view scene) const { return assets / "preload" / (std::string(scene) + ".preload.json"); }
    LearnedScene learned(std::string_view scene) const
    {
        auto read = as::parsePreloadSource(readFile36(file(scene)), scene);
        REQUIRE(read.has_value());
        return *read;
    }
};

struct Driven36
{
    orosmo::core::ManualClock clock;
    std::unique_ptr<Game> game;
    std::unique_ptr<app::Application> application;

    // `build` : API-35, les tests sont compilés avec NDEBUG (une version finale par défaut) : le jeu d'un debug est donné.
    Driven36(rhi::Backend backend, const Project36 &project, bool learn = true, GameBuild build = GameBuild::Debug)
    {
        game = std::make_unique<Game>(settings36(backend, &clock), 0, nullptr, build);
        game->setAssetDirectory(project.assets).setAssetFiles(AssetFiles::Sources);
        game->enableShadows();
        game->setLearnPreload(learn);
        game->setDebugTools(true); // `relearn` : les outils de debug (les tests lient le moteur en release)
        game->addScene<Menu36>("menu").addScene<Level36>("level");
        Files36::game = game.get();
    }
    ~Driven36() { game->detach(); }
    Driven36(const Driven36 &) = delete;
    Driven36 &operator=(const Driven36 &) = delete;

    Seen36 &seen() { return game->data<Seen36>(); }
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
    // Jusqu'au `update` numéro `n` du niveau.
    void untilLevelUpdates(int n = 1)
    {
        for (int i = 0; i < 3000 && (game->sceneName() != "level" || seen().updates < n); ++i)
            frame();
        REQUIRE(game->sceneName() == "level");
        REQUIRE(seen().updates >= n);
    }
};

} // namespace

TEST_SUITE("app/simple/gpu")
{
    TEST_CASE("API-36 learning: start and desyncStart noted in order of first use, one file per scene, nothing of update")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            {
                Driven36 d(backend, project);
                const Said36 never{"never analysed"};
                d.start("menu");
                CHECK(never.now() == 1); // ni menu ni niveau n'ont de fichier
                d.frame();
                CHECK_FALSE(fs::exists(project.file("menu"))); // écrit à la fin d'une scène
                d.playLevel();
                REQUIRE(fs::exists(project.file("level")));
                REQUIRE(fs::exists(project.file("menu"))); // quitté : analysé, rien à charger
                CHECK(project.learned("menu").start.empty());
                CHECK(project.learned("menu").desync.empty());
                const LearnedScene level = project.learned("level");
                CHECK(level.start ==
                      std::vector<LearnedItem>{item36(AKind::Model, Files36::tree, 2), item36(AKind::Texture, Files36::stone)});
                CHECK(level.desync == std::vector<LearnedItem>{item36(AKind::Object, "props/rocher"), item36(AKind::Group, "rochers")});
                // Ni le modèle, ni la musique, ni la borne de `update` (une voiture choisie en jouant n'est pas préchargée).
                CHECK(readFile36(project.file("level")).find("rocher_loin") == std::string::npos);
                CHECK(readFile36(project.file("level")).find("borne") == std::string::npos);
                CHECK(readFile36(project.file("level")).find("tone.wav") == std::string::npos);
                CHECK(d.game->sceneAnalysed("level"));
                CHECK(d.game->scenesNotAnalysed().empty());
                CHECK(d.game->error().empty());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            // Le même jeu, sans apprendre : les fichiers ne changent pas (le jeu final ne les écrit jamais).
            const std::string before = readFile36(project.file("level"));
            {
                Driven36 d(backend, project, false);
                d.seen() = {};
                d.seen().fewer = true;
                d.start("menu");
                d.frame();
                d.playLevel();
                CHECK(d.game->error().empty());
            }
            CHECK(readFile36(project.file("level")) == before);
        }
    }

    TEST_CASE("API-36 refined from one run to the next ; learned again when a third changed, on relearn, or when the file was deleted")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            Driven36 d(backend, project);
            d.start("menu");
            d.frame();
            d.playLevel();
            const std::string first = readFile36(project.file("level"));
            CHECK(project.learned("level").start[0].copies == 2);

            // La même partie : rien de neuf, le fichier n'est pas réécrit ; l'arbre fait une fois : on garde 2 d'avance.
            d.playLevel();
            CHECK(readFile36(project.file("level")) == first);
            d.seen().fewer = true;
            d.playLevel();
            CHECK(readFile36(project.file("level")) == first);

            // `relearn` : la passe suivante remplace, `copies` compris ; une fois seulement.
            const Said36 again{"learned again (relearn)"};
            d.game->relearn("level");
            d.playLevel();
            CHECK(again.now() == 1);
            CHECK(project.learned("level").start[0].copies == 1);
            d.seen().fewer = false;
            d.playLevel();
            CHECK(again.now() == 1);
            CHECK(project.learned("level").start[0].copies == 2);

            // `start` ne charge plus du tout la même chose : appris de nouveau depuis cette partie.
            const Said36 tooMuch{"changed too much"};
            d.seen().other = true;
            d.playLevel();
            CHECK(tooMuch.now() == 1);
            CHECK(project.learned("level").start == std::vector<LearnedItem>{item36(AKind::Model, Files36::far)});
            CHECK(project.learned("level").desync.empty());

            // Le fichier supprimé à la main : on repart de rien.
            fs::remove(project.file("level"));
            const Said36 deleted{"was deleted"};
            d.seen().other = false;
            d.playLevel();
            CHECK(deleted.now() == 1);
            CHECK(project.learned("level").start.size() == 2);
            CHECK(project.learned("level").desync.size() == 2);
            CHECK(d.game->error().empty());
        }
    }

    TEST_CASE("API-36 relearn: learns even when learning is off ; refused without the debug tools or in the final build")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            {
                Driven36 d(backend, project, false);
                d.game->relearn("level").relearn("nowhere");
                const Said36 unknown{"no scene named nowhere"};
                d.start("menu");
                CHECK(unknown.now() == 1);
                d.frame();
                d.playLevel();
                CHECK(fs::exists(project.file("level")));
                CHECK_FALSE(fs::exists(project.file("menu"))); // seulement la scène demandée
            }
            fs::remove(project.file("level"));
            {
                Driven36 d(backend, project, false);
                d.game->setDebugTools(false);
                d.game->relearnAll();
                const Said36 refused{"the debug tools are off (Game::setDebugTools(false)) : refused, ignored"};
                d.start("menu");
                CHECK(refused.now() == 1);
                d.frame();
                d.playLevel();
                CHECK_FALSE(fs::exists(project.file("level")));
            }
            {
                // API-35 : la version finale du jeu refuse, même avec les outils de debug.
                Driven36 d(backend, project, false, GameBuild::Final);
                CHECK(d.game->build() == GameBuild::Final);
                d.game->relearn("level");
                const Said36 refused{"not in the final build of the game"};
                d.start("menu");
                CHECK(refused.now() == 1);
                d.frame();
                d.playLevel();
                CHECK_FALSE(fs::exists(project.file("level")));
            }
        }
    }

    TEST_CASE("API-36 at the start: the old file converted once, a file of no scene reported")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            const fs::path legacy = project.assets / "preload.learned.json";
            writeFile36(
                legacy,
                R"({"version": 1, "scenes": {"level": [{"kind": "model", "name": "tree.glb", "copies": 2, "when": "start"},)"
                R"( {"kind": "group", "name": "rochers", "when": "desync"}, {"kind": "sound", "name": "wind.ogg", "when": "update"}],)"
                R"( "menu": []}})");
            LearnedScene gone;
            gone.scene = "old-level";
            writeFile36(project.assets / "preload" / "old-level.preload.json", as::writePreloadSource(gone));
            Driven36 d(backend, project, false);
            const Said36 converted{"converted into 2 files"};
            const Said36 orphan{"old-level.preload.json : the file of no scene"};
            d.start("menu");
            CHECK(converted.now() == 1);
            CHECK(orphan.now() == 1);
            CHECK_FALSE(fs::exists(legacy));
            CHECK(project.learned("level").start == std::vector<LearnedItem>{item36(AKind::Model, "tree.glb", 2)});
            CHECK(project.learned("level").desync == std::vector<LearnedItem>{item36(AKind::Group, "rochers")});
            CHECK(project.learned("menu").start.empty());
            CHECK(d.game->sceneAnalysed("level"));
            d.frame();
            CHECK(d.game->error().empty());
        }
    }

    TEST_CASE("API-38 at the start: an old %XX file renamed once to the name of its scene ; capitals and accents give a readable file")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            const std::string ete = "Niveau \xC3\xA9t\xC3\xA9";
            LearnedScene level = scene36({item36(AKind::Model, "tree.glb", 2)});
            const fs::path old = project.assets / "preload" / "level.preload.json"; // sans majuscule : le même nom, rien à faire
            writeFile36(old, as::writePreloadSource(level));
            LearnedScene boss;
            boss.scene = "Boss 2";
            boss.start = {item36(AKind::Model, "boss.glb")};
            writeFile36(project.assets / "preload" / "%42oss%202.preload.json", as::writePreloadSource(boss));
            LearnedScene both;
            both.scene = "Credits";
            writeFile36(project.assets / "preload" / "%43redits.preload.json", as::writePreloadSource(both)); // le nouveau est là aussi
            writeFile36(project.assets / "preload" / "Credits.preload.json", as::writePreloadSource(both));
            Driven36 d(backend, project, true);
            d.game->addScene<Menu36>("Boss 2").addScene<Menu36>(ete).addScene<Menu36>("Credits");
            const Said36 renamed{"%42oss%202.preload.json renamed"};
            const Said36 twice{"%43redits.preload.json: the old name (%XX, before API-38) of scene 'Credits', whose file"};
            d.start("menu");
            CHECK(renamed.now() == 1);
            CHECK(twice.now() == 1);
            CHECK_FALSE(fs::exists(project.assets / "preload" / "%42oss%202.preload.json"));
            REQUIRE(fs::exists(project.file("Boss 2")));
            CHECK(project.learned("Boss 2").start == std::vector<LearnedItem>{item36(AKind::Model, "boss.glb")});
            CHECK(d.game->sceneAnalysed("Boss 2"));
            CHECK(fs::exists(project.assets / "preload" / "%43redits.preload.json")); // laissé : le nouveau l'emporte
            CHECK(fs::exists(old));
            // Une scène au nom accentué, jouée puis quittée : son fichier porte son nom, lisible.
            d.seen().change = ete;
            d.frames(3);
            REQUIRE(d.game->sceneName() == ete);
            d.seen().change = "menu";
            d.frames(3);
            REQUIRE(d.game->sceneName() == "menu");
            CHECK(fs::exists(project.assets / "preload" / as::utf8Path(ete + ".preload.json")));
            CHECK(project.learned(ete).scene == ete);
            // Redémarré : plus rien à renommer.
            d.game->detach();
            d.application.reset();
            const Said36 again{".preload.json renamed"};
            d.start("menu");
            CHECK(again.now() == 0);
            d.frame();
            CHECK(d.game->error().empty());
        }
    }

    TEST_CASE("API-36 the automatic test: every scene, or only those never analysed")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            {
                Driven36 d(backend, project, false); // le test apprend même quand l'apprentissage est coupé
                d.game->testScenes(5);
                d.start("menu");
                CHECK(d.game->testingScenes());
                for (int i = 0; i < 200 && d.game->testingScenes(); ++i)
                    d.frame();
                CHECK_FALSE(d.game->testingScenes());
                CHECK(d.game->error().empty());
                CHECK(fs::exists(project.file("menu")));
                // Cinq images sans entrée : `start` et `desyncStart` ; rien de `update`.
                CHECK(project.learned("level").start.size() == 2);
                CHECK(project.learned("level").desync.size() == 2);
                CHECK(d.game->sceneName() == "level");
            }
            // Seulement les scènes jamais analysées : le menu est joué, le niveau (première scène de `run`) ne l'est pas.
            fs::remove(project.file("menu"));
            const std::string level = readFile36(project.file("level"));
            {
                Driven36 d(backend, project, false);
                d.seen() = {};
                d.seen().other = true; // joué, il changerait son fichier
                d.game->testNewScenes(5);
                d.start("level");
                for (int i = 0; i < 200 && d.game->testingScenes(); ++i)
                    d.frame();
                CHECK_FALSE(d.game->testingScenes());
                CHECK(fs::exists(project.file("menu")));
                CHECK(readFile36(project.file("level")) == level);
                CHECK(d.game->error().empty());
            }
            // Rien à jouer : le jeu s'arrête tout de suite.
            {
                Driven36 d(backend, project, false);
                const Said36 nothing{"nothing to play"};
                d.game->testNewScenes(5);
                d.start("menu");
                CHECK(nothing.now() == 1);
                d.frame();
                CHECK_FALSE(d.game->testingScenes());
            }
        }
    }

    TEST_CASE(
        "API-36 a prepared scene waits for its start part only ; its desyncStart part comes in the background, slower before it starts")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            {
                Driven36 d(backend, project);
                d.start("menu");
                d.frame();
                d.playLevel();
            }
            // Préparée d'avance, budget 0 pour la partie `desyncStart` : prête sans elle, rien de plus tant que le menu joue ; à
            // son début, elle n'attend pas cette partie, qui arrive ensuite en arrière-plan (rien n'est lu par le fil principal).
            for (const bool startAnyway : {false, true})
            {
                CAPTURE(startAnyway);
                Driven36 d(backend, project, false); // comme le jeu final : il lit les fichiers, il n'apprend pas
                d.game->setPrepareDesyncBudget(0.0f);
                d.seen() = {};
                d.seen().late = false;
                d.start("menu");
                d.frame();
                const LoadStats before = d.game->loadStats();
                if (startAnyway)
                {
                    d.game->setWhileLoading(WhileLoading::StartAnyway);
                    d.seen().change = "level";
                }
                else
                {
                    d.game->prepareScene("level");
                    for (int i = 0; i < 3000 && !d.game->sceneReady("level"); ++i)
                        d.frame();
                    REQUIRE(d.game->sceneReady("level"));
                    const SceneProgress progress = d.game->sceneProgress("level");
                    CHECK(progress.desyncTotal == 2);
                    CHECK(progress.desyncDone == 0);
                    CHECK(progress.done == progress.total);
                    d.frames(10);
                    CHECK(d.game->sceneProgress("level").desyncDone == 0);
                    d.seen().change = "level";
                }
                d.untilLevelUpdates();
                CHECK(d.seen().atStart.fromFiles == before.fromFiles); // la partie `start` : préparée
                CHECK_FALSE(d.seen().desyncAtFirstUpdate);             // la partie `desyncStart` : pas attendue
                for (int i = 0; i < 3000 && !d.seen().desyncDone; ++i)
                    d.frame();
                REQUIRE(d.seen().desyncDone);
                CHECK(d.seen().afterDesync.fromFiles == before.fromFiles);
                CHECK(d.seen().afterDesync.arrivedLate == before.arrivedLate + 2);
                CHECK(d.game->error().empty());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
            // Le budget par défaut (1 ms) : la partie `desyncStart` est faite pendant que le menu joue ; `desyncStart` la trouve prête.
            {
                Driven36 d(backend, project, false);
                CHECK(d.game->prepareDesyncBudget() == doctest::Approx(1.0f));
                d.seen() = {};
                d.seen().late = false;
                d.start("menu");
                d.frame();
                const LoadStats before = d.game->loadStats();
                d.game->prepareScene("level");
                for (int i = 0; i < 3000 && d.game->sceneProgress("level").desyncDone < 2; ++i)
                    d.frame();
                CHECK(d.game->sceneReady("level"));
                CHECK(d.game->sceneProgress("level").desyncDone == 2);
                d.seen().change = "level";
                d.untilLevelUpdates();
                CHECK(d.seen().desyncAtFirstUpdate);
                CHECK(d.game->loadStats().arrivedLate == before.arrivedLate);
                CHECK(d.game->loadStats().fromFiles == before.fromFiles);
                CHECK(d.game->error().empty());
            }
            // Pas préparée (première scène) : sa partie `desyncStart` est lue dès son début, en arrière-plan.
            {
                Driven36 d(backend, project, false);
                d.seen() = {};
                d.seen().late = false;
                d.start("level");
                d.untilLevelUpdates();
                for (int i = 0; i < 3000 && !d.seen().desyncDone; ++i)
                    d.frame();
                REQUIRE(d.seen().desyncDone);
                CHECK(d.seen().afterDesync.arrivedLate == 2);
                CHECK(d.game->error().empty());
            }
        }
    }
    TEST_CASE("API-40 (G810) at the end of desyncStart, what the learned file prepared and nobody asked is released ; what it asked stays")
    {
        for (const rhi::Backend backend : tests::backendsToRun())
        {
            CAPTURE(rhi::toString(backend));
            Project36 project;
            {
                Driven36 d(backend, project);
                d.start("menu");
                d.frame();
                d.playLevel(); // learned : `desyncStart` asks the object and the group
            }
            REQUIRE(project.learned("level").desync.size() == 2);
            // `prepared` : the whole `desyncStart` part made in advance (done before the scene starts) ; else the first scene, its
            // part read from its start (pending or being read when `desyncStart` ends).
            for (const bool prepared : {false, true})
            {
                CAPTURE(prepared);
                Driven36 d(backend, project, false);
                d.seen() = {};
                d.seen().late = false;
                d.seen().onlyObject = true; // this time, the group is not asked
                if (prepared)
                {
                    d.start("menu");
                    d.frame();
                    d.game->prepareScene("level");
                    for (int i = 0; i < 3000 && d.game->sceneProgress("level").desyncDone < 2; ++i)
                        d.frame();
                    REQUIRE(d.game->sceneProgress("level").desyncDone == 2);
                    d.seen().change = "level";
                }
                else
                    d.start("level");
                d.untilLevelUpdates(4);
                CHECK(d.seen().desyncDone);           // what was dropped does not keep `desyncReady` false
                CHECK(d.seen().objectFromFiles == 0); // asked : kept, made again without reading its file
                CHECK(d.seen().groupFromFiles >= 1);  // not asked : released, read from its file
                CHECK(d.game->error().empty());
                CHECK(d.application->device().validationErrorCount() == 0);
            }
        }
    }
}
