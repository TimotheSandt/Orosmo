// API-20 : compilation d'un objet ou d'un groupe en `.asset` et lecture inverse, sans GPU : aller-retour, déterminisme octet pour
// octet, niveaux de détail explicites et automatiques, texture de remplacement ou de secours, objet animé, troncature et corruption.
#include <doctest/doctest.h>

#include <orosmo/assets/object_asset.hpp>
#include <orosmo/core/container.hpp>
#include <orosmo/core/serialization.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/renderer/image.hpp>

#include "../support/result_support.hpp"
#include "../support/temp_dir.hpp"

#include <algorithm>
#include <bit>
#include <fstream>
#include <map>

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using orosmo::core::ErrorCode;

namespace
{

as::MeshPrimitive grid(std::uint32_t n, int material = 0)
{
    as::MeshPrimitive p;
    for (std::uint32_t z = 0; z <= n; ++z)
        for (std::uint32_t x = 0; x <= n; ++x)
        {
            const float u = static_cast<float>(x) / static_cast<float>(n);
            const float v = static_cast<float>(z) / static_cast<float>(n);
            p.positions.emplace_back(u * 10.0f, 0.0f, v * 10.0f);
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
    p.material = material;
    p.boundsMin = {0, 0, 0};
    p.boundsMax = {10, 0, 10};
    return p;
}

void writePng(const fs::path &path, std::uint8_t r)
{
    orosmo::renderer::Image image;
    image.width = 4;
    image.height = 4;
    for (int i = 0; i < 16; ++i)
        for (const std::uint8_t c : {r, std::uint8_t(i * 10), std::uint8_t(0), std::uint8_t(255)})
            image.rgba.push_back(c);
    REQUIRE(orosmo::renderer::savePng(image, path).has_value());
}

// Modèle d'une grille ; `textured` : le matériau a une texture de couleur de base (image externe `own.png` à côté du fichier).
as::Model gridModel(std::uint32_t n, const fs::path &dir, bool textured)
{
    as::Model m;
    as::MeshData mesh;
    mesh.name = "grid";
    mesh.primitives.push_back(grid(n));
    m.meshes.push_back(std::move(mesh));
    as::MaterialData mat;
    mat.name = "mat";
    mat.baseColorFactor = {0.5f, 1.0f, 1.0f, 1.0f};
    if (textured)
    {
        writePng(dir / "own.png", 200);
        as::ImageData img;
        img.path = dir / "own.png";
        m.images.push_back(img);
        m.textures.push_back({0, -1});
        mat.baseColor = {0, 0, 1.0f};
    }
    m.materials.push_back(mat);
    as::NodeData node;
    node.name = "n";
    node.mesh = 0;
    m.nodes.push_back(node);
    as::SceneData scene;
    scene.roots.push_back(0);
    m.scenes.push_back(scene);
    m.defaultScene = 0;
    return m;
}

void save(const as::Model &m, const fs::path &path) { REQUIRE(as::saveGltf(m, path).has_value()); }

as::CompileOptions fast()
{
    as::CompileOptions o;
    o.texture.uastcLevel = 0;
    o.texture.zstd = false;
    return o;
}

as::ResolvedObject object(const std::string &json, const fs::path &, const std::string &file = "o.object.json")
{
    auto desc = tests::valueOf(as::parseObject(json, file));
    return tests::valueOf(as::resolveObject(desc));
}

std::size_t triangles(const as::Model &m) { return m.stats().triangles; }

} // namespace

TEST_SUITE("assets/object_asset")
{
    TEST_CASE("API-20 assetPathFor mirrors the source name with one .asset suffix")
    {
        CHECK(as::assetPathFor("props/tree.object.json") == "props/tree.asset");
        CHECK(as::assetPathFor("decor.group.json") == "decor.asset");
        CHECK(as::assetPathFor("a/b.c/x") == "a/b.c/x.asset");
    }

    TEST_CASE("API-20 a compiled object loads back with its levels, shadow settings and a KTX2 texture")
    {
        tests::TempDir dir;
        save(gridModel(8, dir.path, false), dir.path / "hero.glb");
        save(gridModel(4, dir.path, false), dir.path / "hero1.glb");
        save(gridModel(2, dir.path, false), dir.path / "hero_s.glb");
        writePng(dir.path / "skin.png", 90);
        const auto r = object(R"({"version":1,"name":"hero","mesh":"hero.glb","scale":[2,2,2],
            "material":{"texture":"skin.png","tint":[1,0.5,1,1]},
            "lod":[{"mesh":"hero1.glb","distance":20}],
            "shadow":{"cast":true,"mode":"dedicated","importance":"hero","maxDistance":80,"static":true,"lod":[{"mesh":"hero_s.glb","distance":15}]}})",
                              dir.path);
        const auto file = tests::valueOf(as::compileObject(r, dir.path, fast()));
        CHECK(tests::valueOf(as::assetKind(file)) == as::kAssetKindObject);
        const auto o = tests::valueOf(as::loadObject(file));
        CHECK(o.name == "hero");
        CHECK(o.scale == orosmo::core::Vec3{2.0f});
        CHECK(*o.cast == true);
        CHECK(*o.mode == as::ShadowMode::kDedicated);
        CHECK(*o.importance == as::ShadowImportance::kHero);
        CHECK(*o.maxDistance == 80.0f);
        CHECK(*o.isStatic == true);
        CHECK_FALSE(o.animated);
        REQUIRE(o.model);
        CHECK(triangles(*o.model) == 128);
        REQUIRE(o.lod.size() == 1);
        CHECK(o.lod[0].distance == 20.0f);
        CHECK(triangles(*o.lod[0].model) == 32);
        REQUIRE(o.shadowLod.size() == 1);
        CHECK(triangles(*o.shadowLod[0].model) == 8);
        // matériau : texture de l'objet (remplace), teinte appliquée, image en KTX2
        const as::MaterialData &mat = o.model->materials.at(0);
        CHECK(mat.baseColor.valid());
        CHECK(mat.baseColorFactor.y == doctest::Approx(0.5f));
        REQUIRE(o.model->images.size() == 1);
        CHECK(as::isKtx2(o.model->images[0].encoded));
        CHECK(o.model->validate().has_value());
    }

    TEST_CASE("API-20 the compiled file does not depend on where the sources are : same bytes twice, and from another folder")
    {
        auto compileIn = [](const char *prefix)
        {
            tests::TempDir dir(prefix);
            save(gridModel(8, dir.path, true), dir.path / "a.glb");
            writePng(dir.path / "t.png", 7);
            const auto r = object(
                R"({"version":1,"mesh":"a.glb","autoLod":{"ratios":[0.5],"distances":[30]},"material":{"texture":"t.png"}})", dir.path);
            return tests::valueOf(as::compileObject(r, dir.path, fast()));
        };
        const auto a = compileIn("assetA");
        const auto b = compileIn("assetB_longer_name");
        CHECK(a == b);
        CHECK(!a.empty());
    }

    TEST_CASE("API-20 override replaces the texture of a textured glTF, fallback keeps its own")
    {
        tests::TempDir dir;
        save(gridModel(2, dir.path, true), dir.path / "textured.glb");
        save(gridModel(2, dir.path, false), dir.path / "plain.glb");
        writePng(dir.path / "obj.png", 33);

        auto load = [&](const char *mesh, const char *mode)
        {
            const std::string json =
                std::string(R"({"version":1,"mesh":")") + mesh + R"(","material":{"texture":"obj.png","textureMode":")" + mode + R"("}})";
            const auto r = object(json, dir.path);
            auto bytes = tests::valueOf(as::compileObject(r, dir.path, fast()));
            return std::make_pair(tests::valueOf(as::loadObject(bytes)), tests::valueOf(as::loadObjectSource(r, dir.path)));
        };
        {
            auto [compiled, source] = load("textured.glb", "override");
            CHECK(compiled.model->images.size() == 1); // celle de l'objet seulement
            CHECK(source.model->images.back().path.filename() == "obj.png");
            CHECK(source.model->materials[0].baseColor.texture == static_cast<int>(source.model->textures.size() - 1));
        }
        {
            auto [compiled, source] = load("textured.glb", "fallback");
            CHECK(compiled.model->images.size() == 1); // celle du glTF (own.png), pas obj.png
            CHECK(source.model->materials[0].baseColor.texture == 0);
            CHECK(source.model->images.size() == 2); // l'image de secours est ajoutée mais inutilisée
        }
        {
            auto [compiled, source] = load("plain.glb", "fallback");
            CHECK(compiled.model->materials[0].baseColor.valid()); // le glTF n'en avait pas : la texture de secours sert
            CHECK(source.model->materials[0].baseColor.valid());
        }
        {
            auto [compiled, source] = load("plain.glb", "override");
            CHECK(compiled.model->materials[0].baseColor.valid());
        }
    }

    TEST_CASE("API-20 the override applies to every material of the glTF")
    {
        as::Model m;
        m.materials.resize(3);
        m.materials[1].baseColor = {0, 0, 1.0f};
        as::ImageData img;
        img.name = "x";
        as::applyMaterialOverride(m, &img, as::TextureMode::kOverride, orosmo::core::Vec4{0.5f});
        for (const auto &mat : m.materials)
        {
            CHECK(mat.baseColor.texture == 0);
            CHECK(mat.baseColorFactor.x == doctest::Approx(0.5f));
        }
        as::Model f;
        f.materials.resize(2);
        f.textures.push_back({0, -1});
        f.images.resize(1);
        f.materials[0].baseColor = {0, 0, 1.0f};
        as::applyMaterialOverride(f, &img, as::TextureMode::kFallback, orosmo::core::Vec4{1.0f});
        CHECK(f.materials[0].baseColor.texture == 0);
        CHECK(f.materials[1].baseColor.texture == 1);
    }

    TEST_CASE("API-20 autoLod and explicit levels are merged and sorted by distance")
    {
        tests::TempDir dir;
        save(gridModel(16, dir.path, false), dir.path / "big.glb");
        save(gridModel(3, dir.path, false), dir.path / "mid.glb");
        const auto r = object(R"({"version":1,"mesh":"big.glb",
            "lod":[{"mesh":"mid.glb","distance":40}],
            "autoLod":{"ratios":[0.5,0.2],"distances":[20,80]},
            "shadow":{"autoLod":{"ratios":[0.25],"distances":[10]}}})",
                              dir.path);
        const auto file = tests::valueOf(as::compileObject(r, dir.path, fast()));
        for (const auto &o : {tests::valueOf(as::loadObject(file)), tests::valueOf(as::loadObjectSource(r, dir.path))})
        {
            REQUIRE(o.lod.size() == 3);
            CHECK(o.lod[0].distance == 20.0f);
            CHECK(o.lod[1].distance == 40.0f);
            CHECK(o.lod[2].distance == 80.0f);
            CHECK(triangles(*o.lod[0].model) < triangles(*o.model));
            CHECK(triangles(*o.lod[1].model) == 18); // explicite : mid.glb (3x3 cases)
            CHECK(triangles(*o.lod[2].model) < triangles(*o.lod[0].model));
            REQUIRE(o.shadowLod.size() == 1);
            CHECK(o.shadowLod[0].distance == 10.0f);
            CHECK(triangles(*o.shadowLod[0].model) < triangles(*o.lod[0].model));
        }
    }

    TEST_CASE("API-20 a primitive shape keeps its texture and tint, compiled or from source")
    {
        tests::TempDir dir;
        writePng(dir.path / "t.png", 5);
        const auto r = object(R"({"version":1,"shape":"cube","material":{"texture":"t.png","tint":[1,0,0,1]},"scale":[3,1,1]})", dir.path);
        const auto file = tests::valueOf(as::compileObject(r, dir.path, fast()));
        const auto c = tests::valueOf(as::loadObject(file));
        const auto s = tests::valueOf(as::loadObjectSource(r, dir.path));
        for (const auto *o : {&c, &s})
        {
            CHECK(*o->shape == as::ShapeKind::kCube);
            CHECK(o->tint == orosmo::core::Vec4{1, 0, 0, 1});
            CHECK(o->scale == orosmo::core::Vec3{3, 1, 1});
            CHECK_FALSE(o->shapeTexture.empty());
            CHECK_FALSE(o->model);
        }
        CHECK(as::isKtx2(c.shapeTexture));
        CHECK_FALSE(as::isKtx2(s.shapeTexture)); // développement : le PNG source tel quel
    }

    TEST_CASE("API-41 the animation keys of an object are kept, compiled or from source ; absent in an older file")
    {
        tests::TempDir dir;
        const auto r = object(
            R"({"version":1,"shape":"cube","defaultAnimation":"respire","defaultAnimationFade":0.25,"animationEndPose":"rest"})", dir.path);
        const auto c = tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(r, dir.path, fast()))));
        const auto s = tests::valueOf(as::loadObjectSource(r, dir.path));
        for (const auto *o : {&c, &s})
        {
            CHECK(o->defaultAnimation == "respire");
            CHECK(o->defaultAnimationFade == doctest::Approx(0.25f));
            CHECK(*o->endPose == as::EndPose::kRest);
        }
        const auto plain = object(R"({"version":1,"shape":"cube"})", dir.path);
        const auto p = tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(plain, dir.path, fast()))));
        CHECK(p.defaultAnimation.empty());
        CHECK_FALSE(p.endPose.has_value());
    }

    TEST_CASE("API-20 an animated object embeds the original glTF, applies the override on load and refuses autoLod")
    {
        tests::TempDir dir;
        as::Model m = gridModel(2, dir.path, false);
        m.meshes[0].primitives[0].joints.assign(m.meshes[0].primitives[0].positions.size(), glm::u16vec4(0));
        m.meshes[0].primitives[0].weights.assign(m.meshes[0].primitives[0].positions.size(), orosmo::core::Vec4(1, 0, 0, 0));
        as::NodeData joint;
        joint.name = "joint";
        joint.parent = 0;
        m.nodes[0].children.push_back(1);
        m.nodes.push_back(joint);
        m.nodes[0].skin = 0;
        as::SkinData skin;
        skin.joints.push_back(1);
        skin.inverseBindMatrices.push_back(orosmo::core::Mat4(1.0f));
        m.skins.push_back(skin);
        as::AnimationData anim;
        anim.name = "wave";
        as::AnimationChannel ch;
        ch.node = 1;
        ch.times = std::vector<float>{0.0f, 1.0f};
        ch.values = std::vector<float>{0, 0, 0, 0, 1, 0};
        anim.channels.push_back(ch);
        anim.duration = 1.0f;
        m.animations.push_back(anim);
        save(m, dir.path / "anim.glb");
        writePng(dir.path / "t.png", 5);

        const auto r = object(R"({"version":1,"mesh":"anim.glb","material":{"texture":"t.png","tint":[0.5,0.5,0.5,1]}})", dir.path);
        const auto file = tests::valueOf(as::compileObject(r, dir.path, fast()));
        const auto o = tests::valueOf(as::loadObject(file));
        CHECK(o.animated);
        CHECK(o.model->animations.size() == 1);
        CHECK(o.model->skins.size() == 1);
        CHECK(o.model->materials[0].baseColor.valid());
        CHECK(o.model->materials[0].baseColorFactor.x == doctest::Approx(0.25f)); // 0.5 (glTF) x 0.5
        CHECK(as::isKtx2(o.model->images.back().encoded));
        CHECK(tests::valueOf(as::loadObjectSource(r, dir.path)).animated);

        const auto bad = object(R"({"version":1,"mesh":"anim.glb","autoLod":{"ratios":[0.5],"distances":[10]}})", dir.path);
        CHECK((tests::errorOf(as::compileObject(bad, dir.path, fast())) == ErrorCode::kUnsupported));
        CHECK((tests::errorOf(as::loadObjectSource(bad, dir.path)) == ErrorCode::kUnsupported));
    }

    TEST_CASE("API-20 missing sources report the file")
    {
        tests::TempDir dir;
        const auto r = object(R"({"version":1,"mesh":"ghost.glb"})", dir.path);
        auto e = as::compileObject(r, dir.path, fast());
        REQUIRE_FALSE(e.has_value());
        CHECK(e.error().message.find("ghost.glb") != std::string::npos);
        save(gridModel(2, dir.path, false), dir.path / "a.glb");
        const auto r2 = object(R"({"version":1,"mesh":"a.glb","material":{"texture":"ghost.png"}})", dir.path);
        CHECK_FALSE(as::compileObject(r2, dir.path, fast()).has_value());
    }

    TEST_CASE("API-20 every truncation and every corrupted byte of a compiled object is refused without reading outside")
    {
        tests::TempDir dir;
        save(gridModel(2, dir.path, true), dir.path / "a.glb");
        const auto r = object(R"({"version":1,"mesh":"a.glb"})", dir.path);
        const auto file = tests::valueOf(as::compileObject(r, dir.path, fast()));
        for (std::size_t n = 0; n < file.size(); n += (n < 400 ? 1 : 37))
        {
            CAPTURE(n);
            CHECK((tests::errorOf(as::loadObject(std::span<const std::byte>(file).first(n))) == ErrorCode::kParse));
        }
        for (std::size_t i = 0; i < file.size(); i += (i < 400 ? 1 : 53))
        {
            auto bad = file;
            bad[i] = static_cast<std::byte>(std::to_integer<int>(bad[i]) ^ 0xA5);
            CAPTURE(i);
            const auto res = as::loadObject(bad);
            if (res.has_value())
                CHECK(std::to_integer<int>(file[i]) == 0); // seuls les octets de remplissage échappent aux CRC
        }
    }

    TEST_CASE("API-20 a file from a newer format is kVersionMismatch, a group is not an object")
    {
        orosmo::core::ContainerInfo info;
        info.formatVersion = 9;
        info.minReader = 9;
        info.kind = as::kAssetKindObject;
        orosmo::core::ContainerWriter w(info);
        const auto meta = std::string("{}");
        w.add(orosmo::core::fourcc("META"), std::as_bytes(std::span(meta)));
        const auto future = tests::valueOf(w.finish());
        CHECK((tests::errorOf(as::loadObject(future)) == ErrorCode::kVersionMismatch));

        // META plus récent que le lecteur, conteneur lisible
        orosmo::core::ContainerInfo ok;
        ok.kind = as::kAssetKindObject;
        orosmo::core::ContainerWriter w2(ok);
        const auto meta2 = std::string(R"({"version":5})");
        w2.add(orosmo::core::fourcc("META"), std::as_bytes(std::span(meta2)));
        CHECK((tests::errorOf(as::loadObject(tests::valueOf(w2.finish()))) == ErrorCode::kVersionMismatch));

        orosmo::core::ContainerInfo g;
        g.kind = as::kAssetKindGroup;
        orosmo::core::ContainerWriter w3(g);
        w3.add(orosmo::core::fourcc("META"), std::as_bytes(std::span(meta2)));
        CHECK((tests::errorOf(as::loadObject(tests::valueOf(w3.finish()))) == ErrorCode::kInvalidArgument));
        // META absent ou invalide
        orosmo::core::ContainerWriter w4(ok);
        CHECK((tests::errorOf(as::loadObject(tests::valueOf(w4.finish()))) == ErrorCode::kParse));
        orosmo::core::ContainerWriter w5(ok);
        const auto garbage = std::string(R"({"version":1,"name":3})");
        w5.add(orosmo::core::fourcc("META"), std::as_bytes(std::span(garbage)));
        CHECK((tests::errorOf(as::loadObject(tests::valueOf(w5.finish()))) == ErrorCode::kParse));
    }

    TEST_CASE("API-20 a group compiles to an index ; objects stay separate, changed ones become variants, loading checks the hashes")
    {
        tests::TempDir dir;
        fs::create_directories(dir.path / "props");
        save(gridModel(4, dir.path, false), dir.path / "props" / "tree.glb");
        save(gridModel(4, dir.path, false), dir.path / "props" / "rock.glb");
        std::map<std::string, std::string> files{
            {"decor.group.json", R"({"version":1,"name":"decor","position":[5,0,0],
                "defaults":{"shadow":{"maxDistance":40},"scale":[2,2,2],"material":{"tint":[0.5,0.5,0.5,1]}},
                "objects":["props/tree.object.json",{"ref":"props/tree.object.json","position":[3,0,0]},"props/rock.object.json"]})"},
            {"props/tree.object.json", R"({"version":1,"mesh":"tree.glb","material":{"tint":[0.5,0.5,0.5,1]}})"},
            {"props/rock.object.json", R"({"version":1,"mesh":"rock.glb"})"}};
        for (const auto &[name, text] : files)
            std::ofstream(dir.path / name, std::ios::binary) << text;
        const auto reader = as::fileReader(dir.path.string());
        const auto group = tests::valueOf(as::resolveGroup("decor.group.json", reader));
        REQUIRE(group.entries.size() == 3);
        CHECK(group.entries[0].shared);       // la teinte du groupe est celle de l'objet
        CHECK_FALSE(group.entries[2].shared); // rock : la teinte du groupe change son matériau

        const auto compiled = tests::valueOf(as::compileGroup(group, dir.path, fast()));
        CHECK(tests::valueOf(as::assetKind(compiled.group)) == as::kAssetKindGroup);
        REQUIRE(compiled.objects.size() == 2); // tree (deux entrées, un fichier) + variante de rock
        CHECK(compiled.objects[0].path == "props/tree.asset");
        CHECK(compiled.objects[1].path.rfind("props/rock.", 0) == 0);
        CHECK(compiled.objects[1].path != "props/rock.asset");

        const auto index = tests::valueOf(as::readGroupIndex(compiled.group));
        CHECK(index.name == "decor");
        CHECK(*index.placement.position == orosmo::core::Vec3{5, 0, 0});
        REQUIRE(index.entries.size() == 3);
        CHECK(index.entries[1].local.position == orosmo::core::Vec3{3, 0, 0});
        CHECK(index.entries[0].params.scale == orosmo::core::Vec3{2.0f});
        CHECK(*index.entries[0].params.maxDistance == 40.0f);

        std::map<std::string, std::vector<std::byte>> out;
        for (const auto &f : compiled.objects)
            out[f.path] = f.bytes;
        const as::ReadBytes read = [&](const std::string &p) -> orosmo::core::Result<std::vector<std::byte>>
        {
            const auto it = out.find(p);
            if (it == out.end())
                return orosmo::core::makeError(ErrorCode::kNotFound, p);
            return it->second;
        };
        const auto loaded = tests::valueOf(as::loadGroup(compiled.group, read));
        REQUIRE(loaded.objects.size() == 3);
        CHECK(loaded.objects[0]->scale == orosmo::core::Vec3{2.0f});
        CHECK(*loaded.objects[0]->maxDistance == 40.0f);
        CHECK(loaded.objects[0]->model == loaded.objects[0]->model);
        CHECK(loaded.objects[2]->model->materials[0].baseColorFactor.x == doctest::Approx(0.25f));
        // les mêmes entrées depuis les sources
        const auto src = tests::valueOf(as::loadGroupSource("decor.group.json", dir.path));
        CHECK(src.objects.size() == 3);
        CHECK(src.objects[2]->model->materials[0].baseColorFactor.x == doctest::Approx(0.25f));

        // un objet recompilé autrement : empreinte fausse
        out["props/tree.asset"].push_back(std::byte{0});
        CHECK((tests::errorOf(as::loadGroup(compiled.group, read)) == ErrorCode::kParse));
        out.erase("props/tree.asset");
        CHECK((tests::errorOf(as::loadGroup(compiled.group, read)) == ErrorCode::kNotFound));
        // deux compilations du groupe : mêmes octets
        const auto again = tests::valueOf(as::compileGroup(group, dir.path, fast()));
        CHECK(again.group == compiled.group);
        // un groupe n'est pas un objet et inversement
        CHECK((tests::errorOf(as::readGroupIndex(compiled.objects[0].bytes)) == ErrorCode::kInvalidArgument));
    }
    TEST_CASE("API-40 the glow of an object file is kept, compiled or from source ; an object without one has none")
    {
        tests::TempDir dir;
        const auto r = object(R"({"version":1,"shape":"sphere","material":{"glow":{"color":[1,0.5,0],"strength":3}}})", dir.path);
        const auto c = tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(r, dir.path, fast()))));
        const auto s = tests::valueOf(as::loadObjectSource(r, dir.path));
        for (const auto *o : {&c, &s})
        {
            REQUIRE(o->glow.has_value());
            CHECK(*o->glow == orosmo::core::Vec4{1.0f, 0.5f, 0.0f, 3.0f});
        }
        const auto plain = object(R"({"version":1,"shape":"sphere"})", dir.path);
        CHECK_FALSE(tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(plain, dir.path, fast())))).glow.has_value());
    }
    TEST_CASE("M10-L7c8 generateLightmapUvs of an object file : UV2 for the primitives without TEXCOORD_1, compiled or from the "
              "sources ; the same bytes twice ; a TEXCOORD_1 of the file is kept ; without the key, nothing changes")
    {
        tests::TempDir dir;
        // Two primitives : one without TEXCOORD_1, one with its own (a quarter of the square).
        as::Model model = gridModel(4, dir.path, false);
        as::MeshPrimitive own = grid(2);
        for (const orosmo::core::Vec2 &uv : own.uv0)
            own.uv1.push_back(uv * 0.5f);
        model.meshes[0].primitives.push_back(own);
        save(model, dir.path / "wall.glb");
        const auto inUnitSquare = [](const as::MeshPrimitive &p)
        {
            return p.uv1.size() == p.positions.size() &&
                   std::all_of(p.uv1.begin(), p.uv1.end(),
                               [](const orosmo::core::Vec2 &uv) { return uv.x >= 0.0f && uv.x <= 1.0f && uv.y >= 0.0f && uv.y <= 1.0f; });
        };

        const auto plain = object(R"({"version":1,"mesh":"wall.glb"})", dir.path);
        const auto asked = object(R"({"version":1,"mesh":"wall.glb","generateLightmapUvs":true})", dir.path);
        CHECK_FALSE(plain.generateLightmapUvs);
        CHECK(asked.generateLightmapUvs);
        CHECK_FALSE(as::sameGeometry(plain, asked));

        // Without the key : as before (no UV2 made).
        const auto plainFile = tests::valueOf(as::compileObject(plain, dir.path, fast()));
        const auto plainCompiled = tests::valueOf(as::loadObject(plainFile));
        const auto plainSource = tests::valueOf(as::loadObjectSource(plain, dir.path));
        for (const auto *o : {&plainCompiled, &plainSource})
        {
            REQUIRE(o->model->meshes.at(0).primitives.size() == 2);
            CHECK(o->model->meshes[0].primitives[0].uv1.empty());
            CHECK(o->model->meshes[0].primitives[1].uv1.size() == o->model->meshes[0].primitives[1].positions.size());
        }

        // With the key : compiled.
        const auto file = tests::valueOf(as::compileObject(asked, dir.path, fast()));
        CHECK(file != plainFile);
        CHECK(file == tests::valueOf(as::compileObject(asked, dir.path, fast()))); // the same bytes twice
        const auto compiled = tests::valueOf(as::loadObject(file));
        // From the sources (development) : made at the reading, the same twice.
        const auto source = tests::valueOf(as::loadObjectSource(asked, dir.path));
        const auto again = tests::valueOf(as::loadObjectSource(asked, dir.path));
        for (const auto *o : {&compiled, &source})
        {
            REQUIRE(o->model->meshes.at(0).primitives.size() == 2);
            const as::MeshPrimitive &made = o->model->meshes[0].primitives[0];
            const as::MeshPrimitive &kept = o->model->meshes[0].primitives[1];
            CHECK(inUnitSquare(made));
            const auto [low, high] =
                std::minmax_element(made.uv1.begin(), made.uv1.end(), [](const auto &a, const auto &b) { return a.x < b.x; });
            CHECK(high->x - low->x > 0.5f); // unwrapped over the square, not left at one point
            CHECK(inUnitSquare(kept));
            CHECK(std::all_of(kept.uv1.begin(), kept.uv1.end(),
                              [](const orosmo::core::Vec2 &uv) { return uv.x <= 0.5001f && uv.y <= 0.5001f; }));
        }
        const as::MeshPrimitive &a = source.model->meshes[0].primitives[0];
        const as::MeshPrimitive &b = again.model->meshes[0].primitives[0];
        CHECK(a.positions == b.positions);
        CHECK(a.uv1 == b.uv1);
        CHECK(a.indices == b.indices);
        CHECK(source.model->meshes[0].primitives[1].uv1 == model.meshes[0].primitives[1].uv1); // kept as written

        // A group's defaults give it to its objects (a leaf like the others) ; the object's own value wins.
        const auto group = tests::valueOf(as::parseGroup(R"({"version":1,"defaults":{"generateLightmapUvs":true}})", "g.group.json"));
        const as::ObjectDesc *chain[] = {&group.defaults};
        CHECK(
            tests::valueOf(as::resolveObject(tests::valueOf(as::parseObject(R"({"version":1,"mesh":"wall.glb"})", "o.object.json")), chain))
                .generateLightmapUvs);
        CHECK_FALSE(
            tests::valueOf(as::resolveObject(tests::valueOf(as::parseObject(
                                                 R"({"version":1,"mesh":"wall.glb","generateLightmapUvs":false})", "o.object.json")),
                                             chain))
                .generateLightmapUvs);
        CHECK((tests::errorOf(as::parseObject(R"({"version":1,"mesh":"wall.glb","generateLightmapUvs":1})", "o.object.json")) ==
               ErrorCode::kParse));
    }

    TEST_CASE("M10bis-G1090 source fingerprint of an object file : the same read from the sources and from the compiled .asset "
              "(whose geometry differs) ; it follows the geometry ; none for a simplified level or a glTF read directly")
    {
        tests::TempDir dir;
        save(gridModel(6, dir.path, false), dir.path / "floor.glb");
        const auto r =
            object(R"({"version":1,"mesh":"floor.glb","generateLightmapUvs":true,"autoLod":{"ratios":[0.5],"distances":[30]}})", dir.path);
        const auto compiled = tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(r, dir.path, fast()))));
        const auto source = tests::valueOf(as::loadObjectSource(r, dir.path));
        const as::MeshPrimitive &c = compiled.model->meshes.at(0).primitives.at(0);
        const as::MeshPrimitive &s = source.model->meshes.at(0).primitives.at(0);
        // The problem (G1090) : the compiled geometry (vertices reordered, normals and UV2 quantized) is not the one of the sources.
        CHECK(as::geometryFingerprint(c) != as::geometryFingerprint(s));
        // The answer : both carry the fingerprint of the sources (UV2 included), kept in the .asset.
        REQUIRE(s.sourceFingerprint.has_value());
        REQUIRE(c.sourceFingerprint.has_value());
        CHECK(*s.sourceFingerprint == as::geometryFingerprint(s));
        CHECK(*c.sourceFingerprint == *s.sourceFingerprint);
        CHECK(s.sourceFingerprint->vertexCount == s.positions.size());
        CHECK(s.sourceFingerprint->indexCount == s.indices.size());
        // A simplified level is another geometry : no fingerprint of the sources.
        for (const auto *o : {&compiled, &source})
        {
            REQUIRE(o->lod.size() == 1);
            CHECK_FALSE(o->lod[0].model->meshes.at(0).primitives.at(0).sourceFingerprint.has_value());
        }
        // Another geometry, another fingerprint ; a glTF read directly has none.
        save(gridModel(5, dir.path, false), dir.path / "floor.glb");
        const auto changed = tests::valueOf(as::loadObjectSource(r, dir.path));
        CHECK(changed.model->meshes.at(0).primitives.at(0).sourceFingerprint != s.sourceFingerprint);
        CHECK_FALSE(tests::valueOf(as::loadGltf(dir.path / "floor.glb")).meshes.at(0).primitives.at(0).sourceFingerprint.has_value());
        // Rule 9 : a fixed value (FNV-1a of the bit patterns, the same on every platform).
        as::MeshPrimitive tiny;
        tiny.positions = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, -0.0f, 1.0f}};
        tiny.normals.assign(3, {0.0f, 1.0f, 0.0f});
        tiny.uv1 = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
        tiny.indices = std::vector<std::uint32_t>{0, 2, 1};
        const as::GeometryFingerprint print = as::geometryFingerprint(tiny);
        CHECK(print.hash == 0x5b61ffc56b2eef7bu);
        CHECK(print.vertexCount == 3);
        CHECK(print.indexCount == 3);
        tiny.positions[2].y = 0.0f; // -0 hashed as +0
        CHECK(as::geometryFingerprint(tiny) == print);
        // Every NaN (sign, payload) is hashed as the canonical one (review of #168).
        tiny.positions[1].y = std::bit_cast<float>(0x7FC00000u);
        const as::GeometryFingerprint quiet = as::geometryFingerprint(tiny);
        CHECK(quiet != print);
        tiny.positions[1].y = std::bit_cast<float>(0xFFC01234u);
        CHECK(as::geometryFingerprint(tiny) == quiet);
        tiny.positions[1].y = std::bit_cast<float>(0x7F800001u);
        CHECK(as::geometryFingerprint(tiny) == quiet);
    }

    TEST_CASE("M10bis-G1090 malformed source fingerprints in a .asset : the object is still read, without them, and one warning says "
              "so (review of #168)")
    {
        tests::TempDir dir;
        save(gridModel(3, dir.path, false), dir.path / "floor.glb");
        const auto r = object(R"({"version":1,"mesh":"floor.glb","generateLightmapUvs":true})", dir.path);
        const auto file = tests::valueOf(as::compileObject(r, dir.path, fast()));
        REQUIRE(tests::valueOf(as::loadObject(file)).model->meshes.at(0).primitives.at(0).sourceFingerprint.has_value());
        // The same file, its META rewritten with a bad `sources` (each time another fault).
        orosmo::core::ContainerReadOptions read;
        read.readerVersion = as::kAssetFormatVersion;
        const auto container = tests::valueOf(orosmo::core::ContainerReader::open(file, read, "floor"));
        const orosmo::core::SectionView *metaSection = container.find(orosmo::core::fourcc("META"));
        REQUIRE(metaSection != nullptr);
        const auto meta =
            orosmo::core::Json::parse(std::string(reinterpret_cast<const char *>(metaSection->data.data()), metaSection->data.size()));
        REQUIRE(meta.at("models").at(0).at("meshes").at(0).contains("sources"));
        for (const char *bad : {R"("x")", R"([])", R"([[1, 2]])", R"([[1, 2, -3]])", R"([[1, 2, 4294967296]])", R"([[1.5, 2, 3]])"})
        {
            CAPTURE(bad);
            auto changed = meta;
            changed["models"][0]["meshes"][0]["sources"] = orosmo::core::Json::parse(bad);
            orosmo::core::ContainerInfo info;
            info.formatVersion = container.formatVersion();
            info.minReader = container.formatVersion();
            info.kind = container.kind();
            orosmo::core::ContainerWriter w(info);
            for (const orosmo::core::SectionView &section : container.sections())
            {
                if (section.tag != orosmo::core::fourcc("META"))
                    w.add(section.tag, section.data, section.flags);
                else
                {
                    const std::string text = changed.dump();
                    w.add(section.tag, std::as_bytes(std::span(text)), section.flags);
                }
            }
            const auto rewritten = tests::valueOf(w.finish());
            // Repeated messages are grouped (one record, its `repetition` grows) : count them all, before and after.
            const auto warnings = []
            {
                std::size_t count = 0;
                for (const auto &record : orosmo::core::Logger::RecordsSince(0))
                    if (record.message.find("malformed source fingerprints") != std::string::npos)
                        count += record.repetition;
                return count;
            };
            const std::size_t before = warnings();
            const auto loaded = as::loadObject(rewritten);
            REQUIRE(loaded.has_value());
            const as::MeshPrimitive &p = loaded->model->meshes.at(0).primitives.at(0);
            CHECK_FALSE(p.sourceFingerprint.has_value());
            CHECK(p.positions.size() > 0);
            CHECK(warnings() - before == 1);
        }
    }

    TEST_CASE("M10-L7c8 generateModelLightmapUvs : every primitive without TEXCOORD_1, none twice ; an animated object is left as it is")
    {
        tests::TempDir dir;
        as::Model model = gridModel(4, dir.path, false);
        model.meshes[0].primitives.push_back(grid(2));
        CHECK(tests::valueOf(as::generateModelLightmapUvs(model)).generated == 2);
        const auto first = model.meshes[0].primitives[0].uv1;
        CHECK(first.size() == model.meshes[0].primitives[0].positions.size());
        const auto again = tests::valueOf(as::generateModelLightmapUvs(model)); // they have theirs now
        CHECK(again.generated == 0);
        CHECK(again.refused.empty());
        CHECK(model.meshes[0].primitives[0].uv1 == first);
        // An input invalid in itself (a malformed primitive, or a setting out of range) : an error, the model is left as it is.
        as::Model broken = gridModel(2, dir.path, false);
        broken.meshes[0].primitives.push_back(grid(2));
        broken.meshes[0].primitives[1].indices.push_back(0); // not a multiple of 3
        CHECK((tests::errorOf(as::generateModelLightmapUvs(broken)) == ErrorCode::kInvalidArgument));
        CHECK(broken.meshes[0].primitives[0].uv1.empty());
        as::Model fine = gridModel(2, dir.path, false);
        CHECK((tests::errorOf(as::generateModelLightmapUvs(fine, {.hardAngle = 0.0f})) == ErrorCode::kInvalidArgument));
        CHECK(fine.meshes[0].primitives[0].uv1.empty());

        // An animated object (an animation is enough) : the key is ignored (a warning), nothing is unwrapped.
        as::Model moving = gridModel(2, dir.path, false);
        as::AnimationData clip;
        clip.name = "rise";
        as::AnimationChannel channel;
        channel.node = 0;
        channel.times = std::vector<float>{0.0f, 1.0f};
        channel.values = std::vector<float>{0, 0, 0, 0, 1, 0};
        clip.channels.push_back(channel);
        clip.duration = 1.0f;
        moving.animations.push_back(clip);
        save(moving, dir.path / "fan.glb");
        const auto asked = object(R"({"version":1,"mesh":"fan.glb","generateLightmapUvs":true})", dir.path);
        const auto source = tests::valueOf(as::loadObjectSource(asked, dir.path));
        CHECK(source.animated);
        CHECK(source.model->meshes.at(0).primitives.at(0).uv1.empty());
        const auto compiled = tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(asked, dir.path, fast()))));
        CHECK(compiled.animated);
        CHECK(compiled.model->meshes.at(0).primitives.at(0).uv1.empty());
    }

    TEST_CASE("M10-L7c8 generateModelLightmapUvs : a primitive refused by the unwrap (degenerate triangles only) is left without "
              "UV2 and named in one warning ; the next ones are unwrapped, compiled or from the sources, the same bytes twice")
    {
        tests::TempDir dir;
        // First a primitive whose triangles all have no area (every vertex on a line, as some glTF exports have), then a valid one.
        as::Model model = gridModel(4, dir.path, false);
        as::MeshPrimitive flat = grid(2);
        for (orosmo::core::Vec3 &p : flat.positions)
            p.z = 0.0f;
        model.meshes[0].primitives.insert(model.meshes[0].primitives.begin(), flat);
        model.meshes[0].primitives.push_back(grid(3));
        // Warnings that name the refused primitive and only it (a repeated message is grouped : counted by its repetitions).
        const auto warnings = []
        {
            std::size_t count = 0;
            for (const orosmo::core::Logger::Record &r : orosmo::core::Logger::RecordsSince(0))
                if (r.level == orosmo::core::L_WARNING && r.message.find("generateLightmapUvs") != std::string::npos &&
                    r.message.find("mesh 0, primitive 0") != std::string::npos && r.message.find("primitive 1") == std::string::npos)
                    count += r.repetition;
            return count;
        };

        // Directly : the loop goes on after the refused primitive.
        {
            as::Model m = model;
            const std::size_t before = warnings();
            const auto report = tests::valueOf(as::generateModelLightmapUvs(m, {}, "wall.glb"));
            CHECK(report.generated == 2);
            REQUIRE(report.refused.size() == 1);
            CHECK(report.refused[0].mesh == 0);
            CHECK(report.refused[0].primitive == 0);
            CHECK_FALSE(report.refused[0].reason.empty());
            CHECK(warnings() - before == 1); // one warning for the model, naming the refused primitive
            CHECK(m.meshes[0].primitives[0].uv1.empty());
            CHECK(m.meshes[0].primitives[0].positions == flat.positions); // left as it was
            for (std::size_t p : {1u, 2u})
                CHECK(m.meshes[0].primitives[p].uv1.size() == m.meshes[0].primitives[p].positions.size());
        }

        // Through an object file : compiled and from the sources, no error, the valid primitives have their UV2.
        save(model, dir.path / "wall.glb");
        const auto asked = object(R"({"version":1,"mesh":"wall.glb","generateLightmapUvs":true})", dir.path);
        std::size_t before = warnings();
        const auto file = tests::valueOf(as::compileObject(asked, dir.path, fast()));
        CHECK(warnings() - before == 1);
        CHECK(file == tests::valueOf(as::compileObject(asked, dir.path, fast()))); // the same bytes twice
        const auto compiled = tests::valueOf(as::loadObject(file));
        before = warnings();
        const auto source = tests::valueOf(as::loadObjectSource(asked, dir.path));
        CHECK(warnings() - before == 1);
        const auto sourceAgain = tests::valueOf(as::loadObjectSource(asked, dir.path));
        for (const auto *o : {&compiled, &source})
        {
            REQUIRE(o->model->meshes.at(0).primitives.size() == 3);
            CHECK(o->model->meshes[0].primitives[0].uv1.empty());
            for (std::size_t p : {1u, 2u})
            {
                const as::MeshPrimitive &made = o->model->meshes[0].primitives[p];
                CHECK(made.uv1.size() == made.positions.size());
                CHECK(std::all_of(made.uv1.begin(), made.uv1.end(), [](const orosmo::core::Vec2 &uv)
                                  { return uv.x >= 0.0f && uv.x <= 1.0f && uv.y >= 0.0f && uv.y <= 1.0f; }));
            }
        }
        CHECK(source.model->meshes[0].primitives[2].uv1 == sourceAgain.model->meshes[0].primitives[2].uv1);
        // A static object (`shadow.static`, UV2 made at the compilation since L7c-1) is compiled too, no longer refused.
        const auto still = object(R"({"version":1,"mesh":"wall.glb","shadow":{"static":true}})", dir.path);
        CHECK(tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(still, dir.path, fast()))))
                  .model->meshes.at(0)
                  .primitives.at(2)
                  .uv1.size() > 0);
    }
}
