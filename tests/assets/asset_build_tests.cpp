// API-21 : compilation d'un dossier d'assets (la logique de l'outil `orosmo-assets`) : sortie en miroir, mêmes octets, erreurs claires,
// les autres fichiers compilés malgré une erreur, rien de réécrit quand rien ne change. Sans GPU.
#include <doctest/doctest.h>

#include <orosmo/assets/asset_build.hpp>
#include <orosmo/renderer/image.hpp>

#include "../support/result_support.hpp"
#include "../support/temp_dir.hpp"

#include <fstream>
#include <iterator>

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using orosmo::core::ErrorCode;

namespace
{

void write(const fs::path &path, const std::string &text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string read(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void makeProject(const fs::path &root)
{
    orosmo::renderer::Image image;
    image.width = 4;
    image.height = 4;
    for (int i = 0; i < 16; ++i)
        for (const std::uint8_t c : {std::uint8_t(30), std::uint8_t(i * 12), std::uint8_t(90), std::uint8_t(255)})
            image.rgba.push_back(c);
    fs::create_directories(root / "props");
    REQUIRE(orosmo::renderer::savePng(image, root / "props" / "t.png").has_value());
    write(root / "props" / "crate.object.json",
          R"({"version":1,"shape":"cube","material":{"texture":"t.png"},"shadow":{"maxDistance":20}})");
    write(root / "props" / "ball.object.json", R"({"version":1,"shape":"sphere","scale":[2,2,2]})");
    write(
        root / "scene.group.json",
        R"({"version":1,"name":"scene","defaults":{"shadow":{"maxDistance":30}},"objects":["props/crate.object.json",{"ref":"props/ball.object.json","position":[4,0,0]}]})");
}

as::BuildOptions options(const fs::path &root, const fs::path &out)
{
    as::BuildOptions o;
    o.root = root;
    o.out = out;
    o.compile.texture.uastcLevel = 0;
    o.compile.texture.zstd = false;
    return o;
}

} // namespace

TEST_SUITE("assets/asset_build")
{
    TEST_CASE("API-21 a project folder is compiled into a mirror tree of .asset files, loadable as object and as group")
    {
        tests::TempDir dir;
        makeProject(dir.path / "assets");
        const auto report = tests::valueOf(as::buildAssets(options(dir.path / "assets", dir.path / "out")));
        CHECK(report.ok());
        CHECK(report.written == std::vector<std::string>{"props/ball.asset", "props/crate.asset", "scene.asset"});
        CHECK(report.unchanged.empty());
        for (const char *f : {"props/ball.asset", "props/crate.asset", "scene.asset"})
            CHECK(fs::is_regular_file(dir.path / "out" / f));
        CHECK_FALSE(fs::exists(dir.path / "out" / "props" / "t.png")); // seuls les .asset sont écrits

        const auto crate = as::loadObject(tests::valueOf(as::fileBytesReader(dir.path / "out")("props/crate.asset")));
        REQUIRE(crate.has_value());
        CHECK(*crate->shape == as::ShapeKind::kCube);
        CHECK(as::isKtx2(crate->shapeTexture));
        const auto sceneBytes = tests::valueOf(as::fileBytesReader(dir.path / "out")("scene.asset"));
        const auto group = tests::valueOf(as::loadGroup(sceneBytes, as::fileBytesReader(dir.path / "out")));
        REQUIRE(group.objects.size() == 2);
        CHECK(*group.objects[0]->maxDistance == 20.0f); // la valeur de l'objet l'emporte sur `defaults` du groupe
        CHECK(*group.objects[1]->maxDistance == 30.0f); // la balle n'en a pas : celle du groupe, par-dessus l'objet partagé
        CHECK(group.index.entries[1].local.position == orosmo::core::Vec3{4, 0, 0});
    }

    TEST_CASE("API-21 a second run writes nothing, and a build elsewhere gives the same bytes")
    {
        tests::TempDir dir;
        makeProject(dir.path / "assets");
        const auto first = tests::valueOf(as::buildAssets(options(dir.path / "assets", dir.path / "out")));
        const auto time = fs::last_write_time(dir.path / "out" / "scene.asset");
        const auto again = tests::valueOf(as::buildAssets(options(dir.path / "assets", dir.path / "out")));
        CHECK(again.written.empty());
        CHECK(again.unchanged == first.written);
        CHECK(fs::last_write_time(dir.path / "out" / "scene.asset") == time);

        tests::TempDir other;
        makeProject(other.path / "src_assets");
        (void)tests::valueOf(as::buildAssets(options(other.path / "src_assets", other.path / "elsewhere")));
        for (const auto &f : first.written)
            CHECK(read(dir.path / "out" / f) == read(other.path / "elsewhere" / f));
    }

    TEST_CASE("API-21 a broken file is reported with its name and the others are still compiled")
    {
        tests::TempDir dir;
        makeProject(dir.path / "assets");
        write(dir.path / "assets" / "broken.object.json", R"({"version":1,"mesh":"ghost.glb"})");
        write(dir.path / "assets" / "typo.object.json", R"({"version":1,"shape":"cube","shadow":{"mode":"fancy"}})");
        write(dir.path / "assets" / "loop.group.json", R"({"version":1,"groups":["loop.group.json"]})");
        const auto report = tests::valueOf(as::buildAssets(options(dir.path / "assets", dir.path / "out")));
        CHECK_FALSE(report.ok());
        REQUIRE(report.failures.size() == 3);
        CHECK(report.failures[0].file == "broken.object.json");
        CHECK(report.failures[0].error.message.find("ghost.glb") != std::string::npos);
        CHECK(report.failures[1].file == "loop.group.json");
        CHECK((report.failures[1].error.code == ErrorCode::kInvalidArgument));
        CHECK(report.failures[2].file == "typo.object.json");
        CHECK(report.failures[2].error.message.find("shadow.mode") != std::string::npos);
        CHECK(fs::exists(dir.path / "out" / "scene.asset")); // le reste est compilé
        CHECK_FALSE(fs::exists(dir.path / "out" / "broken.asset"));
    }

    TEST_CASE("API-21 a missing folder is kNotFound, an empty one gives an empty report, unknown fields are warned about")
    {
        tests::TempDir dir;
        CHECK((tests::errorOf(as::buildAssets(options(dir.path / "nope", dir.path / "out"))) == ErrorCode::kNotFound));
        fs::create_directories(dir.path / "empty");
        const auto empty = tests::valueOf(as::buildAssets(options(dir.path / "empty", dir.path / "out")));
        CHECK(empty.ok());
        CHECK(empty.written.empty());
        write(dir.path / "w" / "a.object.json", R"({"version":1,"shape":"cube","colour":1})");
        const auto warned = tests::valueOf(as::buildAssets(options(dir.path / "w", dir.path / "out")));
        CHECK(warned.ok());
        REQUIRE(warned.warnings.size() == 1);
        CHECK(warned.warnings[0].find("colour") != std::string::npos);
    }

    TEST_CASE("API-21 development reads the same objects without compiling anything")
    {
        tests::TempDir dir;
        makeProject(dir.path / "assets");
        const auto src = tests::valueOf(as::loadGroupSource("scene.group.json", dir.path / "assets"));
        REQUIRE(src.objects.size() == 2);
        const auto out = dir.path / "out";
        CHECK_FALSE(fs::exists(out)); // aucune sortie
        (void)tests::valueOf(as::buildAssets(options(dir.path / "assets", out)));
        const auto compiled =
            tests::valueOf(as::loadGroup(tests::valueOf(as::fileBytesReader(out)("scene.asset")), as::fileBytesReader(out)));
        for (std::size_t i = 0; i < 2; ++i)
        {
            CHECK(src.objects[i]->shape == compiled.objects[i]->shape);
            CHECK(src.objects[i]->scale == compiled.objects[i]->scale);
            CHECK(src.objects[i]->maxDistance == compiled.objects[i]->maxDistance);
            CHECK(src.objects[i]->lod.size() == compiled.objects[i]->lod.size());
        }
    }

    TEST_CASE("API-42 shader sources (M10 L7b : and baked lighting files) are copied as they are, at the same path ; not with "
              "--preload-only")
    {
        tests::TempDir dir;
        makeProject(dir.path / "assets");
        const std::string kernel = "#version 450\nlayout(local_size_x = 8) in;\n#include \"common.glsl\"\nvoid main() {}\n";
        write(dir.path / "assets" / "shaders" / "erosion.comp", kernel);
        write(dir.path / "assets" / "shaders" / "common.glsl", "float twice(float x) { return 2.0 * x; }\n");
        write(dir.path / "assets" / "notes.txt", "not a shader");
        const std::string baked("OGBL\0\x01\xff", 7); // M10 L7b : l'éclairage précalculé, binaire, copié tel quel
        write(dir.path / "assets" / "lighting" / "salle.oglight", baked);
        auto preloadOnly = options(dir.path / "assets", dir.path / "first");
        preloadOnly.preloadOnly = true;
        (void)tests::valueOf(as::buildAssets(preloadOnly));
        CHECK_FALSE(fs::exists(dir.path / "first" / "shaders" / "erosion.comp"));

        const auto report = tests::valueOf(as::buildAssets(options(dir.path / "assets", dir.path / "out")));
        CHECK(report.ok());
        CHECK(report.written == std::vector<std::string>{"lighting/salle.oglight", "props/ball.asset", "props/crate.asset", "scene.asset",
                                                         "shaders/common.glsl", "shaders/erosion.comp"});
        CHECK(read(dir.path / "out" / "shaders" / "erosion.comp") == kernel);
        CHECK(read(dir.path / "out" / "lighting" / "salle.oglight") == baked);
        CHECK_FALSE(fs::exists(dir.path / "first" / "lighting" / "salle.oglight"));
        CHECK_FALSE(fs::exists(dir.path / "out" / "notes.txt"));
        const auto again = tests::valueOf(as::buildAssets(options(dir.path / "assets", dir.path / "out")));
        CHECK(again.written.empty()); // unchanged : not written again
    }
}
