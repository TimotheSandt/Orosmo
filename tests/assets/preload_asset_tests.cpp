// API-36 : le préchargement d'une scène, un fichier par scène (orosmo/assets/preload_asset.hpp). Sans GPU : API-38, nom de fichier
// = nom lisible de la scène (noms refusés, noms égaux à la casse près refusés, anciens noms %XX repris), source JSON écrite dans un ordre
// fixe et relue identique (erreurs claires, forme minimale qu'un outil peut écrire), `.asset` compilé déterministe et relu identique,
// `buildAssets` qui compile le dossier `preload/` (seul avec `preloadOnly`), retire ce qui reste d'une scène disparue et signale l'ancien
// fichier unique.
#include <doctest/doctest.h>

#include <orosmo/assets/asset_build.hpp>
#include <orosmo/assets/preload_asset.hpp>

#include "../support/temp_dir.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using as::PreloadKind;
using orosmo::core::ErrorCode;

namespace
{

void write36(const fs::path &path, const std::string &text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string read36(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

as::ScenePreload level36()
{
    as::ScenePreload p;
    p.scene = "level";
    p.start = {{PreloadKind::Model, "models/tree.glb", 3}, {PreloadKind::Texture, "textures/ground.png", 1}};
    p.desync = {
        {PreloadKind::Group, "rocks", 1}, {PreloadKind::Sound, "sounds/wind \"loud\".ogg", 1}, {PreloadKind::Object, "props/rock", 2}};
    return p;
}

} // namespace

TEST_SUITE("assets/preload")
{
    TEST_CASE("API-38 file name: the readable name of the scene, capitals and accents kept")
    {
        CHECK(as::preloadFileStem("level") == "level");
        CHECK(as::preloadFileStem("Boss 2") == "Boss 2");
        CHECK(as::preloadFileStem("Niveau \xC3\xA9t\xC3\xA9") == "Niveau \xC3\xA9t\xC3\xA9"); // « Niveau été » en UTF-8
        CHECK(as::preloadFileStem("a.b") == "a.b");                                           // un point au milieu
        CHECK(as::preloadFileStem("console") == "console");
        CHECK(as::preloadFileStem("com0") == "com0");
        CHECK(as::preloadFileStem("") == "");
        for (const std::string scene : {"level", "Boss 2", "MENU", "Niveau \xC3\xA9t\xC3\xA9", "x y.z", "\xCE\xA9mega", "1"})
        {
            CAPTURE(scene);
            CHECK(as::checkSceneName(scene).has_value());
            REQUIRE(as::sceneOfPreloadStem(as::preloadFileStem(scene)).has_value());
            CHECK(*as::sceneOfPreloadStem(as::preloadFileStem(scene)) == scene);
        }
        // Le chemin d'un nom UTF-8, et retour : le même nom (sous Windows sans passer par la page de code).
        const fs::path path = fs::path("preload") / as::utf8Path("Niveau \xC3\xA9t\xC3\xA9.preload.json");
        CHECK(as::utf8Name(path) == "Niveau \xC3\xA9t\xC3\xA9.preload.json");
    }

    TEST_CASE("API-38 scene names refused: characters, ends, reserved names of Windows, length, UTF-8 ; the message says what to change")
    {
        const auto refused = [](std::string_view scene, std::string_view why)
        {
            CAPTURE(scene);
            const auto checked = as::checkSceneName(scene);
            REQUIRE_FALSE(checked.has_value());
            CHECK((checked.error().code == ErrorCode::kInvalidArgument));
            CAPTURE(checked.error().message);
            CHECK(checked.error().message.find(why) != std::string::npos);
            CHECK(as::preloadFileStem(scene).empty());
            CHECK_FALSE(as::sceneOfPreloadStem(scene).has_value());
        };
        refused("", "a scene needs a name");
        for (const char *bad : {"menu/options", "a\\b", "a:b", "a*", "a?", "say \"hi\"", "<a>", "a|b", "50%"})
            refused(bad, "remove or replace it");
        refused(std::string("a\tb"), "control character");
        refused(std::string("a\x7F"), "control character");
        refused(std::string_view("a\0b", 3), "control character");
        refused(".hidden", "starts with '.'");
        refused("..", "starts with '.'");
        refused("level.", "ends with '.'");
        refused("level ", "ends with a space");
        refused(" level", "starts with a space");
        for (const char *reserved :
             {"con", "CON", "Nul", "aux", "prn", "com1", "LPT9", "con.x", "con .x", "conin$", "CONOUT$", "com\xC2\xB9", "lpt\xC2\xB3"})
            refused(reserved, "a reserved file name on Windows");
        refused(std::string(as::kMaxSceneNameBytes + 1, 'a'), "at most 200");
        CHECK(as::checkSceneName(std::string(as::kMaxSceneNameBytes, 'a')).has_value());
        refused("\xC3", "not UTF-8");         // coupé
        refused("\xC0\xAF", "not UTF-8");     // surlong
        refused("\xED\xA0\x80", "not UTF-8"); // demi-paire
        refused("\xFF", "not UTF-8");
        // Le message nomme le caractère et la liste de ce qui est refusé.
        const auto slash = as::checkSceneName("menu/options");
        REQUIRE_FALSE(slash.has_value());
        CHECK(slash.error().message.find("'/'") != std::string::npos);
        CHECK(slash.error().message.find("\"menu/options\"") != std::string::npos);
    }

    TEST_CASE("API-38 two scene names that differ only by case are refused (accents and other alphabets too)")
    {
        CHECK(as::sceneNameKey("Menu") == as::sceneNameKey("MENU"));
        CHECK(as::sceneNameKey("\xC3\x89t\xC3\xA9") == as::sceneNameKey("\xC3\xA9T\xC3\x89")); // Été / éTÉ
        CHECK(as::sceneNameKey("\xCE\xA9") == as::sceneNameKey("\xCF\x89"));                   // Ω / ω
        CHECK(as::sceneNameKey("\xD0\x96") == as::sceneNameKey("\xD0\xB6"));                   // Ж / ж
        CHECK(as::sceneNameKey("\xC5\x81") == as::sceneNameKey("\xC5\x82"));                   // Ł / ł
        CHECK(as::sceneNameKey("a") != as::sceneNameKey("b"));
        CHECK(as::checkSceneNames(std::vector<std::string>{"menu", "level", "Boss 2"}).has_value());
        const auto twice = as::checkSceneNames(std::vector<std::string>{"menu", "level", "Menu", "\xC3\xA9t\xC3\xA9", "\xC3\x89T\xC3\x89"});
        REQUIRE_FALSE(twice.has_value());
        CAPTURE(twice.error().message);
        CHECK(twice.error().message.find("\"Menu\" and \"menu\"") != std::string::npos);
        CHECK(twice.error().message.find("differ only by case") != std::string::npos);
        CHECK(twice.error().message.find("\"\xC3\x89T\xC3\x89\" and \"\xC3\xA9t\xC3\xA9\"") != std::string::npos);
        // Un nom refusé et un doublon : les deux dans le message, une ligne chacun.
        const auto both = as::checkSceneNames(std::vector<std::string>{"a/b", "x", "X"});
        REQUIRE_FALSE(both.has_value());
        CHECK(both.error().message.find("'/'") != std::string::npos);
        CHECK(both.error().message.find('\n') != std::string::npos);
    }

    TEST_CASE("API-38 the old names (%XX, API-36) are recognised, and only them")
    {
        CHECK(as::legacyPreloadFileStem("Boss 2") == "%42oss%202");
        CHECK(as::legacyPreloadFileStem("con") == "%63on");
        CHECK(as::sceneOfLegacyPreloadStem("%42oss%202") == std::optional<std::string>("Boss 2"));
        CHECK(as::sceneOfLegacyPreloadStem("Niveau%20%C3%A9t%C3%A9") == std::nullopt); // `N` en clair : pas la forme écrite
        CHECK(as::sceneOfLegacyPreloadStem("%4Eiveau%20%C3%A9t%C3%A9") == std::optional<std::string>("Niveau \xC3\xA9t\xC3\xA9"));
        CHECK(as::sceneOfLegacyPreloadStem("level") == std::nullopt); // sans `%` : le même nom dans les deux formes
        CHECK(as::sceneOfLegacyPreloadStem("%4coss") == std::nullopt);
        CHECK(as::sceneOfLegacyPreloadStem("%6Cevel") == std::nullopt);
        CHECK(as::sceneOfLegacyPreloadStem("%4") == std::nullopt);
        // `%` est refusé dans un nom de scène : un ancien nom ne peut pas être celui d'une scène d'aujourd'hui.
        CHECK_FALSE(as::sceneOfPreloadStem("%42oss%202").has_value());
    }

    TEST_CASE("API-36 source file: written in a stable order, read back the same, wrong files refused")
    {
        const as::ScenePreload level = level36();
        const std::string text = as::writePreloadSource(level);
        CHECK(text == as::writePreloadSource(level)); // pas d'horloge, pas d'ordre de hachage
        CHECK(text.find("\"version\": 1") != std::string::npos);
        CHECK(text.find("\"scene\": \"level\"") != std::string::npos);
        CHECK(text.find("\"start\"") < text.find("\"desyncStart\""));
        CHECK(text.find("models/tree.glb") < text.find("textures/ground.png")); // dans l'ordre de priorité
        CHECK(text.find("rocks") < text.find("props/rock\""));
        CHECK(text.find("when") == std::string::npos); // plus de moment `update`
        CHECK(text.back() == '\n');
        auto read = as::parsePreloadSource(text, "level");
        REQUIRE(read.has_value());
        CHECK(*read == level);
        CHECK(as::writePreloadSource(*read) == text);

        as::ScenePreload empty;
        empty.scene = "menu";
        const std::string none = as::writePreloadSource(empty);
        CHECK(none.find("\"start\": [],") != std::string::npos);
        CHECK(none.find("\"desyncStart\": []") != std::string::npos);
        REQUIRE(as::parsePreloadSource(none, "menu").has_value());
        CHECK(*as::parsePreloadSource(none, "menu") == empty);

        // Ce qu'un outil écrit au plus simple : sans `about`, `scene`, `copies` ni `desyncStart`.
        auto minimal = as::parsePreloadSource(R"({"version": 1, "start": [{"kind": "model", "name": "a.glb"}]})", "level");
        REQUIRE(minimal.has_value());
        CHECK(minimal->scene == "level");
        REQUIRE(minimal->start.size() == 1);
        CHECK(minimal->start[0] == as::PreloadEntry{PreloadKind::Model, "a.glb", 1});
        CHECK(minimal->desync.empty());
        // Listé deux fois : une fois, à sa première place, le plus grand `copies` ; dans les deux parties : dans `start`.
        auto twice = as::parsePreloadSource(
            R"({"version": 1, "start": [{"kind": "model", "name": "a.glb"}, {"kind": "model", "name": "a.glb", "copies": 4}],
                                                "desyncStart": [{"kind": "model", "name": "a.glb", "copies": 5}, {"kind": "sound", "name": "s.ogg"}]})",
            "level");
        REQUIRE(twice.has_value());
        REQUIRE(twice->start.size() == 1);
        CHECK(twice->start[0].copies == 5);
        REQUIRE(twice->desync.size() == 1);
        CHECK(twice->desync[0].name == "s.ogg");

        const auto refused = [](std::string_view text, std::string_view word)
        {
            auto r = as::parsePreloadSource(text, "level");
            CAPTURE(text);
            REQUIRE_FALSE(r.has_value());
            CHECK(r.error().message.find(word) != std::string::npos);
        };
        refused("not json", "JSON");
        refused(R"({"version": 2})", "version");
        refused(R"({"start": []})", "version");
        refused(R"({"version": 1, "desync": []})", "unknown key \"desync\"");
        refused(R"({"version": 1, "scene": "menu"})", "renamed");
        refused(R"({"version": 1, "start": {}})", "not a list");
        refused(R"({"version": 1, "start": [{"kind": "mesh", "name": "x"}]})", "unknown kind");
        refused(R"({"version": 1, "start": [{"kind": "model"}]})", "without");
        refused(R"({"version": 1, "start": [{"kind": "model", "name": "x", "copies": 0}]})", "copies");
        refused(R"({"version": 1, "start": [{"kind": "model", "name": "x", "when": "start"}]})", "unknown key \"when\"");
    }

    TEST_CASE("API-36 compiled .asset: the same bytes each time, read back the same, wrong files refused")
    {
        const as::ScenePreload level = level36();
        auto bytes = as::compilePreload(level);
        REQUIRE(bytes.has_value());
        auto again = as::compilePreload(level);
        REQUIRE(again.has_value());
        CHECK(*bytes == *again);
        auto read = as::loadPreload(*bytes, "level.preload.asset");
        REQUIRE(read.has_value());
        CHECK(*read == level);
        // Le JSON relu puis compilé : les mêmes octets (la version finale lit ce que le debug a écrit).
        auto fromSource = as::parsePreloadSource(as::writePreloadSource(level), "level");
        REQUIRE(fromSource.has_value());
        CHECK(*as::compilePreload(*fromSource) == *bytes);

        as::ScenePreload empty;
        empty.scene = "menu";
        auto none = as::compilePreload(empty);
        REQUIRE(none.has_value());
        REQUIRE(as::loadPreload(*none).has_value());
        CHECK(*as::loadPreload(*none) == empty);

        std::vector<std::byte> cut(bytes->begin(), bytes->end() - 8);
        CHECK_FALSE(as::loadPreload(cut).has_value());
        std::vector<std::byte> flipped = *bytes;
        flipped[100] ^= std::byte{0x40};                                     // dans la section (en-tête 64 octets, table 32)
        CHECK((as::loadPreload(flipped).error().code == ErrorCode::kParse)); // CRC de la section
        const std::string text = as::writePreloadSource(level);
        std::vector<std::byte> json(text.size());
        std::transform(text.begin(), text.end(), json.begin(), [](char c) { return static_cast<std::byte>(c); });
        CHECK_FALSE(as::loadPreload(json).has_value()); // la version finale n'analyse pas de JSON
    }

    TEST_CASE("API-36 buildAssets: preload/ compiled beside the other assets, leftovers removed, the old file reported")
    {
        tests::TempDir dir{"api36"};
        const fs::path root = dir.path / "assets";
        const fs::path out = dir.path / "out";
        write36(root / "preload" / "level.preload.json", as::writePreloadSource(level36()));
        as::ScenePreload boss;
        boss.scene = "Boss 2";
        boss.start = {{PreloadKind::Model, "boss.glb", 1}};
        write36(root / "preload" / "Boss 2.preload.json", as::writePreloadSource(boss)); // API-38 : le nom de la scène
        write36(root / "preload.learned.json", R"({"version": 1, "scenes": {}})");
        write36(root / "props" / "stray.preload.json", R"({"version": 1})");
        write36(root / "props" / "ball.object.json", R"({"version":1,"shape":"sphere"})");

        as::BuildOptions options;
        options.root = root;
        options.out = out;
        auto report = as::buildAssets(options);
        REQUIRE(report.has_value());
        CHECK(report->ok());
        CHECK(std::ranges::find(report->written, "preload/level.preload.asset") != report->written.end());
        CHECK(std::ranges::find(report->written, "preload/Boss 2.preload.asset") != report->written.end());
        CHECK(std::ranges::find(report->written, "props/ball.asset") != report->written.end());
        CHECK_FALSE(fs::exists(out / "preload.learned.json")); // plus copié
        const auto warned = [&](std::string_view word)
        { return std::ranges::any_of(report->warnings, [&](const std::string &w) { return w.find(word) != std::string::npos; }); };
        CHECK(warned("preload.learned.json"));
        CHECK(warned("props/stray.preload.json"));
        const std::string asset = read36(out / "preload" / "level.preload.asset");
        std::vector<std::byte> bytes(asset.size());
        std::transform(asset.begin(), asset.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
        REQUIRE(as::loadPreload(bytes).has_value());
        CHECK(*as::loadPreload(bytes) == level36());

        // La scène « Boss 2 » renommée : son `.asset` est retiré ; un nom de fichier qui ne peut pas être celui d'une scène échoue seul.
        fs::remove(root / "preload" / "Boss 2.preload.json");
#if defined(_WIN32)
        // Windows : `Boss:2` serait le flux NTFS « 2.preload.json » du fichier `Boss` ; une espace au début, permise par le disque,
        // est refusée par la règle des noms de scène.
        const std::string badStem = " Boss2", badWhy = "starts with a space";
#else
        const std::string badStem = "Boss:2", badWhy = "':'"; // `:` refusé
#endif
        write36(root / "preload" / (badStem + ".preload.json"), R"({"version": 1})");
        options.preloadOnly = true;
        report = as::buildAssets(options);
        REQUIRE(report.has_value());
        CHECK(report->removed == std::vector<std::string>{"preload/Boss 2.preload.asset"});
        CHECK_FALSE(fs::exists(out / "preload" / "Boss 2.preload.asset"));
        REQUIRE(report->failures.size() == 1);
        CHECK(report->failures[0].file == "preload/" + badStem + ".preload.json");
        CHECK(report->failures[0].error.message.find(badWhy) != std::string::npos);
        CHECK(std::ranges::find(report->unchanged, "preload/level.preload.asset") != report->unchanged.end());
        CHECK(std::ranges::find(report->unchanged, "props/ball.asset") == report->unchanged.end()); // `preloadOnly` : rien d'autre
        fs::remove(root / "preload" / (badStem + ".preload.json"));

        // Un fichier faux : l'erreur nomme le fichier, son `.asset` déjà là reste (pas retiré pour une faute de frappe).
        write36(root / "preload" / "level.preload.json", R"({"version": 1, "start": [{"kind": "mesh", "name": "x"}]})");
        report = as::buildAssets(options);
        REQUIRE(report.has_value());
        CHECK(std::ranges::any_of(
            report->failures, [](const as::BuildFailure &f)
            { return f.file == "preload/level.preload.json" && f.error.message.find("unknown kind") != std::string::npos; }));
        CHECK(fs::exists(out / "preload" / "level.preload.asset"));
    }

    TEST_CASE("API-38 buildAssets: two files that differ only by case refused, an old %XX file compiled under its new name")
    {
        tests::TempDir dir{"api38"};
        const fs::path root = dir.path / "assets";
        const fs::path out = dir.path / "out";
        const auto source = [](const std::string &scene, const std::string &model)
        {
            as::ScenePreload p;
            p.scene = scene;
            p.start = {{PreloadKind::Model, model, 1}};
            return as::writePreloadSource(p);
        };
        const std::string ete = "Niveau \xC3\xA9t\xC3\xA9";
        write36(root / "preload" / as::utf8Path(ete + ".preload.json"), source(ete, "ete.glb"));
        write36(root / "preload" / "%42oss%202.preload.json", source("Boss 2", "boss.glb")); // écrit avant l'API-38
        write36(root / "preload" / "level.preload.json", source("level", "a.glb"));
        write36(root / "preload" / "Level.preload.json", source("Level", "b.glb")); // un disque avec casse (Linux) : deux fichiers
        write36(out / "preload" / "%42oss%202.preload.asset", "old");               // compilé avant l'API-38
        as::BuildOptions options;
        options.root = root;
        options.out = out;
        options.preloadOnly = true;
        auto report = as::buildAssets(options);
        REQUIRE(report.has_value());
        // Majuscules et accents : un fichier lisible, au nom de la scène.
        CHECK(std::ranges::find(report->written, "preload/" + ete + ".preload.asset") != report->written.end());
        CHECK(fs::exists(out / "preload" / as::utf8Path(ete + ".preload.asset")));
        // L'ancien nom : compilé sous le nouveau, avec un avertissement qui dit de le renommer ; l'ancien `.asset` est retiré.
        CHECK(std::ranges::find(report->written, "preload/Boss 2.preload.asset") != report->written.end());
        CHECK(std::ranges::any_of(report->warnings,
                                  [](const std::string &w)
                                  {
                                      return w.find("%42oss%202.preload.json") != std::string::npos &&
                                             w.find("rename it Boss 2.preload.json") != std::string::npos;
                                  }));
        CHECK(report->removed == std::vector<std::string>{"preload/%42oss%202.preload.asset"});
        // `level` et `Level` : refusés tous les deux, le message dit quoi faire. Seulement sur un disque qui distingue la casse :
        // sous macOS (APFS) et Windows, `Level.preload.json` a remplacé `level.preload.json`, il n'y a qu'un fichier.
        const bool caseSensitiveDisk = !fs::equivalent(root / "preload" / "level.preload.json", root / "preload" / "Level.preload.json");
        if (caseSensitiveDisk)
        {
            REQUIRE(report->failures.size() == 2);
            for (const as::BuildFailure &f : report->failures)
            {
                CAPTURE(f.file);
                CHECK((f.file == "preload/Level.preload.json" || f.file == "preload/level.preload.json"));
                CHECK(f.error.message.find("only by case") != std::string::npos);
                CHECK(f.error.message.find("rename one of the scenes") != std::string::npos);
            }
            CHECK_FALSE(fs::exists(out / "preload" / "level.preload.asset"));
        }
        else
            MESSAGE("disk without case: two files differing only by case cannot exist here, part skipped");

        // L'ancien et le nouveau nom à la fois : le nouveau est compilé, l'ancien ignoré avec un avertissement.
        fs::remove(root / "preload" / "Level.preload.json");
        write36(root / "preload" / "Boss 2.preload.json", source("Boss 2", "boss-new.glb"));
        report = as::buildAssets(options);
        REQUIRE(report.has_value());
        CHECK(report->ok());
        CHECK(std::ranges::any_of(
            report->warnings, [](const std::string &w)
            { return w.find("%42oss%202.preload.json") != std::string::npos && w.find("ignored") != std::string::npos; }));
        const std::string asset = read36(out / "preload" / "Boss 2.preload.asset");
        std::vector<std::byte> bytes(asset.size());
        std::transform(asset.begin(), asset.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
        const auto loaded = as::loadPreload(bytes);
        REQUIRE(loaded.has_value());
        REQUIRE(loaded->start.size() == 1);
        CHECK(loaded->start[0].name == "boss-new.glb");
    }
}
