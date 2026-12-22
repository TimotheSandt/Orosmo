// M10 bis L3 (REN-12a) : extensions de matériau glTF (clearcoat, sheen, transmission, volume, ior) en données, sans GPU : import,
// export `.glb` et `.gltf` champ par champ, défauts de Khronos, extension requise inconnue refusée ; clés `*.object.json`
// (`material.clearcoat` ... `material.parallax`, `material.glow.emissiveLighting`, A133) ; `.asset` (META version 2) et lecture
// d'une META de version 1. Rien n'est rendu (M10 bis L8 et L9).
#include <doctest/doctest.h>

#include "support/result_support.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/assets/model.hpp>
#include <orosmo/assets/object_asset.hpp>
#include <orosmo/assets/object_desc.hpp>
#include <orosmo/core/container.hpp>
#include <orosmo/core/serialization.hpp>
#include <orosmo/renderer/image.hpp>

#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using orosmo::core::ErrorCode;
using orosmo::core::Vec3;

namespace
{

void writeText(const fs::path &path, const std::string &text)
{
    std::ofstream out(path, std::ios::binary);
    out << text;
}

std::string readText(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writePng(const fs::path &path)
{
    orosmo::renderer::Image image;
    image.width = 2;
    image.height = 2;
    image.rgba = {10, 20, 30, 255, 40, 50, 60, 255, 70, 80, 90, 255, 100, 110, 120, 255};
    REQUIRE(orosmo::renderer::savePng(image, path).has_value());
}

as::MeshPrimitive quad(int material)
{
    as::MeshPrimitive p;
    p.positions = {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {1, 0, 1}};
    p.normals.assign(4, Vec3(0, 1, 0));
    p.uv0 = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    p.uv1 = p.uv0;
    p.indices = {0, 2, 1, 1, 2, 3};
    p.material = material;
    p.boundsMin = {0, 0, 0};
    p.boundsMax = {1, 0, 1};
    return p;
}

// Deux matériaux : le premier a toutes les extensions (cartes sur TEXCOORD_1 pour certaines), le second aucune.
as::Model extendedModel(const fs::path &dir)
{
    as::Model m;
    writePng(dir / "a.png");
    writePng(dir / "b.png");
    for (const char *name : {"a.png", "b.png"})
    {
        as::ImageData img;
        img.path = dir / name;
        m.images.push_back(img);
    }
    m.samplers.push_back({});
    m.textures = {{0, 0}, {1, -1}};

    as::MaterialData full;
    full.name = "lacquer";
    full.clearcoat = as::ClearcoatData{0.9f, {0, 0, 1.0f}, 0.15f, {1, 1, 1.0f}, {1, 0, 0.6f}};
    full.sheen = as::SheenData{Vec3(0.3f, 0.2f, 0.1f), {0, 1, 1.0f}, 0.45f, {1, 0, 1.0f}};
    full.transmission = as::TransmissionData{0.8f, {1, 0, 1.0f}};
    full.volume = as::VolumeData{0.25f, {0, 1, 1.0f}, 0.4f, Vec3(0.9f, 0.6f, 0.3f)};
    full.ior = 1.33f;
    as::MaterialData plain;
    plain.name = "plain";
    plain.volume = as::VolumeData{}; // présente avec ses défauts : distance infinie (0), couleur blanche
    m.materials = {full, plain};

    m.meshes.push_back({"quads", {quad(0), quad(1)}});
    as::NodeData node;
    node.name = "n";
    node.mesh = 0;
    m.nodes.push_back(node);
    m.scenes.push_back({"s", {0}});
    m.defaultScene = 0;
    return m;
}

void checkRef(const as::TextureRef &a, const as::TextureRef &b)
{
    CHECK(a.texture == b.texture);
    CHECK(a.texCoord == b.texCoord);
    CHECK(a.scale == doctest::Approx(b.scale));
}

void checkVec(const Vec3 &a, const Vec3 &b)
{
    for (int i = 0; i < 3; ++i)
        CHECK(a[i] == doctest::Approx(b[i]));
}

// Champ par champ (les flottants passent par le texte JSON de cgltf : approchés).
void checkMaterial(const as::MaterialData &a, const as::MaterialData &b)
{
    INFO("material ", a.name);
    REQUIRE(a.clearcoat.has_value() == b.clearcoat.has_value());
    if (a.clearcoat)
    {
        CHECK(a.clearcoat->factor == doctest::Approx(b.clearcoat->factor));
        CHECK(a.clearcoat->roughnessFactor == doctest::Approx(b.clearcoat->roughnessFactor));
        checkRef(a.clearcoat->texture, b.clearcoat->texture);
        checkRef(a.clearcoat->roughnessTexture, b.clearcoat->roughnessTexture);
        checkRef(a.clearcoat->normalTexture, b.clearcoat->normalTexture);
    }
    REQUIRE(a.sheen.has_value() == b.sheen.has_value());
    if (a.sheen)
    {
        checkVec(a.sheen->colorFactor, b.sheen->colorFactor);
        CHECK(a.sheen->roughnessFactor == doctest::Approx(b.sheen->roughnessFactor));
        checkRef(a.sheen->colorTexture, b.sheen->colorTexture);
        checkRef(a.sheen->roughnessTexture, b.sheen->roughnessTexture);
    }
    REQUIRE(a.transmission.has_value() == b.transmission.has_value());
    if (a.transmission)
    {
        CHECK(a.transmission->factor == doctest::Approx(b.transmission->factor));
        checkRef(a.transmission->texture, b.transmission->texture);
    }
    REQUIRE(a.volume.has_value() == b.volume.has_value());
    if (a.volume)
    {
        CHECK(a.volume->thicknessFactor == doctest::Approx(b.volume->thicknessFactor));
        checkRef(a.volume->thicknessTexture, b.volume->thicknessTexture);
        CHECK(a.volume->attenuationDistance == doctest::Approx(b.volume->attenuationDistance));
        checkVec(a.volume->attenuationColor, b.volume->attenuationColor);
    }
    CHECK(a.ior == doctest::Approx(b.ior));
}

orosmo::core::Json jsonOf(const fs::path &gltf) { return orosmo::core::Json::parse(readText(gltf)); }

bool hasString(const orosmo::core::Json &array, const char *s)
{
    for (const auto &e : array)
        if (e == s)
            return true;
    return false;
}

as::CompileOptions fast()
{
    as::CompileOptions o;
    o.texture.uastcLevel = 0;
    o.texture.zstd = false;
    return o;
}

as::ResolvedObject resolved(const std::string &json)
{
    return tests::valueOf(as::resolveObject(tests::valueOf(as::parseObject(json, "o.object.json"))));
}

std::string errorOfObject(const std::string &json)
{
    auto d = as::parseObject(json, "o.object.json");
    if (!d)
        return d.error().message;
    auto r = as::resolveObject(*d, {}, "o.object.json");
    return r ? std::string() : r.error().message;
}

bool has(const std::string &text, const char *needle) { return text.find(needle) != std::string::npos; }

} // namespace

TEST_SUITE("assets/material_ext")
{
    TEST_CASE("M10bis-L3 clearcoat, sheen, transmission, volume and ior round-trip field by field through .glb and .gltf")
    {
        tests::TempDir dir("engine_material_ext");
        const as::Model model = extendedModel(dir.path);
        REQUIRE(model.validate().has_value());
        for (const char *file : {"ext.glb", "ext.gltf"})
        {
            INFO(file);
            REQUIRE(as::saveGltf(model, dir.path / file).has_value());
            auto back = as::loadGltf(dir.path / file);
            REQUIRE_MESSAGE(back.has_value(), (back ? "" : back.error().message));
            REQUIRE(back->materials.size() == 2);
            checkMaterial(model.materials[0], back->materials[0]);
            checkMaterial(model.materials[1], back->materials[1]);
            CHECK_FALSE(back->materials[1].clearcoat.has_value());
            CHECK(back->materials[1].volume->attenuationDistance == 0.0f); // infinie
            CHECK(back->materials[1].ior == as::kDefaultIor);
            // Ré-export du relu : même contenu.
            const fs::path again = dir.path / (std::string("again_") + file);
            REQUIRE(as::saveGltf(*back, again).has_value());
            auto twice = as::loadGltf(again);
            REQUIRE(twice.has_value());
            checkMaterial(model.materials[0], twice->materials[0]);
            checkMaterial(model.materials[1], twice->materials[1]);
        }
        // Le JSON écrit : extensions déclarées dans extensionsUsed, aucune requise ; ior absent quand il vaut 1,5 ;
        // distance d'atténuation infinie omise.
        const auto j = jsonOf(dir.path / "ext.gltf");
        for (const char *ext :
             {"KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_transmission", "KHR_materials_volume", "KHR_materials_ior"})
            CHECK_MESSAGE(hasString(j.at("extensionsUsed"), ext), ext);
        CHECK_FALSE(j.contains("extensionsRequired"));
        const auto &plainExt = j.at("materials").at(1).at("extensions");
        CHECK_FALSE(plainExt.contains("KHR_materials_ior"));
        CHECK_FALSE(plainExt.at("KHR_materials_volume").contains("attenuationDistance"));
        CHECK(
            j.at("materials").at(0).at("extensions").at("KHR_materials_clearcoat").at("clearcoatNormalTexture").at("scale").get<float>() ==
            doctest::Approx(0.6f));
    }

    TEST_CASE("M10bis-L3 empty extension objects give the Khronos defaults, and a material without them has none")
    {
        tests::TempDir dir("engine_material_ext");
        writeText(dir.path / "defaults.gltf", R"({"asset":{"version":"2.0"},
 "extensionsUsed":["KHR_materials_clearcoat","KHR_materials_sheen","KHR_materials_transmission","KHR_materials_volume","KHR_materials_ior"],
 "materials":[{"extensions":{"KHR_materials_clearcoat":{},"KHR_materials_sheen":{},"KHR_materials_transmission":{},
                             "KHR_materials_volume":{},"KHR_materials_ior":{}}},
              {"name":"bare"}]})");
        auto m = as::loadGltf(dir.path / "defaults.gltf");
        REQUIRE_MESSAGE(m.has_value(), (m ? "" : m.error().message));
        REQUIRE(m->materials.size() == 2);
        const as::MaterialData &d = m->materials[0];
        REQUIRE(d.clearcoat.has_value());
        CHECK(d.clearcoat->factor == 0.0f);
        CHECK(d.clearcoat->roughnessFactor == 0.0f);
        CHECK_FALSE(d.clearcoat->texture.valid());
        CHECK(d.clearcoat->normalTexture.scale == 1.0f);
        REQUIRE(d.sheen.has_value());
        CHECK(d.sheen->colorFactor == Vec3(0.0f));
        CHECK(d.sheen->roughnessFactor == 0.0f);
        REQUIRE(d.transmission.has_value());
        CHECK(d.transmission->factor == 0.0f);
        REQUIRE(d.volume.has_value());
        CHECK(d.volume->thicknessFactor == 0.0f);
        CHECK(d.volume->attenuationDistance == 0.0f); // +inf de Khronos
        CHECK(d.volume->attenuationColor == Vec3(1.0f));
        CHECK(d.ior == 1.5f);
        const as::MaterialData &bare = m->materials[1];
        CHECK_FALSE(bare.clearcoat.has_value());
        CHECK_FALSE(bare.sheen.has_value());
        CHECK_FALSE(bare.transmission.has_value());
        CHECK_FALSE(bare.volume.has_value());
        CHECK_FALSE(bare.parallax.has_value());
        CHECK(bare.ior == as::kDefaultIor);
        // Défauts du type C++ : ceux de Khronos.
        CHECK(as::ClearcoatData{} == as::ClearcoatData{0.0f, {}, 0.0f, {}, {}});
        CHECK(as::VolumeData{}.attenuationColor == Vec3(1.0f));
        CHECK(as::MaterialData{}.ior == 1.5f);
    }

    TEST_CASE("M10bis-L3 a hand-written material modelled on the Khronos samples (car paint, attenuated glass, velvet)")
    {
        tests::TempDir dir("engine_material_ext");
        // Valeurs des exemples de Khronos (ClearCoatCarPaint, DragonAttenuation, SheenChair), écrites à la main : pas de fichier copié.
        // Les extensions sont aussi déclarées requises : elles sont acceptées.
        writeText(dir.path / "samples.gltf", R"({"asset":{"version":"2.0"},
 "extensionsUsed":["KHR_materials_clearcoat","KHR_materials_transmission","KHR_materials_volume","KHR_materials_ior","KHR_materials_sheen"],
 "extensionsRequired":["KHR_materials_clearcoat","KHR_materials_transmission","KHR_materials_volume","KHR_materials_ior","KHR_materials_sheen"],
 "images":[{"uri":"thickness.png"},{"uri":"flakes.png"}],
 "textures":[{"source":0},{"source":1}],
 "materials":[
  {"name":"carpaint","pbrMetallicRoughness":{"baseColorFactor":[0.1,0.2,0.6,1],"metallicFactor":0.6,"roughnessFactor":0.4},
   "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1.0,"clearcoatRoughnessFactor":0.03,
                                            "clearcoatNormalTexture":{"index":1,"texCoord":1,"scale":0.5}}}},
  {"name":"glass","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0},
   "extensions":{"KHR_materials_transmission":{"transmissionFactor":1.0},
                 "KHR_materials_volume":{"thicknessFactor":2.27,"thicknessTexture":{"index":0},
                                         "attenuationDistance":0.155,"attenuationColor":[0.92,0.7,0.24]},
                 "KHR_materials_ior":{"ior":1.5}}},
  {"name":"velvet","extensions":{"KHR_materials_sheen":{"sheenColorFactor":[0.8,0.1,0.1],"sheenRoughnessFactor":0.3,
                                                         "sheenColorTexture":{"index":1},"sheenRoughnessTexture":{"index":1}}}}]})");
        auto m = as::loadGltf(dir.path / "samples.gltf");
        REQUIRE_MESSAGE(m.has_value(), (m ? "" : m.error().message));
        REQUIRE(m->materials.size() == 3);
        const auto &paint = m->materials[0];
        REQUIRE(paint.clearcoat.has_value());
        CHECK(paint.clearcoat->factor == doctest::Approx(1.0f));
        CHECK(paint.clearcoat->roughnessFactor == doctest::Approx(0.03f));
        CHECK(paint.clearcoat->normalTexture.texture == 1);
        CHECK(paint.clearcoat->normalTexture.texCoord == 1);
        CHECK(paint.clearcoat->normalTexture.scale == doctest::Approx(0.5f));
        const auto &glass = m->materials[1];
        REQUIRE(glass.transmission.has_value());
        CHECK(glass.transmission->factor == doctest::Approx(1.0f));
        REQUIRE(glass.volume.has_value());
        CHECK(glass.volume->thicknessFactor == doctest::Approx(2.27f));
        CHECK(glass.volume->thicknessTexture.texture == 0);
        CHECK(glass.volume->attenuationDistance == doctest::Approx(0.155f));
        checkVec(glass.volume->attenuationColor, Vec3(0.92f, 0.7f, 0.24f));
        CHECK(glass.ior == doctest::Approx(1.5f));
        const auto &velvet = m->materials[2];
        REQUIRE(velvet.sheen.has_value());
        checkVec(velvet.sheen->colorFactor, Vec3(0.8f, 0.1f, 0.1f));
        CHECK(velvet.sheen->roughnessFactor == doctest::Approx(0.3f));
        CHECK(velvet.sheen->colorTexture.texture == 1);
        CHECK(velvet.sheen->roughnessTexture.texture == 1);
    }

    TEST_CASE("M10bis-L3 an unknown required extension is still refused, a known one used but not required is read")
    {
        tests::TempDir dir("engine_material_ext");
        writeText(dir.path / "iri.gltf", R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_iridescence"],
"extensionsRequired":["KHR_materials_iridescence"],"materials":[{"extensions":{"KHR_materials_iridescence":{}}}]})");
        auto iri = as::loadGltf(dir.path / "iri.gltf");
        REQUIRE_FALSE(iri.has_value());
        CHECK((iri.error().code == ErrorCode::kUnsupported));
        CHECK(has(iri.error().message, "KHR_materials_iridescence"));
        // Requise avec une extension comprise : seule l'inconnue est nommée.
        writeText(dir.path / "mixed.gltf", R"({"asset":{"version":"2.0"},
"extensionsRequired":["KHR_materials_clearcoat","VENDOR_materials_magic"]})");
        auto mixed = as::loadGltf(dir.path / "mixed.gltf");
        REQUIRE_FALSE(mixed.has_value());
        CHECK((mixed.error().code == ErrorCode::kUnsupported));
        CHECK(has(mixed.error().message, "VENDOR_materials_magic"));
        CHECK_FALSE(has(mixed.error().message, "KHR_materials_clearcoat"));
        // Non requise : ignorée sans erreur.
        writeText(dir.path / "used.gltf", R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_iridescence"],
"materials":[{"extensions":{"KHR_materials_iridescence":{}}}]})");
        CHECK(as::loadGltf(dir.path / "used.gltf").has_value());
    }

    TEST_CASE("M10bis-L3 parallax is never written to glTF, and validate checks every extension texture")
    {
        tests::TempDir dir("engine_material_ext");
        as::Model model = extendedModel(dir.path);
        model.materials[0].parallax = as::ParallaxData{{1, 0, 1.0f}, 0.05f, 4, 16};
        REQUIRE(model.validate().has_value());
        REQUIRE(as::saveGltf(model, dir.path / "px.gltf").has_value());
        CHECK_FALSE(has(readText(dir.path / "px.gltf"), "parallax"));
        CHECK_FALSE(has(readText(dir.path / "px.gltf"), "height"));
        auto back = tests::valueOf(as::loadGltf(dir.path / "px.gltf"));
        CHECK_FALSE(back.materials[0].parallax.has_value());

        for (int which = 0; which < 6; ++which)
        {
            as::Model bad = extendedModel(dir.path);
            as::MaterialData &mat = bad.materials[0];
            switch (which)
            {
                case 0:
                    mat.clearcoat->normalTexture.texture = 9;
                    break;
                case 1:
                    mat.sheen->roughnessTexture.texture = 9;
                    break;
                case 2:
                    mat.transmission->texture.texture = 9;
                    break;
                case 3:
                    mat.volume->thicknessTexture.texture = 9;
                    break;
                case 4:
                    mat.parallax = as::ParallaxData{{9, 0, 1.0f}};
                    break;
                default:
                    mat.clearcoat->texture.texture = 9;
                    break;
            }
            INFO("case ", which);
            CHECK((tests::errorOf(bad.validate()) == ErrorCode::kParse));
        }
    }

    TEST_CASE("M10bis-L3 object file keys: every field is read, defaults are left undefined, A133 emissiveLighting")
    {
        const auto d = tests::valueOf(as::parseObject(R"({"version":1,"mesh":"m.glb","material":{
            "glow":{"emissiveLighting":true},
            "clearcoat":{"factor":1,"roughnessFactor":0.1},
            "sheen":{"colorFactor":[0.5,0.25,0],"roughnessFactor":0.5},
            "transmission":{"factor":0.75},
            "volume":{"thicknessFactor":0.2,"attenuationDistance":2,"attenuationColor":[1,0.5,0.25]},
            "ior":1.45,
            "parallax":{"heightMap":"tex/h.png","heightScale":0.05,"parallaxMinSteps":4,"parallaxMaxSteps":64}}})",
                                                      "props/o.object.json"));
        CHECK(*d.material.glow.emissiveLighting);
        CHECK(*d.material.clearcoat.factor == 1.0f);
        CHECK(*d.material.clearcoat.roughnessFactor == doctest::Approx(0.1f));
        CHECK(*d.material.sheen.colorFactor == Vec3(0.5f, 0.25f, 0.0f));
        CHECK(*d.material.transmission.factor == 0.75f);
        CHECK(*d.material.volume.attenuationDistance == 2.0f);
        CHECK(*d.material.ior == doctest::Approx(1.45f));
        CHECK(*d.material.parallax.heightMap == "props/tex/h.png"); // relatif au fichier
        CHECK(*d.material.parallax.minSteps == 4);
        const auto r = tests::valueOf(as::resolveObject(d));
        CHECK(r.emissiveLighting);
        CHECK_FALSE(r.glow.has_value()); // emissiveLighting seul ne donne pas de lueur à soi
        CHECK(r.heightMap == "props/tex/h.png");
        REQUIRE(r.materialExtras.parallax.has_value());
        CHECK(*r.materialExtras.parallax == as::ParallaxSettings{0.05f, 4, 64});
        CHECK(*r.materialExtras.volume.attenuationColor == Vec3(1.0f, 0.5f, 0.25f));

        const auto plain = resolved(R"({"version":1,"shape":"cube"})");
        CHECK(plain.materialExtras.empty());
        CHECK_FALSE(plain.emissiveLighting);
        CHECK(plain.heightMap.empty());
        // Une seule borne donnée : l'autre défaut s'y range.
        CHECK(*resolved(R"({"version":1,"shape":"cube","material":{"parallax":{"heightMap":"h.png"}}})").materialExtras.parallax ==
              as::ParallaxSettings{});
        CHECK(*resolved(R"({"version":1,"shape":"cube","material":{"parallax":{"heightMap":"h.png","parallaxMaxSteps":4}}})")
                   .materialExtras.parallax == as::ParallaxSettings{0.02f, 4, 4});
        CHECK(*resolved(R"({"version":1,"shape":"cube","material":{"parallax":{"heightMap":"h.png","parallaxMinSteps":40}}})")
                   .materialExtras.parallax == as::ParallaxSettings{0.02f, 40, 40});
    }

    TEST_CASE("M10bis-L3 object file keys: clear errors with the field path, unknown keys are warnings")
    {
        const auto err = [](const char *material)
        { return errorOfObject(std::string(R"({"version":1,"shape":"cube","material":)") + material + "}"); };
        CHECK(has(err(R"({"clearcoat":{"factor":1.5}})"), "material.clearcoat.factor: must be at most 1"));
        CHECK(has(err(R"({"clearcoat":{"roughnessFactor":-0.1}})"), "material.clearcoat.roughnessFactor: must be at least"));
        CHECK(has(err(R"({"clearcoat":2})"), "material.clearcoat: expected an object"));
        CHECK(has(err(R"({"sheen":{"colorFactor":[0,2,0]}})"), "material.sheen.colorFactor[1]: value out of range"));
        CHECK(has(err(R"({"sheen":{"colorFactor":[0,0]}})"), "material.sheen.colorFactor: expected an array of 3 numbers"));
        CHECK(has(err(R"({"transmission":{"factor":"all"}})"), "material.transmission.factor: expected a number"));
        CHECK(has(err(R"({"volume":{"attenuationDistance":0}})"), "material.volume.attenuationDistance: must be greater than"));
        CHECK(has(err(R"({"volume":{"thicknessFactor":-1}})"), "material.volume.thicknessFactor: must be at least"));
        CHECK(has(err(R"({"volume":{"attenuationColor":[1,1,-1]}})"), "material.volume.attenuationColor[2]: value out of range"));
        CHECK(has(err(R"({"ior":0.9})"), "material.ior: must be at least 1"));
        CHECK(has(err(R"({"ior":null})"), "material.ior: null is not allowed"));
        CHECK(has(err(R"({"glow":{"emissiveLighting":1}})"), "material.glow.emissiveLighting: expected true or false"));
        CHECK(has(err(R"({"parallax":{"heightMap":"h.png","parallaxMinSteps":2.5}})"),
                  "material.parallax.parallaxMinSteps: expected an integer"));
        CHECK(has(err(R"({"parallax":{"heightMap":"h.png","parallaxMaxSteps":1000}})"),
                  "material.parallax.parallaxMaxSteps: must be between 1 and 256"));
        CHECK(has(err(R"({"parallax":{"heightMap":"h.png","parallaxMinSteps":20,"parallaxMaxSteps":10}})"),
                  "material.parallax.parallaxMinSteps: must not exceed parallaxMaxSteps"));
        CHECK(has(err(R"({"parallax":{"heightMap":"../../h.png"}})"), "material.parallax.heightMap"));
        CHECK(has(err(R"({"parallax":{"heightScale":0.1}})"), "material.parallax needs a heightMap"));
        CHECK(has(err(R"({"parallax":{"heightScale":-0.1,"heightMap":"h.png"}})"), "material.parallax.heightScale: must be at least"));

        std::vector<std::string> warnings;
        (void)tests::valueOf(as::parseObject(
            R"({"version":1,"shape":"cube","material":{"clearcoat":{"clearcoatFactor":1},"sheen":{"tint":[1,1,1]},"parallax":{"heightMap":"h.png","depth":1}}})",
            "o.object.json", &warnings));
        CHECK(warnings.size() == 3);
        CHECK(has(warnings[0], "material.clearcoat.clearcoatFactor: unknown field"));
    }

    TEST_CASE("M10bis-L3 object file keys merge leaf by leaf with a group's defaults, and min > max steps across files is refused")
    {
        const auto object = tests::valueOf(as::parseObject(
            R"({"version":1,"shape":"cube","material":{"clearcoat":{"factor":1},"parallax":{"parallaxMinSteps":16}}})", "o.object.json"));
        const auto group = tests::valueOf(as::parseObject(
            R"({"version":1,"shape":"sphere","material":{"clearcoat":{"factor":0.2,"roughnessFactor":0.4},"ior":1.2,
               "glow":{"emissiveLighting":true},"parallax":{"heightMap":"h.png","parallaxMaxSteps":12}}})",
            "g.object.json"));
        const auto m = as::mergeObjectDesc(object, group);
        CHECK(*m.material.clearcoat.factor == 1.0f);                           // l'objet l'emporte
        CHECK(*m.material.clearcoat.roughnessFactor == doctest::Approx(0.4f)); // le groupe remplit
        CHECK(*m.material.ior == doctest::Approx(1.2f));
        CHECK(*m.material.glow.emissiveLighting);
        CHECK(*m.material.parallax.heightMap == "h.png");
        const as::ObjectDesc *defaults[] = {&group};
        auto r = as::resolveObject(object, defaults, "o.object.json");
        REQUIRE_FALSE(r.has_value());
        CHECK((r.error().code == ErrorCode::kInvalidArgument));
        CHECK(has(r.error().message, "parallaxMinSteps (16) exceeds parallaxMaxSteps (12)"));
        // Des réglages de matériau différents ne sont pas la même géométrie (variante compilée pour le groupe).
        const auto a = resolved(R"({"version":1,"shape":"cube"})");
        const auto b = resolved(R"({"version":1,"shape":"cube","material":{"ior":1.3}})");
        const auto c = resolved(R"({"version":1,"shape":"cube","material":{"glow":{"emissiveLighting":true}}})");
        CHECK_FALSE(as::sameGeometry(a, b));
        CHECK_FALSE(as::sameGeometry(a, c));
        CHECK(as::sameGeometry(a, a));
    }

    TEST_CASE("M10bis-L3 .asset: glTF extensions and object settings survive compilation, development loading agrees")
    {
        tests::TempDir dir("engine_material_ext");
        const as::Model model = extendedModel(dir.path);
        REQUIRE(as::saveGltf(model, dir.path / "ext.glb").has_value());
        writePng(dir.path / "h.png");
        // L'objet change le clearcoat (facteur seul : la rugosité et les cartes du glTF restent), ajoute la transmission au second
        // matériau, et la parallaxe aux deux ; A133.
        const auto r = resolved(R"({"version":1,"mesh":"ext.glb","material":{"clearcoat":{"factor":0.5},"transmission":{"factor":0.3},
            "ior":1.4,"glow":{"emissiveLighting":true},"parallax":{"heightMap":"h.png","heightScale":0.03}}})");
        const auto bytes = tests::valueOf(as::compileObject(r, dir.path, fast()));
        const auto compiled = tests::valueOf(as::loadObject(bytes, "ext.asset"));
        const auto source = tests::valueOf(as::loadObjectSource(r, dir.path));
        CHECK(compiled.emissiveLighting);
        CHECK(source.emissiveLighting);
        for (const as::LoadedObject *o : {&compiled, &source})
        {
            const std::string kind = o == &compiled ? "compiled" : "source";
            INFO(kind);
            REQUIRE(o->model);
            const auto &mats = o->model->materials;
            REQUIRE(mats.size() == 2);
            REQUIRE(mats[0].clearcoat.has_value());
            CHECK(mats[0].clearcoat->factor == doctest::Approx(0.5f));
            CHECK(mats[0].clearcoat->roughnessFactor == doctest::Approx(0.15f));
            CHECK(mats[0].clearcoat->normalTexture.valid());
            CHECK(mats[0].clearcoat->normalTexture.scale == doctest::Approx(0.6f));
            CHECK(mats[0].clearcoat->normalTexture.texCoord == 0);
            REQUIRE(mats[0].sheen.has_value());
            checkVec(mats[0].sheen->colorFactor, Vec3(0.3f, 0.2f, 0.1f));
            CHECK(mats[0].sheen->colorTexture.texCoord == 1);
            CHECK(mats[0].volume->attenuationDistance == doctest::Approx(0.4f));
            CHECK(mats[0].volume->thicknessTexture.valid());
            REQUIRE(mats[1].clearcoat.has_value()); // ajoutée par l'objet, défauts de Khronos pour le reste
            CHECK(mats[1].clearcoat->factor == doctest::Approx(0.5f));
            CHECK(mats[1].clearcoat->roughnessFactor == 0.0f);
            CHECK_FALSE(mats[1].clearcoat->texture.valid());
            REQUIRE(mats[1].transmission.has_value());
            CHECK(mats[1].transmission->factor == doctest::Approx(0.3f));
            CHECK_FALSE(mats[1].transmission->texture.valid());
            for (const auto &mat : mats)
            {
                CHECK(mat.ior == doctest::Approx(1.4f));
                REQUIRE(mat.parallax.has_value());
                CHECK(mat.parallax->heightScale == doctest::Approx(0.03f));
                CHECK(mat.parallax->minSteps == 8);
                CHECK(mat.parallax->maxSteps == 32);
                CHECK(mat.parallax->heightMap.valid());
            }
            CHECK(o->model->validate().has_value());
        }
        // Déterminisme : mêmes sources, mêmes octets.
        CHECK(tests::valueOf(as::compileObject(r, dir.path, fast())) == bytes);
    }

    TEST_CASE("M10bis-L8 .asset: a sheen color and roughness in the same texture stay one texture (one binding when drawn)")
    {
        tests::TempDir dir("engine_material_ext");
        as::Model model = extendedModel(dir.path);
        model.materials[0].sheen->colorTexture = {0, 0, 1.0f};
        model.materials[0].sheen->roughnessTexture = {0, 0, 1.0f};                              // même texture, même jeu d'UV : partagée
        model.materials[1].sheen = as::SheenData{Vec3(0.5f), {0, 0, 1.0f}, 0.3f, {0, 1, 1.0f}}; // autre jeu d'UV : distincte
        REQUIRE(as::saveGltf(model, dir.path / "velvet.glb").has_value());
        const auto r = resolved(R"({"version":1,"mesh":"velvet.glb"})");
        const auto compiled = tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(r, dir.path, fast())), "velvet.asset"));
        const auto source = tests::valueOf(as::loadObjectSource(r, dir.path));
        for (const as::LoadedObject *o : {&compiled, &source})
        {
            INFO((o == &compiled ? "compiled" : "source"));
            REQUIRE(o->model);
            const auto &mats = o->model->materials;
            REQUIRE(mats.size() == 2);
            REQUIRE(mats[0].sheen.has_value());
            CHECK(mats[0].sheen->roughnessTexture.texture == mats[0].sheen->colorTexture.texture);
            CHECK(mats[0].sheen->roughnessTexture.texCoord == mats[0].sheen->colorTexture.texCoord);
            REQUIRE(mats[1].sheen.has_value());
            CHECK(mats[1].sheen->roughnessTexture.texCoord == 1);
        }
        // Le compilé distingue toujours une rugosité à part (autre jeu d'UV) : une texture du résultat par rôle.
        CHECK(compiled.model->materials[1].sheen->roughnessTexture.texture != compiled.model->materials[1].sheen->colorTexture.texture);
    }

    TEST_CASE("M10bis-L3 .asset: a shape keeps its material settings and height map apart, like its tint")
    {
        tests::TempDir dir("engine_material_ext");
        writePng(dir.path / "h.png");
        const auto r = resolved(R"({"version":1,"shape":"plane","material":{"sheen":{"roughnessFactor":0.7},
            "volume":{"attenuationColor":[0.5,0.5,1]},"parallax":{"heightMap":"h.png","parallaxMaxSteps":24}}})");
        const auto compiled = tests::valueOf(as::loadObject(tests::valueOf(as::compileObject(r, dir.path, fast())), "plane.asset"));
        const auto source = tests::valueOf(as::loadObjectSource(r, dir.path));
        for (const as::LoadedObject *o : {&compiled, &source})
        {
            CHECK(o->materialExtras == r.materialExtras);
            CHECK_FALSE(o->heightMap.empty());
            CHECK_FALSE(o->emissiveLighting);
        }
        CHECK(compiled.materialExtras.parallax->maxSteps == 24);
    }

    TEST_CASE("M10bis-L3 .asset: a META of version 1 (before this lot) is still read, a newer one is refused")
    {
        // Un objet de forme tel que l'écrivait le moteur avant M10 bis L3 : META version 1, sans les nouvelles clés.
        const auto container = [](const std::string &meta)
        {
            orosmo::core::ContainerInfo info;
            info.formatVersion = as::kAssetFormatVersion;
            info.minReader = as::kAssetFormatVersion;
            info.kind = as::kAssetKindObject;
            orosmo::core::ContainerWriter w(info);
            const auto *p = reinterpret_cast<const std::byte *>(meta.data());
            w.add(orosmo::core::fourcc("META"), std::span<const std::byte>(p, meta.size()));
            return tests::valueOf(w.finish());
        };
        const auto old = tests::valueOf(
            as::loadObject(container(R"({"name":"old","scale":[1,1,1],"shape":0,"tint":[1,1,1,1],"version":1})"), "old.asset"));
        CHECK(old.name == "old");
        CHECK(old.materialExtras.empty());
        CHECK(old.heightMap.empty());
        CHECK_FALSE(old.emissiveLighting);
        auto newer = as::loadObject(container(R"({"name":"new","scale":[1,1,1],"shape":0,"tint":[1,1,1,1],"version":3})"), "new.asset");
        REQUIRE_FALSE(newer.has_value());
        CHECK((newer.error().code == ErrorCode::kVersionMismatch));

        // Un maillage de version 1 : sa structure n'a aucune clé d'extension, ses matériaux en restent sans.
        tests::TempDir dir("engine_material_ext");
        as::Model plainModel = extendedModel(dir.path);
        for (auto &mat : plainModel.materials)
        {
            mat.clearcoat.reset();
            mat.sheen.reset();
            mat.transmission.reset();
            mat.volume.reset();
            mat.ior = as::kDefaultIor;
        }
        REQUIRE(as::saveGltf(plainModel, dir.path / "plain.glb").has_value());
        const auto bytes = tests::valueOf(as::compileObject(resolved(R"({"version":1,"mesh":"plain.glb"})"), dir.path, fast()));
        // Même fichier, META ramenée à la version 1 (le reste de la META d'un objet sans extension est celle d'avant ce lot).
        orosmo::core::ContainerReadOptions readOptions;
        readOptions.readerVersion = as::kAssetFormatVersion; // .asset v2 depuis M10 L7c-1
        auto reader = tests::valueOf(orosmo::core::ContainerReader::open(bytes, readOptions, "plain"));
        orosmo::core::ContainerInfo info;
        info.formatVersion = reader.formatVersion();
        info.minReader = reader.formatVersion();
        info.kind = reader.kind();
        orosmo::core::ContainerWriter w(info);
        for (const auto &s : reader.sections())
        {
            if (s.tag != orosmo::core::fourcc("META"))
            {
                w.add(s.tag, s.data, s.flags);
                continue;
            }
            auto meta = orosmo::core::Json::parse(std::string(reinterpret_cast<const char *>(s.data.data()), s.data.size()));
            CHECK(meta.at("version") == 2);
            CHECK_FALSE(meta.dump().find("clearcoat") != std::string::npos);
            meta["version"] = 1;
            const std::string text = meta.dump();
            w.add(s.tag, std::span<const std::byte>(reinterpret_cast<const std::byte *>(text.data()), text.size()), s.flags);
        }
        const auto v1 = tests::valueOf(as::loadObject(tests::valueOf(w.finish()), "plain-v1.asset"));
        REQUIRE(v1.model);
        REQUIRE(v1.model->materials.size() == 2);
        CHECK_FALSE(v1.model->materials[0].clearcoat.has_value());
        CHECK_FALSE(v1.model->materials[1].volume.has_value());
        CHECK(v1.model->materials[0].ior == as::kDefaultIor);
    }
}
