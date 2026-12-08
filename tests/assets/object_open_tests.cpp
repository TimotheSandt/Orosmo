// API-22 : un objet ou un groupe par son nom logique, depuis les JSON (développement) ou les `.asset` compilés (version finale),
// sans GPU : même résultat dans les deux modes, ce que l'objet définit lui-même face aux `defaults` du groupe, emplacement du
// groupe (fichier ou code), erreurs (fichier absent, JSON invalide, version trop récente, mauvais genre de fichier).
#include <doctest/doctest.h>

#include <orosmo/assets/asset_build.hpp>
#include <orosmo/assets/object_open.hpp>
#include <orosmo/core/container.hpp>
#include <orosmo/renderer/image.hpp>

#include "../support/result_support.hpp"
#include "../support/temp_dir.hpp"

#include <fstream>
#include <map>

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using orosmo::core::ErrorCode;
using orosmo::core::Vec3;

namespace
{

// Une grille de n x n carrés (2 n² triangles) : assez de triangles pour que `autoLod` simplifie.
as::Model gridModel(std::uint32_t n)
{
    as::MeshPrimitive p;
    for (std::uint32_t z = 0; z <= n; ++z)
        for (std::uint32_t x = 0; x <= n; ++x)
        {
            const float u = static_cast<float>(x) / static_cast<float>(n);
            const float v = static_cast<float>(z) / static_cast<float>(n);
            p.positions.emplace_back(u, 0.0f, v);
            p.normals.emplace_back(0.0f, 1.0f, 0.0f);
            p.uv0.emplace_back(u, v);
        }
    const std::uint32_t row = n + 1;
    for (std::uint32_t z = 0; z < n; ++z)
        for (std::uint32_t x = 0; x < n; ++x)
        {
            const std::uint32_t a = z * row + x, b = a + 1, c = a + row, d = c + 1;
            for (const std::uint32_t i : {a, c, b, b, c, d})
                p.indices.push_back(i);
        }
    p.material = 0;
    p.boundsMin = {0, 0, 0};
    p.boundsMax = {1, 0, 1};
    as::Model m;
    as::MeshData mesh;
    mesh.name = "grid";
    mesh.primitives.push_back(std::move(p));
    m.meshes.push_back(std::move(mesh));
    as::MaterialData mat;
    mat.name = "mat";
    m.materials.push_back(mat);
    as::NodeData node;
    node.name = "n";
    node.mesh = 0;
    m.nodes.push_back(node);
    as::SceneData scene;
    scene.roots = {0};
    m.scenes.push_back(scene);
    m.defaultScene = 0;
    return m;
}

void writeText(const fs::path &path, const std::string &text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

// Un dossier d'assets comme celui d'un projet, et sa version compilée (`out`).
struct Project
{
    tests::TempDir dir{"api22"};
    fs::path root = dir.path / "assets";
    fs::path out = dir.path / "bin" / "assets";

    Project()
    {
        fs::create_directories(root / "props");
        REQUIRE(as::saveGltf(gridModel(16), root / "props" / "ball.glb").has_value());
        REQUIRE(as::saveGltf(gridModel(4), root / "props" / "ball_far.glb").has_value());
        orosmo::renderer::Image image;
        image.width = image.height = 4;
        image.rgba.assign(64, std::uint8_t{200});
        REQUIRE(orosmo::renderer::savePng(image, root / "props" / "wood.png").has_value());
        writeText(root / "props" / "ball.object.json", R"({"version":1,"name":"ball","mesh":"ball.glb","scale":[2,2,2],
            "lod":[{"mesh":"ball_far.glb","distance":30}],"autoLod":{"ratios":[0.5],"distances":[10]},
            "shadow":{"cast":true,"importance":"hero","autoLod":{"ratios":[0.25],"distances":[5]}}})");
        writeText(root / "props" / "box.object.json", R"({"version":1,"shape":"cube","scale":[1,2,1],
            "material":{"texture":"wood.png","tint":[0.9,0.4,0.2,1]},"shadow":{"maxDistance":5,"static":true}})");
        writeText(root / "decor.group.json", R"({"version":1,"name":"decor","position":[10,0,0],
            "defaults":{"shadow":{"maxDistance":30,"cast":false,"mode":"dedicated"}},
            "objects":[{"ref":"props/ball.object.json","position":[1,0,0]},
                       {"ref":"props/box.object.json","position":[0,0,2],"rotation":[0,90,0],"scale":[3,3,3]}]})");
        as::BuildOptions options;
        options.root = root;
        options.out = out;
        options.compile.texture.uastcLevel = 0;
        options.compile.texture.zstd = false;
        const auto report = tests::valueOf(as::buildAssets(options));
        REQUIRE(report.ok());
    }
};

std::size_t triangles(const as::Model &m) { return m.stats().triangles; }

void sameObject(const as::LoadedObject &a, const as::LoadedObject &b)
{
    CHECK(a.name == b.name);
    CHECK(a.shape == b.shape);
    CHECK(a.scale == b.scale);
    CHECK(a.tint == b.tint);
    CHECK(a.shapeTexture.empty() == b.shapeTexture.empty());
    CHECK(as::shadowParamsOf(a) == as::shadowParamsOf(b));
    CHECK(static_cast<bool>(a.model) == static_cast<bool>(b.model));
    if (a.model && b.model)
        CHECK(triangles(*a.model) == triangles(*b.model));
    REQUIRE(a.lod.size() == b.lod.size());
    for (std::size_t i = 0; i < a.lod.size(); ++i)
    {
        CHECK(a.lod[i].distance == b.lod[i].distance);
        CHECK(triangles(*a.lod[i].model) == triangles(*b.lod[i].model));
    }
    REQUIRE(a.shadowLod.size() == b.shadowLod.size());
    for (std::size_t i = 0; i < a.shadowLod.size(); ++i)
        CHECK(a.shadowLod[i].distance == b.shadowLod[i].distance);
}

bool near(const Vec3 &a, const Vec3 &b, float tolerance = 1e-3f) { return glm::length(a - b) < tolerance; }

} // namespace

TEST_SUITE("assets/object_open")
{
    TEST_CASE("API-22 an asset name is a path in the assets folder, with or without its suffix")
    {
        CHECK(tests::valueOf(as::assetStem("props/tree")) == "props/tree");
        CHECK(tests::valueOf(as::assetStem("props/tree.object.json")) == "props/tree");
        CHECK(tests::valueOf(as::assetStem("decor.group.json")) == "decor");
        CHECK(tests::valueOf(as::assetStem("props/tree.asset")) == "props/tree");
        CHECK(tests::valueOf(as::assetStem("props\\tree")) == "props/tree");
        CHECK(tests::valueOf(as::assetStem("./props/../props/tree")) == "props/tree");
        for (const std::string bad : {"", "../tree", "/abs/tree", "C:/tree", "props/.."})
        {
            CAPTURE(bad);
            CHECK((tests::errorOf(as::assetStem(bad)) == ErrorCode::kInvalidArgument));
        }
    }

    TEST_CASE("API-22 an object reads the same from its JSON and from its .asset : mesh, levels, texture, shadows")
    {
        Project p;
        const auto source = tests::valueOf(as::openObject(p.root, "props/ball", as::AssetFiles::kSources));
        const auto compiled = tests::valueOf(as::openObject(p.out, "props/ball", as::AssetFiles::kCompiled));
        sameObject(source, compiled);
        CHECK(source.name == "ball");
        CHECK(source.scale == Vec3{2.0f});
        REQUIRE(source.model);
        CHECK(triangles(*source.model) == 512);
        REQUIRE(source.lod.size() == 2); // autoLod at 10 m, then the file at 30 m : sorted by distance
        CHECK(source.lod[0].distance == 10.0f);
        CHECK(triangles(*source.lod[0].model) < 512);
        CHECK(source.lod[1].distance == 30.0f);
        CHECK(triangles(*source.lod[1].model) == 32);
        CHECK(source.shadowLod.size() == 1);
        CHECK(*source.cast);
        CHECK(*source.importance == as::ShadowImportance::kHero);
        CHECK_FALSE(source.maxDistance.has_value());

        const auto box = tests::valueOf(as::openObject(p.root, "props/box.object.json", as::AssetFiles::kSources));
        const auto boxCompiled = tests::valueOf(as::openObject(p.out, "props/box.asset", as::AssetFiles::kCompiled));
        sameObject(box, boxCompiled);
        CHECK(box.shape == as::ShapeKind::kCube);
        CHECK(box.scale == Vec3{1.0f, 2.0f, 1.0f});
        CHECK_FALSE(box.shapeTexture.empty());
        CHECK(as::isKtx2(boxCompiled.shapeTexture)); // compiled : the image is KTX2 ; source : the PNG as it is
        CHECK_FALSE(as::isKtx2(box.shapeTexture));
        CHECK(*box.maxDistance == 5.0f);
        CHECK(*box.isStatic);
    }

    TEST_CASE("API-22 a group reads the same from its JSON and from its .asset ; the object's own values win over the group")
    {
        Project p;
        const auto source = tests::valueOf(as::openGroup(p.root, "decor", as::AssetFiles::kSources));
        const auto compiled = tests::valueOf(as::openGroup(p.out, "decor", as::AssetFiles::kCompiled));
        for (const as::OpenedGroup *g : {&source, &compiled})
        {
            CHECK(g->name == "decor");
            CHECK(*g->placement.position == Vec3{10.0f, 0.0f, 0.0f});
            CHECK_FALSE(g->placement.rotation.has_value());
            // The group's common settings, as written in `defaults`.
            CHECK(*g->defaults.maxDistance == 30.0f);
            CHECK_FALSE(*g->defaults.cast);
            CHECK(*g->defaults.mode == as::ShadowMode::kDedicated);
            REQUIRE(g->entries.size() == 2);
            const as::OpenedEntry &ball = g->entries[0];
            const as::OpenedEntry &box = g->entries[1];
            // ball : its own cast and importance ; the group's distance and mode, merged in, but not its own.
            CHECK(*ball.object->cast);
            CHECK(*ball.own.cast);
            CHECK(*ball.object->maxDistance == 30.0f);
            CHECK_FALSE(ball.own.maxDistance.has_value());
            CHECK(*ball.object->mode == as::ShadowMode::kDedicated);
            CHECK_FALSE(ball.own.mode.has_value());
            // box : its own distance (5) wins over the group's (30) ; it casts no shadow, as the group says.
            CHECK(*box.object->maxDistance == 5.0f);
            CHECK(*box.own.maxDistance == 5.0f);
            CHECK_FALSE(*box.object->cast);
            CHECK_FALSE(box.own.cast.has_value());
            CHECK(box.local.position == Vec3{0.0f, 0.0f, 2.0f});
            CHECK(near(box.local.rotation, Vec3{0.0f, 90.0f, 0.0f}, 0.05f)); // degrees, through a quaternion
            CHECK(box.local.scale == Vec3{3.0f});
        }
        REQUIRE(source.entries.size() == compiled.entries.size());
        for (std::size_t i = 0; i < source.entries.size(); ++i)
        {
            CAPTURE(i);
            sameObject(*source.entries[i].object, *compiled.entries[i].object);
            CHECK(source.entries[i].own == compiled.entries[i].own);
        }
        CHECK(source.entries[0].path == "props/ball.object.json");
        CHECK(compiled.entries[0].path == "props/ball.asset");
    }

    TEST_CASE("API-22 the place of a group : (0,0,0) by default, the file's, and the code's wins field by field")
    {
        const as::Transform local{Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f}, Vec3{1.0f}};
        CHECK(as::placeEntry({}, local).position == Vec3{1.0f, 0.0f, 0.0f});
        as::Placement file;
        file.position = Vec3{10.0f, 0.0f, 0.0f};
        file.scale = Vec3{2.0f};
        CHECK(near(as::placeEntry(file, local).position, Vec3{12.0f, 0.0f, 0.0f}));
        as::Placement code;
        code.position = Vec3{0.0f, 5.0f, 0.0f};
        const as::Transform both = as::placeEntry(file, local, code);
        CHECK(near(both.position, Vec3{2.0f, 5.0f, 0.0f})); // the code's position, the file's scale
        CHECK(both.scale == Vec3{2.0f});
        code.rotation = Vec3{0.0f, 90.0f, 0.0f};
        CHECK(near(as::placeEntry(file, local, code).position, Vec3{0.0f, 5.0f, -2.0f}));
    }

    TEST_CASE("API-22 errors name the file and the folder : missing folder or file, invalid JSON, newer version, wrong kind")
    {
        Project p;
        const auto message = [](const auto &result) { return result ? std::string() : result.error().message; };

        // No assets folder : said once, with how to make the compiled one.
        const auto noFolder = as::openObject(p.dir.path / "nowhere", "props/ball", as::AssetFiles::kCompiled);
        CHECK((tests::errorOf(noFolder) == ErrorCode::kNotFound));
        CHECK(message(noFolder).find("nowhere") != std::string::npos);
        CHECK(message(noFolder).find("build-assets") != std::string::npos);

        // A missing object, in each mode.
        const auto ghost = as::openObject(p.root, "props/ghost", as::AssetFiles::kSources);
        CHECK((tests::errorOf(ghost) == ErrorCode::kNotFound));
        CHECK(message(ghost).find("props/ghost.object.json not found in") != std::string::npos);
        const auto ghostCompiled = as::openObject(p.out, "props/ghost", as::AssetFiles::kCompiled);
        CHECK(message(ghostCompiled).find("props/ghost.asset not found in") != std::string::npos);
        CHECK(message(ghostCompiled).find("build-assets") != std::string::npos);

        // A group whose object is missing names the object, not the group.
        writeText(p.root / "broken.group.json", R"({"version":1,"objects":["props/ghost.object.json"]})");
        const auto broken = as::openGroup(p.root, "broken", as::AssetFiles::kSources);
        CHECK((tests::errorOf(broken) == ErrorCode::kNotFound));
        CHECK(message(broken).find("props/ghost.object.json") != std::string::npos);
        CHECK(message(broken).find("broken.group.json not found") == std::string::npos);

        // Invalid JSON, a field of the wrong type : kParse with the file.
        writeText(p.root / "props" / "bad.object.json", R"({"version":1,"shape":"cube",)");
        const auto bad = as::openObject(p.root, "props/bad", as::AssetFiles::kSources);
        CHECK((tests::errorOf(bad) == ErrorCode::kParse));
        CHECK(message(bad).find("props/bad.object.json") != std::string::npos);
        writeText(p.root / "props" / "typo.object.json", R"({"version":1,"shape":"cube","shadow":{"maxDistance":"far"}})");
        const auto typo = as::openObject(p.root, "props/typo", as::AssetFiles::kSources);
        CHECK((tests::errorOf(typo) == ErrorCode::kParse));
        CHECK(message(typo).find("shadow.maxDistance") != std::string::npos);

        // A newer schema, and a compiled file of a newer format.
        writeText(p.root / "props" / "future.object.json", R"({"version":99,"shape":"cube"})");
        CHECK((tests::errorOf(as::openObject(p.root, "props/future", as::AssetFiles::kSources)) == ErrorCode::kVersionMismatch));
        orosmo::core::ContainerInfo info;
        info.formatVersion = 9;
        info.minReader = 9;
        info.kind = as::kAssetKindObject;
        orosmo::core::ContainerWriter writer(info);
        const std::string meta = "{}";
        writer.add(orosmo::core::fourcc("META"), std::as_bytes(std::span(meta)));
        const auto future = tests::valueOf(writer.finish());
        std::ofstream(p.out / "props" / "future.asset", std::ios::binary)
            .write(reinterpret_cast<const char *>(future.data()), static_cast<std::streamsize>(future.size()));
        const auto newer = as::openObject(p.out, "props/future", as::AssetFiles::kCompiled);
        CHECK((tests::errorOf(newer) == ErrorCode::kVersionMismatch));
        CHECK(message(newer).find("props/future.asset") != std::string::npos);
        CHECK(message(newer).find("build-assets") != std::string::npos);

        // A group is not an object, and an object is not a group.
        CHECK((tests::errorOf(as::openObject(p.out, "decor", as::AssetFiles::kCompiled)) == ErrorCode::kInvalidArgument));
        CHECK((tests::errorOf(as::openGroup(p.out, "props/ball", as::AssetFiles::kCompiled)) == ErrorCode::kInvalidArgument));
        // A bad name.
        CHECK((tests::errorOf(as::openObject(p.root, "../outside", as::AssetFiles::kSources)) == ErrorCode::kInvalidArgument));
    }

    TEST_CASE("API-22 a group index without `own` and `defaults` (lot 21) still reads : the object is taken to have set its values")
    {
        orosmo::core::ContainerInfo info;
        info.kind = as::kAssetKindGroup;
        orosmo::core::ContainerWriter writer(info);
        const std::string meta = R"({"version":1,"name":"old","placement":{},"entries":[{"asset":"a.asset","hash":"0000000000000000",
            "size":0,"name":"a","position":[1,0,0],"rotation":[0,0,0],"scale":[1,1,1],"params":{"scale":[1,1,1],"cast":true,"maxDistance":9}}]})";
        writer.add(orosmo::core::fourcc("META"), std::as_bytes(std::span(meta)));
        const auto index = tests::valueOf(as::readGroupIndex(tests::valueOf(writer.finish())));
        REQUIRE(index.entries.size() == 1);
        CHECK(*index.entries[0].own.cast);
        CHECK(*index.entries[0].own.maxDistance == 9.0f);
        CHECK(index.defaults == as::ShadowParams{});
    }

    TEST_CASE("API-24 shadow.receive reads the same from the JSON and from the .asset ; a group's defaults give it, the object's wins")
    {
        tests::TempDir dir{"api24"};
        const fs::path root = dir.path / "assets";
        const fs::path out = dir.path / "bin" / "assets";
        fs::create_directories(root);
        writeText(root / "floor.object.json", R"({"version":1,"shape":"plane","shadow":{"receive":false}})");
        writeText(root / "box.object.json", R"({"version":1,"shape":"cube","shadow":{"receive":true}})");
        writeText(root / "plain.object.json", R"({"version":1,"shape":"cube"})");
        writeText(root / "set.group.json", R"({"version":1,"defaults":{"shadow":{"receive":false}},
            "objects":["box.object.json","plain.object.json"]})");
        as::BuildOptions options;
        options.root = root;
        options.out = out;
        REQUIRE(tests::valueOf(as::buildAssets(options)).ok());
        for (const auto files : {as::AssetFiles::kSources, as::AssetFiles::kCompiled})
        {
            const fs::path where = files == as::AssetFiles::kSources ? root : out;
            const auto floor = tests::valueOf(as::openObject(where, "floor", files));
            REQUIRE(floor.receive.has_value());
            CHECK_FALSE(*floor.receive);
            CHECK_FALSE(tests::valueOf(as::openObject(where, "plain", files)).receive.has_value()); // old files : absent
            const auto group = tests::valueOf(as::openGroup(where, "set", files));
            CHECK_FALSE(*group.defaults.receive);
            REQUIRE(group.entries.size() == 2);
            CHECK(*group.entries[0].object->receive);  // its own value wins
            CHECK(*group.entries[0].own.receive);
            CHECK_FALSE(*group.entries[1].object->receive); // the group's
            CHECK_FALSE(group.entries[1].own.receive.has_value());
        }
    }
}
