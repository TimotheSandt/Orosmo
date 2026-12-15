// API-19 : fichiers d'objet et de groupe : analyse, erreurs à chemin, version, fusion par champ feuille, groupes imbriqués, cycles.
#include <doctest/doctest.h>

#include <orosmo/assets/object_desc.hpp>

#include "../support/result_support.hpp"

#include <map>
#include <string>
#include <vector>

namespace as = orosmo::assets;
using orosmo::core::ErrorCode;

namespace
{

as::ReadText mapReader(std::map<std::string, std::string> files)
{
    return [files = std::move(files)](const std::string &path) -> orosmo::core::Result<std::string>
    {
        const auto it = files.find(path);
        if (it == files.end())
            return orosmo::core::makeError(ErrorCode::kNotFound, "no file " + path);
        return it->second;
    };
}

std::string errorMessage(const orosmo::core::Result<as::ObjectDesc> &r) { return r ? std::string() : r.error().message; }

bool has(const std::string &text, const char *needle) { return text.find(needle) != std::string::npos; }

constexpr const char *kMinimal = R"({"version":1,"mesh":"hero.glb"})";

} // namespace

TEST_SUITE("assets/object_desc")
{
    TEST_CASE("API-19 a minimal object takes the name of its file and leaves every other field undefined")
    {
        const auto d = tests::valueOf(as::parseObject(kMinimal, "props/hero.object.json"));
        CHECK(*d.name == "hero");
        CHECK(*d.mesh == "props/hero.glb");
        CHECK_FALSE(d.shape.has_value());
        CHECK_FALSE(d.scale.has_value());
        CHECK_FALSE(d.shadow.cast.has_value());
        CHECK_FALSE(d.lod.has_value());
        const auto r = tests::valueOf(as::resolveObject(d));
        CHECK(r.scale == orosmo::core::Vec3{1.0f});
        CHECK(r.tint == orosmo::core::Vec4{1.0f});
        CHECK(r.textureMode == as::TextureMode::kOverride);
        CHECK(r.lod.empty());
        CHECK_FALSE(r.cast.has_value()); // le moteur décide
        CHECK_FALSE(r.maxDistance.has_value());
    }

    TEST_CASE("API-19 every field of a full object is read")
    {
        const char *text = R"({
          "version": 1, "name": "hero", "shape": "sphere",
          "material": { "texture": "t/albedo.png", "textureMode": "fallback", "tint": [1, 0.5, 0.25, 1] },
          "scale": [2, 3, 4],
          "shadow": { "cast": false, "mode": "dedicated", "importance": "minor", "maxDistance": 80, "static": true }
        })";
        const auto d = tests::valueOf(as::parseObject(text, "hero.object.json"));
        CHECK(*d.shape == as::ShapeKind::kSphere);
        CHECK(*d.material.texture == "t/albedo.png");
        CHECK(*d.material.textureMode == as::TextureMode::kFallback);
        CHECK(*d.material.tint == orosmo::core::Vec4{1.0f, 0.5f, 0.25f, 1.0f});
        CHECK(*d.scale == orosmo::core::Vec3{2.0f, 3.0f, 4.0f});
        CHECK(*d.shadow.cast == false);
        CHECK(*d.shadow.mode == as::ShadowMode::kDedicated);
        CHECK(*d.shadow.importance == as::ShadowImportance::kMinor);
        CHECK(*d.shadow.maxDistance == 80.0f);
        CHECK(*d.shadow.isStatic == true);
    }

    TEST_CASE("API-19 lod entries and autoLod are read, with paths relative to the file")
    {
        const char *text = R"({"version":1,"mesh":"hero.glb",
          "lod":[{"mesh":"lod/hero1.glb","distance":20},{"mesh":"../shared/hero2.glb","distance":60}],
          "autoLod":{"ratios":[0.5,0.25],"distances":[100,200],"error":0.02},
          "shadow":{"lod":[{"mesh":"s.glb","distance":15}],"autoLod":{"ratios":[0.3],"distances":[50]}}})";
        const auto d = tests::valueOf(as::parseObject(text, "a/b/hero.object.json"));
        REQUIRE(d.lod.has_value());
        CHECK((*d.lod)[0].mesh == "a/b/lod/hero1.glb");
        CHECK((*d.lod)[1].mesh == "a/shared/hero2.glb");
        CHECK((*d.lod)[1].distance == 60.0f);
        CHECK(*d.autoLod.ratios == std::vector<float>{0.5f, 0.25f});
        CHECK(*d.autoLod.error == doctest::Approx(0.02f));
        CHECK((*d.shadow.lod)[0].mesh == "a/b/s.glb");
        const auto r = tests::valueOf(as::resolveObject(d));
        REQUIRE(r.autoLod.has_value());
        CHECK(r.autoLod->distances == std::vector<float>{100.0f, 200.0f});
        REQUIRE(r.shadowAutoLod.has_value());
        CHECK(r.shadowAutoLod->error == doctest::Approx(0.01f));
    }

    TEST_CASE("API-19 errors name the file and the exact field path")
    {
        auto bad = [](const char *text) { return errorMessage(as::parseObject(text, "o.object.json")); };
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","shadow":{"lod":[{"mesh":"x.glb","distance":5},{"mesh":"y.glb","distance":"far"}]}})"),
                  "o.object.json: shadow.lod[1].distance: expected a number"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","shadow":{"lod":[{"mesh":"x.glb"}]}})"),
                  "shadow.lod[0].distance: required field is missing"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","lod":[{"mesh":"x.glb","distance":9},{"mesh":"y.glb","distance":9}]})"),
                  "lod[1].distance: distances must be strictly increasing"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","scale":[1,2]})"), "scale: expected an array of 3 numbers"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","scale":[1,0,1]})"), "scale[1]: value out of range"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","shadow":{"mode":"fancy"}})"), "shadow.mode: unknown value \"fancy\""));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","material":{"textureMode":"x"}})"), "material.textureMode"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","shadow":{"maxDistance":-1}})"), "shadow.maxDistance: must be at least"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","autoLod":{"ratios":[0.5,0.6],"distances":[1,2]}})"),
                  "autoLod.ratios[1]: values must be strictly decreasing"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","autoLod":{"ratios":[1.5],"distances":[1]}})"),
                  "autoLod.ratios[0]: value out of range"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","shadow":{"cast":1}})"), "shadow.cast: expected true or false"));
        CHECK(has(bad(R"({"version":1,"mesh":"a.glb","shadow":5})"), "shadow: expected an object"));
        CHECK(has(bad(R"({"version":1,"mesh":""})"), "mesh: expected a non-empty string"));
    }

    TEST_CASE("API-19 null, wrong types and broken JSON are kParse")
    {
        auto code = [](const char *text) { return tests::errorOf(as::parseObject(text, "o.object.json")); };
        CHECK((code(R"({"version":1,"mesh":null})") == ErrorCode::kParse));
        CHECK((code(R"({"version":1,"mesh":3})") == ErrorCode::kParse));
        CHECK((code(R"({"version":1,"mesh":"a.glb")") == ErrorCode::kParse));
        CHECK((code("[]") == ErrorCode::kParse));
        CHECK((code("") == ErrorCode::kParse));
        CHECK((code(R"({"version":1})") == ErrorCode::kParse));                               // ni mesh ni shape
        CHECK((code(R"({"version":1,"mesh":"a.glb","shape":"cube"})") == ErrorCode::kParse)); // les deux
        CHECK((code(R"({"version":1,"shape":"torus"})") == ErrorCode::kParse));
    }

    TEST_CASE("API-19 the schema version is required, and a newer one is kVersionMismatch")
    {
        auto code = [](const char *text) { return tests::errorOf(as::parseObject(text, "o.object.json")); };
        CHECK((code(R"({"mesh":"a.glb"})") == ErrorCode::kParse));
        CHECK((code(R"({"version":"1","mesh":"a.glb"})") == ErrorCode::kParse));
        CHECK((code(R"({"version":1.5,"mesh":"a.glb"})") == ErrorCode::kParse));
        CHECK((code(R"({"version":0,"mesh":"a.glb"})") == ErrorCode::kParse));
        CHECK((code(R"({"version":2,"mesh":"a.glb"})") == ErrorCode::kVersionMismatch));
        CHECK((code(R"({"version":99,"mesh":"a.glb","unknown":{}})") == ErrorCode::kVersionMismatch));
        auto g = as::parseGroup(R"({"version":2})", "g.group.json");
        REQUIRE_FALSE(g.has_value());
        CHECK((g.error().code == ErrorCode::kVersionMismatch));
    }

    TEST_CASE("API-19 an unknown field is ignored with a warning, not an error")
    {
        std::vector<std::string> warnings;
        const auto d = as::parseObject(R"({"version":1,"mesh":"a.glb","colour":3,"shadow":{"blur":1}})", "o.object.json", &warnings);
        REQUIRE(d.has_value());
        REQUIRE(warnings.size() == 2);
        CHECK(has(warnings[0], "colour"));
        CHECK(has(warnings[1], "shadow.blur"));
    }

    TEST_CASE("API-19 forbidden paths are kInvalidArgument")
    {
        auto code = [](const char *mesh)
        { return tests::errorOf(as::parseObject(std::string(R"({"version":1,"mesh":")") + mesh + "\"}", "p/o.object.json")); };
        CHECK((code("../../out.glb") == ErrorCode::kInvalidArgument));
        CHECK((code("/etc/x.glb") == ErrorCode::kInvalidArgument));
        CHECK((code("C:/x.glb") == ErrorCode::kInvalidArgument));
        CHECK((code("a\\\\b.glb") == ErrorCode::kInvalidArgument));
        CHECK((code("../ok.glb") == std::nullopt));
        CHECK(tests::valueOf(as::joinAssetPath("a/b/f.json", "./c/../d.png")) == "a/b/d.png");
        CHECK((tests::errorOf(as::joinAssetPath("f.json", "..")) == ErrorCode::kInvalidArgument));
    }

    TEST_CASE("API-19 the object wins per leaf field, then the group, then the engine")
    {
        const auto tree = tests::valueOf(as::parseObject(
            R"({"version":1,"mesh":"tree.glb","shadow":{"maxDistance":30,"lod":[{"mesh":"t1.glb","distance":10}]}})", "tree.object.json"));
        const auto group = tests::valueOf(as::parseGroup(
            R"({"version":1,"defaults":{"shadow":{"mode":"ordinary","maxDistance":40,"importance":"minor","lod":[{"mesh":"g1.glb","distance":5},{"mesh":"g2.glb","distance":9}]},
                 "scale":[2,2,2]}})",
            "decor.group.json"));
        const as::ObjectDesc *chain[] = {&group.defaults};
        const auto r = tests::valueOf(as::resolveObject(tree, chain));
        CHECK(*r.maxDistance == 30.0f);              // l'objet l'emporte
        CHECK(*r.mode == as::ShadowMode::kOrdinary); // pris du groupe, feuille voisine
        CHECK(*r.importance == as::ShadowImportance::kMinor);
        CHECK(r.scale == orosmo::core::Vec3{2.0f}); // groupe
        REQUIRE(r.shadowLod.size() == 1);           // le tableau de l'objet REMPLACE celui du groupe
        CHECK(r.shadowLod[0].mesh == "t1.glb");
        CHECK_FALSE(r.cast.has_value()); // ni l'un ni l'autre : défaut du moteur
    }

    TEST_CASE("API-19 an array in the object, even empty, replaces the one of the group")
    {
        const auto o = tests::valueOf(as::parseObject(R"({"version":1,"mesh":"a.glb","lod":[]})", "o.object.json"));
        const auto g =
            tests::valueOf(as::parseGroup(R"({"version":1,"defaults":{"lod":[{"mesh":"x.glb","distance":3}]}})", "g.group.json"));
        const as::ObjectDesc *chain[] = {&g.defaults};
        CHECK(tests::valueOf(as::resolveObject(o, chain)).lod.empty());
        const auto o2 = tests::valueOf(as::parseObject(kMinimal, "o.object.json"));
        CHECK(tests::valueOf(as::resolveObject(o2, chain)).lod.size() == 1);
    }

    TEST_CASE("API-19 mergeObjectDesc is a strict priority, not a mix of blocks")
    {
        as::ObjectDesc high, low;
        high.material.tint = orosmo::core::Vec4{0.5f};
        low.material.tint = orosmo::core::Vec4{0.1f};
        low.material.texture = "t.png";
        low.shadow.cast = true;
        const auto m = as::mergeObjectDesc(high, low);
        CHECK(*m.material.tint == orosmo::core::Vec4{0.5f});
        CHECK(*m.material.texture == "t.png");
        CHECK(*m.shadow.cast == true);
        CHECK(as::mergeObjectDesc(low, high) != m);
    }

    TEST_CASE("API-19 autoLod must be complete and cannot collide with an explicit level")
    {
        auto resolve = [](const char *text)
        { return tests::errorOf(as::resolveObject(tests::valueOf(as::parseObject(text, "o.object.json")))); };
        CHECK((resolve(R"({"version":1,"mesh":"a.glb","autoLod":{"ratios":[0.5]}})") == ErrorCode::kInvalidArgument));
        CHECK((resolve(R"({"version":1,"mesh":"a.glb","autoLod":{"ratios":[0.5],"distances":[1,2]}})") == ErrorCode::kInvalidArgument));
        CHECK((
            resolve(R"({"version":1,"mesh":"a.glb","lod":[{"mesh":"b.glb","distance":10}],"autoLod":{"ratios":[0.5],"distances":[10]}})") ==
            ErrorCode::kInvalidArgument));
        CHECK((resolve(R"({"version":1,"shape":"cube","autoLod":{"ratios":[0.5],"distances":[10]}})") == ErrorCode::kInvalidArgument));
        CHECK(
            (resolve(R"({"version":1,"mesh":"a.glb","lod":[{"mesh":"b.glb","distance":5}],"autoLod":{"ratios":[0.5],"distances":[10]}})") ==
             std::nullopt));
    }

    TEST_CASE("API-19 a group lists objects with placements, and defaults cannot name an object")
    {
        const auto g = tests::valueOf(as::parseGroup(
            R"({"version":1,"name":"decor","position":[1,2,3],"scale":[2,2,2],
                "objects":["a.object.json",{"ref":"sub/b.object.json","position":[5,0,0],"rotation":[0,90,0]}]})",
            "d/decor.group.json"));
        CHECK(*g.name == "decor");
        CHECK(*g.placement.position == orosmo::core::Vec3{1.0f, 2.0f, 3.0f});
        REQUIRE(g.objects.size() == 2);
        CHECK(g.objects[0].ref == "d/a.object.json");
        CHECK(g.objects[1].ref == "d/sub/b.object.json");
        CHECK(*g.objects[1].placement.rotation == orosmo::core::Vec3{0.0f, 90.0f, 0.0f});
        CHECK_FALSE(g.objects[0].placement.position.has_value());
        CHECK((tests::errorOf(as::parseGroup(R"({"version":1,"defaults":{"mesh":"x.glb"}})", "g.group.json")) == ErrorCode::kParse));
        CHECK((tests::errorOf(as::parseGroup(R"({"version":1,"objects":[{"position":[0,0,0]}]})", "g.group.json")) == ErrorCode::kParse));
        CHECK((tests::errorOf(as::parseGroup(R"({"version":1,"objects":[3]})", "g.group.json")) == ErrorCode::kParse));
    }

    TEST_CASE("API-19 a group is at the origin by default and its objects are placed relative to each other")
    {
        const auto read = mapReader(
            {{"g.group.json", R"({"version":1,"objects":["a.object.json",{"ref":"a.object.json","position":[10,0,0],"scale":[2,2,2]}]})"},
             {"a.object.json", kMinimal}});
        const auto g = tests::valueOf(as::resolveGroup("g.group.json", read));
        REQUIRE(g.entries.size() == 2);
        CHECK(as::entryWorldTransform(g, g.entries[0]).position == orosmo::core::Vec3{0.0f});
        CHECK(as::entryWorldTransform(g, g.entries[1]).position == orosmo::core::Vec3{10.0f, 0.0f, 0.0f});
        CHECK(as::entryWorldTransform(g, g.entries[1]).scale == orosmo::core::Vec3{2.0f});
    }

    TEST_CASE("API-19 the position of the group comes from its file, and the code wins field by field")
    {
        const auto read = mapReader({{"g.group.json", R"({"version":1,"position":[100,0,0],"scale":[2,2,2],
                                       "objects":[{"ref":"a.object.json","position":[1,0,0]}]})"},
                                     {"a.object.json", kMinimal}});
        const auto g = tests::valueOf(as::resolveGroup("g.group.json", read));
        auto w = as::entryWorldTransform(g, g.entries[0]);
        CHECK(w.position.x == doctest::Approx(102.0f)); // 100 + 2 * 1
        CHECK(w.scale == orosmo::core::Vec3{2.0f});
        as::Placement code;
        code.position = orosmo::core::Vec3{0.0f, 5.0f, 0.0f};
        w = as::entryWorldTransform(g, g.entries[0], code);
        CHECK(w.position.x == doctest::Approx(2.0f)); // position du code, échelle du JSON (non remplacée)
        CHECK(w.position.y == doctest::Approx(5.0f));
        CHECK(w.scale == orosmo::core::Vec3{2.0f});
        code.scale = orosmo::core::Vec3{1.0f};
        CHECK(as::entryWorldTransform(g, g.entries[0], code).position.x == doctest::Approx(1.0f));
    }

    TEST_CASE("API-19 a rotated group turns the positions of its objects")
    {
        const auto read =
            mapReader({{"g.group.json", R"({"version":1,"rotation":[0,90,0],"objects":[{"ref":"a.object.json","position":[1,0,0]}]})"},
                       {"a.object.json", kMinimal}});
        const auto g = tests::valueOf(as::resolveGroup("g.group.json", read));
        const auto w = as::entryWorldTransform(g, g.entries[0]);
        CHECK(w.position.x == doctest::Approx(0.0f).epsilon(1e-5));
        CHECK(w.position.z == doctest::Approx(-1.0f).epsilon(1e-5)); // +90 degrés autour de Y : +X devient -Z
    }

    TEST_CASE("API-19 nested groups : inner defaults come first, placements compose, order is files then groups")
    {
        const auto read = mapReader({
            {"outer.group.json", R"({"version":1,"defaults":{"shadow":{"maxDistance":40,"mode":"dedicated"}},
                "objects":["a.object.json"],"groups":[{"ref":"inner.group.json","position":[10,0,0]}]})"},
            {"inner.group.json",
             R"({"version":1,"position":[0,5,0],"defaults":{"shadow":{"maxDistance":25}},"objects":[{"ref":"b.object.json","position":[1,0,0]}]})"},
            {"a.object.json", kMinimal},
            {"b.object.json", R"({"version":1,"shape":"cube"})"},
        });
        const auto g = tests::valueOf(as::resolveGroup("outer.group.json", read));
        REQUIRE(g.entries.size() == 2);
        CHECK(g.entries[0].path == "a.object.json");
        CHECK(*g.entries[0].object.maxDistance == 40.0f);
        CHECK(g.entries[1].path == "b.object.json");
        CHECK(*g.entries[1].object.maxDistance == 25.0f);               // le groupe le plus proche l'emporte
        CHECK(*g.entries[1].object.mode == as::ShadowMode::kDedicated); // le groupe extérieur complète
        CHECK(g.entries[1].local.position == orosmo::core::Vec3{11.0f, 5.0f, 0.0f});
    }

    TEST_CASE("API-19 a group cycle is refused, with the chain in the message")
    {
        const auto read = mapReader({{"a.group.json", R"({"version":1,"groups":["b.group.json"]})"},
                                     {"b.group.json", R"({"version":1,"groups":["a.group.json"]})"}});
        auto r = as::resolveGroup("a.group.json", read);
        REQUIRE_FALSE(r.has_value());
        CHECK((r.error().code == ErrorCode::kInvalidArgument));
        CHECK(has(r.error().message, "a.group.json -> b.group.json -> a.group.json"));
        const auto self = mapReader({{"s.group.json", R"({"version":1,"groups":["s.group.json"]})"}});
        CHECK((tests::errorOf(as::resolveGroup("s.group.json", self)) == ErrorCode::kInvalidArgument));
    }

    TEST_CASE("API-19 the same group included twice is not a cycle, and the depth is limited")
    {
        const auto twice =
            mapReader({{"t.group.json", R"({"version":1,"groups":["l.group.json",{"ref":"l.group.json","position":[3,0,0]}]})"},
                       {"l.group.json", R"({"version":1,"objects":["a.object.json"]})"},
                       {"a.object.json", kMinimal}});
        const auto g = tests::valueOf(as::resolveGroup("t.group.json", twice));
        REQUIRE(g.entries.size() == 2);
        CHECK(g.entries[1].local.position.x == 3.0f);
        std::map<std::string, std::string> deep;
        for (int i = 0; i < 12; ++i)
            deep["g" + std::to_string(i) + ".group.json"] = R"({"version":1,"groups":["g)" + std::to_string(i + 1) + R"(.group.json"]})";
        deep["g12.group.json"] = R"({"version":1})";
        auto r = as::resolveGroup("g0.group.json", mapReader(deep));
        REQUIRE_FALSE(r.has_value());
        CHECK((r.error().code == ErrorCode::kInvalidArgument));
        CHECK(has(r.error().message, "nested more than"));
    }

    TEST_CASE("API-19 a missing file or a bad object names the file at fault")
    {
        const auto read = mapReader({{"g.group.json", R"({"version":1,"objects":["ghost.object.json","bad.object.json"]})"},
                                     {"bad.object.json", R"({"version":1,"mesh":5})"}});
        auto r = as::resolveGroup("g.group.json", read);
        REQUIRE_FALSE(r.has_value());
        CHECK((r.error().code == ErrorCode::kNotFound));
        const auto read2 = mapReader(
            {{"g.group.json", R"({"version":1,"objects":["bad.object.json"]})"}, {"bad.object.json", R"({"version":1,"mesh":5})"}});
        auto r2 = as::resolveGroup("g.group.json", read2);
        REQUIRE_FALSE(r2.has_value());
        CHECK(has(r2.error().message, "bad.object.json: mesh: expected a non-empty string"));
    }

    TEST_CASE("API-24 shadow.receive is optional : absent it is undefined (receives), a group's value is inherited, the object's wins")
    {
        const auto old = tests::valueOf(as::parseObject(kMinimal, "old.object.json")); // a file written before API-24
        CHECK_FALSE(old.shadow.receive.has_value());
        CHECK_FALSE(tests::valueOf(as::resolveObject(old)).receive.has_value());
        const auto off =
            tests::valueOf(as::parseObject(R"({"version":1,"shape":"plane","shadow":{"receive":false}})", "floor.object.json"));
        CHECK(*off.shadow.receive == false);
        CHECK(*tests::valueOf(as::resolveObject(off)).receive == false);
        auto wrong = as::parseObject(R"({"version":1,"shape":"plane","shadow":{"receive":"no"}})", "floor.object.json");
        REQUIRE_FALSE(wrong.has_value());
        CHECK((wrong.error().code == ErrorCode::kParse));
        CHECK(has(wrong.error().message, "shadow.receive"));
        // Group defaults : inherited when the object says nothing, replaced when it does.
        as::ObjectDesc defaults;
        defaults.shadow.receive = false;
        const as::ObjectDesc *chain[] = {&defaults};
        CHECK(*tests::valueOf(as::resolveObject(old, chain)).receive == false);
        const auto on = tests::valueOf(as::parseObject(R"({"version":1,"mesh":"a.glb","shadow":{"receive":true}})", "a.object.json"));
        CHECK(*tests::valueOf(as::resolveObject(on, chain)).receive == true);
        CHECK(*as::mergeObjectDesc(on, defaults).shadow.receive == true);
    }

    TEST_CASE("API-41 defaultAnimation, defaultAnimationFade and animationEndPose : optional, checked, resolved")
    {
        const auto old = tests::valueOf(as::parseObject(kMinimal, "old.object.json")); // a file written before API-41
        CHECK_FALSE(old.defaultAnimation.has_value());
        CHECK_FALSE(old.endPose.has_value());
        const auto none = tests::valueOf(as::resolveObject(old));
        CHECK(none.defaultAnimation.empty());
        CHECK(none.defaultAnimationFade == 0.0f);
        CHECK_FALSE(none.endPose.has_value());
        const auto hero = tests::valueOf(as::parseObject(
            R"({"version":1,"mesh":"hero.glb","defaultAnimation":"respire","defaultAnimationFade":0.3,"animationEndPose":"rest"})",
            "hero.object.json"));
        const auto r = tests::valueOf(as::resolveObject(hero));
        CHECK(r.defaultAnimation == "respire");
        CHECK(r.defaultAnimationFade == doctest::Approx(0.3f));
        CHECK(*r.endPose == as::EndPose::kRest);
        CHECK(*tests::valueOf(as::parseObject(R"({"version":1,"mesh":"a.glb","animationEndPose":"hold"})", "a.object.json")).endPose ==
              as::EndPose::kHold);
        for (const char *wrong :
             {R"({"version":1,"mesh":"a.glb","animationEndPose":"keep"})", R"({"version":1,"mesh":"a.glb","defaultAnimationFade":-1})",
              R"({"version":1,"mesh":"a.glb","defaultAnimation":""})", R"({"version":1,"mesh":"a.glb","defaultAnimation":3})"})
        {
            CAPTURE(wrong);
            auto bad = as::parseObject(wrong, "a.object.json");
            REQUIRE_FALSE(bad.has_value());
            CHECK((bad.error().code == ErrorCode::kParse));
        }
    }

    TEST_CASE("API-40 material.glow : colour and strength, each a leaf merged on its own ; absent : no glow of its own")
    {
        const auto plain = tests::valueOf(as::resolveObject(tests::valueOf(as::parseObject(kMinimal, "o.object.json"))));
        CHECK_FALSE(plain.glow.has_value());
        const auto d = tests::valueOf(
            as::parseObject(R"({"version":1,"shape":"cube","material":{"glow":{"color":[1,0.5,0],"strength":4}}})", "o.object.json"));
        CHECK(*d.material.glow.color == orosmo::core::Vec3{1.0f, 0.5f, 0.0f});
        CHECK(*d.material.glow.strength == doctest::Approx(4.0));
        CHECK(*tests::valueOf(as::resolveObject(d)).glow == orosmo::core::Vec4{1.0f, 0.5f, 0.0f, 4.0f});
        // Only a strength : white ; only a colour : strength 1.
        const auto strength =
            tests::valueOf(as::parseObject(R"({"version":1,"shape":"cube","material":{"glow":{"strength":2}}})", "o.object.json"));
        CHECK(*tests::valueOf(as::resolveObject(strength)).glow == orosmo::core::Vec4{1.0f, 1.0f, 1.0f, 2.0f});
        const auto color =
            tests::valueOf(as::parseObject(R"({"version":1,"shape":"cube","material":{"glow":{"color":[0,1,0]}}})", "o.object.json"));
        CHECK(*tests::valueOf(as::resolveObject(color)).glow == orosmo::core::Vec4{0.0f, 1.0f, 0.0f, 1.0f});
        // The object's colour, the group's strength.
        const auto m = as::mergeObjectDesc(color, strength);
        CHECK(*tests::valueOf(as::resolveObject(m)).glow == orosmo::core::Vec4{0.0f, 1.0f, 0.0f, 2.0f});
        // Errors name the field ; an unknown key is a warning.
        auto bad = [](const char *text) { return errorMessage(as::parseObject(text, "o.object.json")); };
        CHECK(has(bad(R"({"version":1,"shape":"cube","material":{"glow":{"strength":-1}}})"), "material.glow.strength: must be at least"));
        CHECK(has(bad(R"({"version":1,"shape":"cube","material":{"glow":{"color":[1,-1,0]}}})"),
                  "material.glow.color[1]: value out of range"));
        CHECK(has(bad(R"({"version":1,"shape":"cube","material":{"glow":3}})"), "material.glow: expected an object"));
        std::vector<std::string> warnings;
        (void)tests::valueOf(
            as::parseObject(R"({"version":1,"shape":"cube","material":{"glow":{"colour":[1,1,1]}}})", "o.object.json", &warnings));
        CHECK(warnings.size() == 1);
    }
}
