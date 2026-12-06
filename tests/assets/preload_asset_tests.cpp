// API-36 : le préchargement d'une scène, un fichier par scène (orosmo/assets/preload_asset.hpp). Sans GPU : nom de fichier depuis le
// nom de scène (sûr sous Windows, casse comprise, réversible), source JSON écrite dans un ordre fixe et relue identique (erreurs
// claires, forme minimale qu'un outil peut écrire), `.asset` compilé déterministe et relu identique, `buildAssets` qui compile le
// dossier `preload/` (seul avec `preloadOnly`), retire ce qui reste d'une scène disparue et signale l'ancien fichier unique.
#include <doctest/doctest.h>

#include <orosmo/assets/asset_build.hpp>
#include <orosmo/assets/preload_asset.hpp>

#include "../support/temp_dir.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using orosmo::core::ErrorCode;
using as::PreloadKind;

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
    p.desync = {{PreloadKind::Group, "rocks", 1}, {PreloadKind::Sound, "sounds/wind \"loud\".ogg", 1}, {PreloadKind::Object, "props/rock", 2}};
    return p;
}

} // namespace

TEST_SUITE("assets/preload")
{
    TEST_CASE("API-36 file name from the scene name: safe on Windows, case kept, reversible")
    {
        CHECK(as::preloadFileStem("level") == "level");
        CHECK(as::preloadFileStem("level-2_b") == "level-2_b");
        CHECK(as::preloadFileStem("Boss 2") == "%42oss%202");
        CHECK(as::preloadFileStem("a.b") == "a%2Eb"); // pas de point : ni `..`, ni point final, ni faux suffixe
        CHECK(as::preloadFileStem("menu/options") == "menu%2Foptions");
        CHECK(as::preloadFileStem("a:b*?\"<>|\\") == "a%3Ab%2A%3F%22%3C%3E%7C%5C");
        CHECK(as::preloadFileStem("\xC3\xA9t\xC3\xA9") == "%C3%A9t%C3%A9"); // « été » en UTF-8
        CHECK(as::preloadFileStem("con") == "%63on"); // noms réservés de Windows, même avec une extension
        CHECK(as::preloadFileStem("nul") == "%6Eul");
        CHECK(as::preloadFileStem("com1") == "%63om1");
        CHECK(as::preloadFileStem("lpt9") == "%6Cpt9");
        CHECK(as::preloadFileStem("com0") == "com0");
        CHECK(as::preloadFileStem("console") == "console");
        CHECK(as::preloadFileStem("") == "");
        CHECK(as::preloadFileStem("Menu") != as::preloadFileStem("menu")); // deux fichiers, même sur un disque sans casse

        for (const std::string scene : {"level", "Boss 2", "a.b", "con", "com1", "\xC3\xA9t\xC3\xA9", "%", "%41", "MENU", "x y.z/w"})
        {
            CAPTURE(scene);
            const auto back = as::sceneOfPreloadStem(as::preloadFileStem(scene));
            REQUIRE(back.has_value());
            CHECK(*back == scene);
        }
        // Seule la forme écrite est un nom de scène : un fichier renommé à la main ne correspond à aucune scène.
        CHECK_FALSE(as::sceneOfPreloadStem("Level").has_value());  // majuscule en clair
        CHECK_FALSE(as::sceneOfPreloadStem("%4coss").has_value()); // chiffre hexadécimal minuscule
        CHECK_FALSE(as::sceneOfPreloadStem("%6Cevel").has_value()); // `l` écrit %XX
        CHECK_FALSE(as::sceneOfPreloadStem("con").has_value());
        CHECK_FALSE(as::sceneOfPreloadStem("a.b").has_value());
        CHECK_FALSE(as::sceneOfPreloadStem("%4").has_value());
        CHECK_FALSE(as::sceneOfPreloadStem("%ZZ").has_value());
        CHECK_FALSE(as::sceneOfPreloadStem("").has_value());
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
        auto twice = as::parsePreloadSource(R"({"version": 1, "start": [{"kind": "model", "name": "a.glb"}, {"kind": "model", "name": "a.glb", "copies": 4}],
                                                "desyncStart": [{"kind": "model", "name": "a.glb", "copies": 5}, {"kind": "sound", "name": "s.ogg"}]})",
                                            "level");
        REQUIRE(twice.has_value());
        REQUIRE(twice->start.size() == 1);
        CHECK(twice->start[0].copies == 5);
        REQUIRE(twice->desync.size() == 1);
        CHECK(twice->desync[0].name == "s.ogg");

        const auto refused = [](std::string_view text, std::string_view word) {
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
        flipped[100] ^= std::byte{0x40}; // dans la section (en-tête 64 octets, table 32)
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
        write36(root / "preload" / (as::preloadFileStem("Boss 2") + ".preload.json"), as::writePreloadSource(boss));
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
        CHECK(std::ranges::find(report->written, "preload/%42oss%202.preload.asset") != report->written.end());
        CHECK(std::ranges::find(report->written, "props/ball.asset") != report->written.end());
        CHECK_FALSE(fs::exists(out / "preload.learned.json")); // plus copié
        const auto warned = [&](std::string_view word) {
            return std::ranges::any_of(report->warnings, [&](const std::string &w) { return w.find(word) != std::string::npos; });
        };
        CHECK(warned("preload.learned.json"));
        CHECK(warned("props/stray.preload.json"));
        const std::string asset = read36(out / "preload" / "level.preload.asset");
        std::vector<std::byte> bytes(asset.size());
        std::transform(asset.begin(), asset.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
        REQUIRE(as::loadPreload(bytes).has_value());
        CHECK(*as::loadPreload(bytes) == level36());

        // La scène « Boss 2 » renommée : son `.asset` est retiré ; un nom de fichier qui n'est pas celui d'une scène échoue seul.
        fs::remove(root / "preload" / "%42oss%202.preload.json");
        write36(root / "preload" / "Boss.preload.json", R"({"version": 1})"); // majuscule en clair
        options.preloadOnly = true;
        report = as::buildAssets(options);
        REQUIRE(report.has_value());
        CHECK(report->removed == std::vector<std::string>{"preload/%42oss%202.preload.asset"});
        CHECK_FALSE(fs::exists(out / "preload" / "%42oss%202.preload.asset"));
        REQUIRE(report->failures.size() == 1);
        CHECK(report->failures[0].file == "preload/Boss.preload.json");
        CHECK(std::ranges::find(report->unchanged, "preload/level.preload.asset") != report->unchanged.end());
        CHECK(std::ranges::find(report->unchanged, "props/ball.asset") == report->unchanged.end()); // `preloadOnly` : rien d'autre

        // Un fichier faux : l'erreur nomme le fichier, son `.asset` déjà là reste (pas retiré pour une faute de frappe).
        write36(root / "preload" / "level.preload.json", R"({"version": 1, "start": [{"kind": "mesh", "name": "x"}]})");
        report = as::buildAssets(options);
        REQUIRE(report.has_value());
        CHECK(std::ranges::any_of(report->failures, [](const as::BuildFailure &f) { return f.file == "preload/level.preload.json" &&
                                                                                            f.error.message.find("unknown kind") != std::string::npos; }));
        CHECK(fs::exists(out / "preload" / "level.preload.asset"));
    }
}
