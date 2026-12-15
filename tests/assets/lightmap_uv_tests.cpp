// M10 L7c-1 : UV2 des lightmaps générées par xatlas (`generateLightmapUvs`), cuisson (`BakeOptions::generateLightmapUvs`), uv1 en
// unorm16 dans `.omesh` version 2 et `.asset` version 2 (les versions 1 restent lisibles). Sans GPU.
#include <doctest/doctest.h>

#include <orosmo/assets/bake.hpp>
#include <orosmo/assets/lightmap_uv.hpp>
#include <orosmo/assets/object_asset.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include "../support/result_support.hpp"
#include "../support/temp_dir.hpp"
#include "chart_raster.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

namespace as = orosmo::assets;
namespace fs = std::filesystem;
using orosmo::core::ErrorCode;
using orosmo::core::Vec2;
using orosmo::core::Vec3;

namespace
{

// Cube de côté 2 aux 8 sommets soudés (aucune couture donnée) : seul hardAngle peut le découper.
as::MeshPrimitive weldedCube()
{
    as::MeshPrimitive p;
    for (int i = 0; i < 8; ++i)
        p.positions.emplace_back((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f);
    // Faces anti-horaires vues de l'extérieur.
    const std::uint32_t quads[6][4] = {{1, 3, 7, 5}, {0, 4, 6, 2}, {2, 6, 7, 3}, {0, 1, 5, 4}, {4, 5, 7, 6}, {0, 2, 3, 1}};
    for (const auto &q : quads)
        for (const std::uint32_t i : {q[0], q[1], q[2], q[0], q[2], q[3]})
            p.indices.push_back(i);
    p.boundsMin = Vec3(-1.0f);
    p.boundsMax = Vec3(1.0f);
    return p;
}

// Tore soudé (genre 1 : il faut le couper pour le déplier), avec normales, uv0 et couleurs pour suivre les attributs.
as::MeshPrimitive torus(std::uint32_t rings = 24, std::uint32_t sides = 12)
{
    as::MeshPrimitive p;
    const float kPi = 3.14159265358979323846f;
    for (std::uint32_t i = 0; i < rings; ++i)
        for (std::uint32_t j = 0; j < sides; ++j)
        {
            const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(rings);
            const float b = 2.0f * kPi * static_cast<float>(j) / static_cast<float>(sides);
            const Vec3 center(2.0f * std::cos(a), 0.0f, 2.0f * std::sin(a));
            const Vec3 n(std::cos(b) * std::cos(a), std::sin(b), std::cos(b) * std::sin(a));
            p.positions.push_back(center + 0.6f * n);
            p.normals.push_back(n);
            p.uv0.emplace_back(static_cast<float>(i) / static_cast<float>(rings), static_cast<float>(j) / static_cast<float>(sides));
            p.colors.emplace_back(static_cast<float>(i) / static_cast<float>(rings), 0.5f, 0.25f, 1.0f);
        }
    for (std::uint32_t i = 0; i < rings; ++i)
        for (std::uint32_t j = 0; j < sides; ++j)
        {
            const std::uint32_t a = i * sides + j, b = ((i + 1) % rings) * sides + j;
            const std::uint32_t c = ((i + 1) % rings) * sides + (j + 1) % sides, d = i * sides + (j + 1) % sides;
            for (const std::uint32_t k : {a, d, c, a, c, b})
                p.indices.push_back(k);
        }
    p.material = 2;
    p.boundsMin = Vec3(-2.6f, -0.6f, -2.6f);
    p.boundsMax = Vec3(2.6f, 0.6f, 2.6f);
    return p;
}

// Sphère du MeshBuilder (sommets dédoublés à la couture et aux pôles, comme un glTF exporté).
as::MeshPrimitive builderSphere()
{
    orosmo::renderer::MeshBuilder b;
    b.addSphere(Vec3(1.0f, 0.7f, 1.0f), glm::vec4(1.0f), Vec3(0.0f), 12, 20);
    as::MeshPrimitive p;
    for (const auto &v : b.vertices())
    {
        p.positions.push_back(v.position);
        p.normals.push_back(v.normal);
        p.uv0.push_back(v.uv);
    }
    p.indices = b.indices();
    return p;
}

as::MeshPrimitive grid(std::uint32_t n)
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
    p.boundsMax = {10, 0, 10};
    return p;
}

template <typename T> bool sameBytes(const std::vector<T> &a, const std::vector<T> &b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

} // namespace

TEST_SUITE("assets/lightmap_uv")
{
    TEST_CASE("M10-L7c1 generateLightmapUvs: charts in [0,1]², no overlap, packMargin texels apart (CPU raster), attributes follow")
    {
        as::LightmapUvOptions options;
        options.packMargin = 4;
        options.resolution = 256;
        for (const auto &[name, source] : {std::pair{"welded cube", weldedCube()}, std::pair{"torus", torus()},
                                           std::pair{"sphere", builderSphere()}, std::pair{"grid", grid(6)}})
        {
            CAPTURE(name);
            as::MeshPrimitive p = source;
            const as::LightmapUvReport report = tests::valueOf(as::generateLightmapUvs(p, options));
            CHECK(report.chartCount > 0);
            CHECK(report.attempts >= 1);
            CHECK(report.attempts <= as::kLightmapUvAttempts);
            CHECK(report.atlasSize > 0);
            REQUIRE(p.uv1.size() == p.positions.size());
            CHECK(p.positions.size() >= source.positions.size()); // dédoublés sur les coutures
            CHECK(p.normals.size() == (source.normals.empty() ? 0 : p.positions.size()));
            CHECK(p.uv0.size() == (source.uv0.empty() ? 0 : p.positions.size()));
            CHECK(p.colors.size() == (source.colors.empty() ? 0 : p.positions.size()));
            CHECK(p.material == source.material);
            CHECK(p.boundsMax == source.boundsMax);
            // Mêmes triangles, dans le même ordre, aux mêmes positions.
            REQUIRE(p.indices.size() == source.indices.size());
            for (std::size_t c = 0; c < p.indices.size(); ++c)
                REQUIRE(p.positions[p.indices[c]] == source.positions[source.indices[c]]);
            // Rastérisation à la taille de l'atlas de xatlas : la marge y vaut packMargin texels.
            const tests::ChartRaster raster = tests::rasterCharts(p.uv1, p.indices, report.atlasSize, options.packMargin);
            CHECK(raster.inside);
            CHECK(raster.charts == report.chartCount);
            CHECK(raster.minDistance >= options.packMargin);
            CHECK(report.distortion.angleError <= 1.0f);
            CHECK(report.distortion.areaError <= 1.0f);
        }
    }

    TEST_CASE("M10-L7c1 hardAngle: a welded cube is cut at its 90-degree edges, every chart is flat")
    {
        as::MeshPrimitive p = weldedCube();
        const as::LightmapUvReport report = tests::valueOf(as::generateLightmapUvs(p));
        CHECK(report.chartCount >= 6);
        // Charts = triangles reliés par des sommets partagés ; chacun n'a qu'une normale de face.
        std::vector<std::uint32_t> chartOf(p.positions.size());
        std::iota(chartOf.begin(), chartOf.end(), 0u);
        const auto root = [&](std::uint32_t i)
        {
            while (chartOf[i] != i)
                i = chartOf[i];
            return i;
        };
        for (std::size_t t = 0; t < p.indices.size(); t += 3)
        {
            chartOf[root(p.indices[t + 1])] = root(p.indices[t]);
            chartOf[root(p.indices[t + 2])] = root(p.indices[t]);
        }
        std::map<std::uint32_t, std::set<std::tuple<float, float, float>>> normals;
        for (std::size_t t = 0; t < p.indices.size(); t += 3)
        {
            const Vec3 &a = p.positions[p.indices[t]];
            const Vec3 n = glm::normalize(glm::cross(p.positions[p.indices[t + 1]] - a, p.positions[p.indices[t + 2]] - a));
            normals[root(p.indices[t])].insert({std::round(n.x), std::round(n.y), std::round(n.z)});
        }
        CHECK(normals.size() == report.chartCount);
        for (const auto &[chart, set] : normals)
            CHECK(set.size() == 1);
    }

    TEST_CASE("M10-L7c1 generateLightmapUvs is deterministic: same input, same bytes")
    {
        for (const as::MeshPrimitive &source : {torus(), builderSphere(), weldedCube()})
        {
            as::MeshPrimitive a = source;
            as::MeshPrimitive b = source;
            const auto ra = tests::valueOf(as::generateLightmapUvs(a));
            const auto rb = tests::valueOf(as::generateLightmapUvs(b));
            CHECK(ra.chartCount == rb.chartCount);
            CHECK(ra.atlasSize == rb.atlasSize);
            CHECK(sameBytes(a.positions, b.positions));
            CHECK(sameBytes(a.normals, b.normals));
            CHECK(sameBytes(a.uv1, b.uv1));
            CHECK(sameBytes(a.indices, b.indices));
        }
    }

    TEST_CASE("M10-L7c1 generateLightmapUvs refuses an unusable primitive or options")
    {
        const auto refused = [](as::MeshPrimitive p, const as::LightmapUvOptions &o = {})
        { CHECK((tests::errorOf(as::generateLightmapUvs(p, o)) == ErrorCode::kInvalidArgument)); };
        refused({});
        as::MeshPrimitive badIndex = weldedCube();
        badIndex.indices.back() = 99;
        refused(badIndex);
        as::MeshPrimitive badCount = weldedCube();
        badCount.indices.pop_back();
        refused(badCount);
        as::MeshPrimitive badAttr = weldedCube();
        badAttr.uv0.resize(3);
        refused(badAttr);
        as::MeshPrimitive notFinite = weldedCube();
        notFinite.positions[0].x = std::numeric_limits<float>::infinity();
        refused(notFinite);
        as::MeshPrimitive flat; // trois points alignés : aucun triangle dépliable
        flat.positions = {Vec3(0.0f), Vec3(1.0f, 0.0f, 0.0f), Vec3(2.0f, 0.0f, 0.0f)};
        flat.indices = {0, 1, 2};
        refused(flat);
        as::LightmapUvOptions o;
        o.hardAngle = 0.0f;
        refused(weldedCube(), o);
        o = {};
        o.hardAngle = std::nanf("");
        refused(weldedCube(), o);
        o = {};
        o.angleError = -1.0f;
        refused(weldedCube(), o);
        o = {};
        o.resolution = 8;
        refused(weldedCube(), o);
        o = {};
        o.packMargin = 300;
        refused(weldedCube(), o);
    }

    TEST_CASE("M10-L7c1 measureUvDistortion: an isometric unwrap has none, a stretched one has some")
    {
        const std::vector<Vec3> positions{{0, 0, 0}, {2, 0, 0}, {2, 0, 2}, {0, 0, 2}};
        const std::vector<std::uint32_t> indices{0, 1, 2, 0, 2, 3};
        const std::vector<Vec2> same{{0, 0}, {0.5f, 0}, {0.5f, 0.5f}, {0, 0.5f}};
        const as::UvDistortion none = as::measureUvDistortion(positions, same, indices);
        CHECK(none.angleError == doctest::Approx(0.0f).epsilon(1e-6));
        CHECK(none.areaError == doctest::Approx(0.0f).epsilon(1e-6));
        const std::vector<Vec2> stretched{{0, 0}, {1.0f, 0}, {1.0f, 0.5f}, {0, 0.5f}};
        CHECK(as::measureUvDistortion(positions, stretched, indices).angleError == doctest::Approx(1.0f));              // s1/s2 - 1 = 2 - 1
        CHECK(as::measureUvDistortion(positions, stretched, indices).areaError == doctest::Approx(0.0f).epsilon(1e-6)); // uniforme
        const std::vector<Vec2> uneven{{0, 0}, {0.5f, 0}, {0.5f, 0.5f}, {0, 0.25f}}; // deux triangles d'aires différentes
        CHECK(as::measureUvDistortion(positions, uneven, indices).areaError > 0.1f);
    }

    TEST_CASE("M10-L7c1 bakePrimitive: UV2 generated only without TEXCOORD_1, a given TEXCOORD_1 is kept ; uv1 stored in unorm16")
    {
        as::BakeOptions options;
        options.generateLightmapUvs = true;
        options.lodRatios.clear();
        const as::BakedPrimitive generated = tests::valueOf(as::bakePrimitive(torus(), options));
        REQUIRE(generated.uv1.size() == generated.positions.size());
        CHECK((generated.uv1Encoding == as::UvEncoding::kUnorm16));
        const as::MeshPrimitive back = tests::valueOf(as::unbake(generated));
        // Réglages par défaut : marge de 4 texels pour un atlas de 1024. Le pas de unorm16 (1/65535, 1/64 de texel) peut faire
        // toucher à une arête le texel voisin : au moins 3 texels après l'aller-retour.
        const tests::ChartRaster raster = tests::rasterCharts(back.uv1, back.indices, options.lightmapUv.resolution, 4);
        CHECK(raster.inside);
        CHECK(raster.minDistance >= 3);
        // Mêmes options, mêmes octets.
        const as::BakedPrimitive again = tests::valueOf(as::bakePrimitive(torus(), options));
        const std::array<as::BakedPrimitive, 1> a{generated}, b{again};
        CHECK((tests::valueOf(as::writeBakedMesh(a)) == tests::valueOf(as::writeBakedMesh(b))));

        // TEXCOORD_1 présent : gardé tel quel (aux pas de unorm16 près), aucun sommet ajouté.
        as::MeshPrimitive given = grid(4);
        for (const Vec3 &pos : given.positions)
            given.uv1.emplace_back(pos.x / 10.0f, pos.z / 10.0f);
        options.optimize = false;
        const as::BakedPrimitive kept = tests::valueOf(as::bakePrimitive(given, options));
        CHECK(kept.positions.size() == given.positions.size());
        const as::MeshPrimitive keptBack = tests::valueOf(as::unbake(kept));
        for (std::size_t v = 0; v < given.uv1.size(); ++v)
        {
            CHECK(std::abs(keptBack.uv1[v].x - given.uv1[v].x) <= 0.5f / 65535.0f + 1e-7f);
            CHECK(std::abs(keptBack.uv1[v].y - given.uv1[v].y) <= 0.5f / 65535.0f + 1e-7f);
        }
        // Sans l'option : pas d'UV2.
        CHECK(tests::valueOf(as::bakePrimitive(torus())).uv1.empty());
    }

    TEST_CASE("M10-L7c1 .omesh version 2: uv1 in unorm16 round trip ; version 1 (uv1 in half) still read ; uv1 outside [0,1] stays in half")
    {
        as::BakeOptions exact;
        exact.optimize = false;
        exact.lodRatios.clear();
        as::MeshPrimitive p = grid(3);
        for (std::size_t v = 0; v < p.positions.size(); ++v)
            p.uv1.emplace_back(static_cast<float>(v) / static_cast<float>(p.positions.size() - 1), 1.0f - static_cast<float>(v) / 37.0f);
        const as::BakedPrimitive unorm = tests::valueOf(as::bakePrimitive(p, exact));
        REQUIRE((unorm.uv1Encoding == as::UvEncoding::kUnorm16));
        CHECK(unorm.uv1.front() == glm::u16vec2(0, 65535));
        CHECK(unorm.uv1.back().x == 65535);
        const std::array<as::BakedPrimitive, 1> one{unorm};
        const auto bytes = tests::valueOf(as::writeBakedMesh(one));
        CHECK(bytes[4] == std::byte{2}); // version 2
        const auto read = tests::valueOf(as::readBakedMesh(bytes));
        REQUIRE(read.size() == 1);
        CHECK((read[0].uv1Encoding == as::UvEncoding::kUnorm16));
        CHECK((read[0].uv1 == unorm.uv1));
        CHECK((tests::valueOf(as::writeBakedMesh(read)) == bytes));
        const as::MeshPrimitive back = tests::valueOf(as::unbake(read[0]));
        for (std::size_t v = 0; v < p.uv1.size(); ++v)
            CHECK(std::abs(back.uv1[v].x - p.uv1[v].x) <= 0.5f / 65535.0f + 1e-7f);

        // uv1 hors de [0, 1] (une seconde carte de texture quelconque) : en half, comme la version 1.
        as::MeshPrimitive wide = p;
        wide.uv1[0] = {-2.0f, 3.5f};
        const as::BakedPrimitive half = tests::valueOf(as::bakePrimitive(wide, exact));
        CHECK((half.uv1Encoding == as::UvEncoding::kHalf));
        const std::array<as::BakedPrimitive, 1> halfOne{half};
        auto halfBytes = tests::valueOf(as::writeBakedMesh(halfOne));
        const as::MeshPrimitive halfBack = tests::valueOf(as::unbake(tests::valueOf(as::readBakedMesh(halfBytes))[0]));
        CHECK(halfBack.uv1[0] == Vec2(-2.0f, 3.5f));
        // Une primitive remplie à la main (uv1 en half, comme uv0) garde le codage par défaut : relue juste.
        CHECK((as::BakedPrimitive{}.uv1Encoding == as::UvEncoding::kHalf));
        as::BakedPrimitive byHand = half;
        byHand.uv1Encoding = as::BakedPrimitive{}.uv1Encoding;
        CHECK(tests::valueOf(as::unbake(byHand)).uv1[0] == Vec2(-2.0f, 3.5f));

        // Version 1 : même disposition, uv1 en half, sans le bit 8 du masque. Un fichier de la version 1 est lu tel quel.
        auto v1 = halfBytes;
        v1[4] = std::byte{1};
        const auto oldRead = tests::valueOf(as::readBakedMesh(v1));
        CHECK((oldRead[0].uv1Encoding == as::UvEncoding::kHalf));
        CHECK(tests::valueOf(as::unbake(oldRead[0])).uv1[0] == Vec2(-2.0f, 3.5f));
        // Le bit 8 (uv1 en unorm16) n'existe pas en version 1.
        auto v1Unorm = bytes;
        v1Unorm[4] = std::byte{1};
        CHECK((tests::errorOf(as::readBakedMesh(v1Unorm)) == ErrorCode::kParse));
        // Version inconnue.
        auto v3 = bytes;
        v3[4] = std::byte{3};
        CHECK((tests::errorOf(as::readBakedMesh(v3)) == ErrorCode::kVersionMismatch));
        auto v0 = bytes;
        v0[4] = std::byte{0};
        CHECK((tests::errorOf(as::readBakedMesh(v0)) == ErrorCode::kVersionMismatch));
    }

    TEST_CASE("M10-L7c1 .asset version 2: a static object gets its UV2 once, when compiled ; a version 1 file is still read")
    {
        tests::TempDir dir;
        as::Model model;
        as::MeshData mesh;
        mesh.name = "torus";
        mesh.primitives.push_back(torus(16, 8));
        model.meshes.push_back(std::move(mesh));
        model.materials.push_back({});
        model.meshes[0].primitives[0].material = 0;
        as::NodeData node;
        node.mesh = 0;
        model.nodes.push_back(node);
        as::SceneData scene;
        scene.roots = {0};
        model.scenes.push_back(scene);
        model.defaultScene = 0;
        REQUIRE(as::saveGltf(model, dir.path / "torus.glb").has_value());
        const auto resolve = [](const char *json)
        { return tests::valueOf(as::resolveObject(tests::valueOf(as::parseObject(json, "t.object.json")))); };
        as::CompileOptions fast;
        fast.texture.uastcLevel = 0;
        fast.texture.zstd = false;

        const auto staticFile = tests::valueOf(
            as::compileObject(resolve(R"({"version":1,"name":"t","mesh":"torus.glb","shadow":{"static":true}})"), dir.path, fast));
        const auto o = tests::valueOf(as::loadObject(staticFile));
        REQUIRE(o.model);
        const as::MeshPrimitive &prim = o.model->meshes.at(0).primitives.at(0);
        REQUIRE(prim.uv1.size() == prim.positions.size());
        CHECK(tests::rasterCharts(prim.uv1, prim.indices, as::LightmapUvOptions{}.resolution, 4).minDistance >= 3); // voir plus haut
        CHECK((tests::valueOf(as::compileObject(resolve(R"({"version":1,"name":"t","mesh":"torus.glb","shadow":{"static":true}})"),
                                                dir.path, fast)) == staticFile));

        // Objet qui bouge : pas d'UV2 (rien à cuire dans une lightmap).
        const auto movingFile =
            tests::valueOf(as::compileObject(resolve(R"({"version":1,"name":"t","mesh":"torus.glb"})"), dir.path, fast));
        CHECK(tests::valueOf(as::loadObject(movingFile)).model->meshes.at(0).primitives.at(0).uv1.empty());

        // Fichier de la version 1 : même conteneur, version 1, `.omesh` version 1 (le format d'avant ce lot).
        orosmo::core::ContainerReadOptions current;
        current.readerVersion = as::kAssetFormatVersion;
        const auto reader = tests::valueOf(orosmo::core::ContainerReader::open(movingFile, current, "t"));
        CHECK(reader.formatVersion() == 2);
        orosmo::core::ContainerInfo info;
        info.formatVersion = 1;
        info.minReader = 1;
        info.kind = as::kAssetKindObject;
        orosmo::core::ContainerWriter writer(info);
        constexpr std::uint32_t kMesh = orosmo::core::fourcc("MESH");
        for (const orosmo::core::SectionView &section : reader.sections())
        {
            std::vector<std::byte> data(section.data.begin(), section.data.end());
            if (section.tag == kMesh)
                data[4] = std::byte{1};
            writer.add(section.tag, data, section.flags);
        }
        const auto oldFile = tests::valueOf(writer.finish());
        const auto old = tests::valueOf(as::loadObject(oldFile));
        REQUIRE(old.model);
        CHECK(old.model->meshes.at(0).primitives.at(0).positions.size() ==
              tests::valueOf(as::loadObject(movingFile)).model->meshes.at(0).primitives.at(0).positions.size());
        // Un lecteur de la version 1 refuse un fichier de la version 2 (minReader).
        orosmo::core::ContainerReadOptions older;
        older.readerVersion = 1;
        CHECK((tests::errorOf(orosmo::core::ContainerReader::open(movingFile, older, "t")) == ErrorCode::kVersionMismatch));
    }
}
