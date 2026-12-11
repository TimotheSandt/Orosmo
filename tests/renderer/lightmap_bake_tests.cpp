// M10 L7c-6 (REN-16, A138) : données des lightmaps et cuisson de bout en bout (lightmap.hpp), suite « lightmap/bake », sans GPU
// (hors de `renderer/*` : elle tourne aussi dans `make demo-test-unit`). Demi-flottants exacts ; contenu selon le mode de la
// lumière (Baked : direct et rebonds, Mixed : rebonds seuls, Realtime : rien) ; mêmes octets à deux cuissons, avec 1 ou N threads,
// et somme figée ; empreinte de la scène exacte pour la géométrie et tolérante pour la transformation ; lecture bilinéaire de
// référence. Le fichier (OGBL v2) est dans baked_lighting_tests.cpp, le rendu dans lightmap_render_tests.cpp.
#include <doctest/doctest.h>

#include <orosmo/core/hash.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/lightmap.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>
#include <orosmo/renderer/mesh_builder.hpp>

#include "renderer/lightmap_shapes.hpp"
#include "support/result_support.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace rd = orosmo::renderer;
namespace core = orosmo::core;
using core::ErrorCode;
using tests::errorOf;
using tests::valueOf;

namespace
{

using Shape = tests::LightmapShape;

Shape plane(const glm::vec2 &size)
{
    rd::MeshBuilder builder;
    builder.enableLightmapUvs().addPlane(size);
    return tests::lightmapShape(builder);
}

Shape box(const glm::vec3 &halfExtents)
{
    rd::MeshBuilder builder;
    builder.enableLightmapUvs().addBox(halfExtents);
    return tests::lightmapShape(builder);
}

glm::mat4 translation(const glm::vec3 &origin) { return tests::exactTranslation(origin); }

// Sol blanc de 4 m et mur rouge épais à gauche (x = -2), une lumière ponctuelle à 1,5 m au-dessus du sol, pas de ciel.
struct Room
{
    Shape floor = plane({4.0f, 4.0f});
    Shape wall = box({0.1f, 1.0f, 2.0f});
    std::vector<rd::LightmapAtlasInstance> instances{floor.instance(), wall.instance(translation({-2.1f, 1.0f, 0.0f}))};

    rd::LightmapBakeInput input(rd::LightBakeRole role, std::uint32_t bounces = 2) const
    {
        rd::LightmapBakeInput in;
        in.instances = instances;
        rd::appendLightmapTriangles(in.scene, instances[0], 0, 0);
        rd::appendLightmapTriangles(in.scene, instances[1], 1, 1);
        in.scene.materials = {{.baseColor = glm::vec3(0.8f)}, {.baseColor = glm::vec3(0.8f, 0.1f, 0.1f)}};
        in.scene.lights.push_back({.light = rd::pointLight({.position = {-0.5f, 1.5f, 0.0f}, .intensity = 4.0f, .range = 12.0f}), .sourceRadius = 0.0f});
        in.lightRoles.assign(1, role); // pas `= {role}` : faux positif -Warray-bounds de GCC 13 sous ASan -O3
        in.settings.texelsPerUnit = 6.0f;
        in.settings.directSamples = in.settings.environmentSamples = 4;
        in.settings.indirectSamples = 32;
        in.settings.bounces = bounces;
        in.settings.seed = 0x17c6;
        return in;
    }
};

rd::LightmapData bake(rd::LightmapBakeInput input, core::TaskSystem *tasks = nullptr, rd::LightmapBakeReport *report = nullptr)
{
    rd::CpuLightmapTracer tracer(tasks);
    return valueOf(rd::bakeLightmaps(std::move(input), tracer, tasks, report));
}

std::uint64_t checksum(const rd::LightmapData &data)
{
    core::Fnv1a h;
    h.u64(data.pageSize);
    h.u64(data.pageCount);
    for (const std::uint16_t half : data.texels)
    {
        h.u64(half);
    }
    for (const rd::LightmapObject &object : data.objects)
    {
        h.u64(object.page);
        for (int c = 0; c < 4; ++c)
        {
            h.f32(object.scaleOffset[c]);
        }
    }
    return h.value();
}

} // namespace

TEST_SUITE("lightmap/bake")
{
    TEST_CASE("M10-L7c6 lightmapPagesFit: pages larger than the GPU's maxTextureSize, or more pages than the block holds, are refused")
    {
        // Règle 11 : une cuisson faite sur un GPU qui accepte de grandes pages ne doit pas échouer à la création de la texture sur
        // un autre ; `applyLightmaps` se replie alors sur les sondes (avertissement), `setData` rend kUnsupported.
        rd::LightmapData data;
        data.pageSize = 4096;
        data.pageCount = 2;
        orosmo::rhi::Capabilities caps;
        caps.maxTextureSize = 4096;
        CHECK(rd::lightmapPagesFit(data, caps));
        caps.maxTextureSize = 2048;
        CHECK_FALSE(rd::lightmapPagesFit(data, caps));
        caps.maxTextureSize = 16384;
        data.pageCount = rd::kMaxLightmapPages + 1;
        CHECK_FALSE(rd::lightmapPagesFit(data, caps));
        data.pageCount = rd::kMaxLightmapPages;
        CHECK(rd::lightmapPagesFit(data, caps));
    }

    TEST_CASE("M10-L7c6 half floats: every finite half round trips, round to nearest even, negative and NaN give 0, large values 65504")
    {
        for (std::uint32_t h = 0; h <= 0x7BFFu; ++h)
        {
            const auto half = static_cast<std::uint16_t>(h);
            REQUIRE(rd::lightmapHalf(rd::lightmapHalfValue(half)) == half);
        }
        CHECK(rd::lightmapHalf(1.0f) == 0x3C00);
        CHECK(rd::lightmapHalf(0.5f) == 0x3800);
        CHECK(rd::lightmapHalfValue(0x3C00) == 1.0f);
        CHECK(rd::lightmapHalfValue(0x7BFF) == 65504.0f);
        CHECK(rd::lightmapHalfValue(0x0001) == std::ldexp(1.0f, -24));
        CHECK(rd::lightmapHalfValue(0xBC00) == -1.0f);
        CHECK(rd::lightmapHalf(-3.0f) == 0);
        CHECK(rd::lightmapHalf(std::numeric_limits<float>::quiet_NaN()) == 0);
        CHECK(rd::lightmapHalf(std::numeric_limits<float>::infinity()) == 0x7BFF);
        CHECK(rd::lightmapHalf(1.0e9f) == 0x7BFF);
        CHECK(rd::lightmapHalf(65503.0f) == 0x7BFF);
        // Milieux : au plus proche pair (1 + 2^-11 entre 0x3C00 et 0x3C01 ; 1 + 3 × 2^-11 entre 0x3C01 et 0x3C02).
        CHECK(rd::lightmapHalf(1.0f + std::ldexp(1.0f, -11)) == 0x3C00);
        CHECK(rd::lightmapHalf(1.0f + 3.0f * std::ldexp(1.0f, -11)) == 0x3C02);
        CHECK(rd::lightmapHalf(1.0f + std::ldexp(1.0f, -11) + std::ldexp(1.0f, -20)) == 0x3C01);
        // Dénormalisés : 2^-24 est le plus petit ; sa moitié s'arrondit à 0 (pair), un peu plus à 1.
        CHECK(rd::lightmapHalf(std::ldexp(1.0f, -24)) == 1);
        CHECK(rd::lightmapHalf(std::ldexp(1.0f, -25)) == 0);
        CHECK(rd::lightmapHalf(std::ldexp(1.5f, -25)) == 1);
        CHECK(rd::lightmapHalf(std::ldexp(1.0f, -30)) == 0);
        CHECK(rd::lightmapHalf(std::ldexp(1023.5f, -24)) == 0x0400); // retenue vers le plus petit normalisé
    }

    TEST_CASE("M10-L7c6 sampleLightmap: bilinear like the GPU, clamped at the page edge, per object page and scaleOffset")
    {
        rd::LightmapData data;
        data.pageSize = 2;
        data.pageCount = 2;
        data.texels.assign(2 * 2 * 2 * 4, 0);
        const auto set = [&data](std::uint32_t page, std::uint32_t x, std::uint32_t y, float value)
        {
            const std::size_t at = ((static_cast<std::size_t>(page) * 2 + y) * 2 + x) * 4;
            data.texels[at] = rd::lightmapHalf(value);
            data.texels[at + 1] = rd::lightmapHalf(value * 2.0f);
            data.texels[at + 2] = rd::lightmapHalf(value * 4.0f);
        };
        set(0, 0, 0, 1.0f);
        set(0, 1, 0, 2.0f);
        set(0, 0, 1, 3.0f);
        set(0, 1, 1, 4.0f);
        set(1, 0, 0, 8.0f);
        set(1, 1, 0, 8.0f);
        set(1, 0, 1, 8.0f);
        set(1, 1, 1, 8.0f);
        data.objects = {{.page = 0}, {.page = 1}, {.page = 0, .scaleOffset = {0.5f, 0.5f, 0.5f, 0.5f}}};
        data.fingerprint.objects.resize(3);
        REQUIRE(data.consistent());
        CHECK(rd::sampleLightmap(data, 0, {0.25f, 0.25f}) == glm::vec3(1.0f, 2.0f, 4.0f)); // centre du texel (0, 0)
        CHECK(rd::sampleLightmap(data, 0, {0.75f, 0.75f}) == glm::vec3(4.0f, 8.0f, 16.0f));
        CHECK(rd::sampleLightmap(data, 0, {0.5f, 0.5f}).x == doctest::Approx(2.5f));     // milieu des quatre
        CHECK(rd::sampleLightmap(data, 0, {0.5f, 0.25f}).x == doctest::Approx(1.5f));
        CHECK(rd::sampleLightmap(data, 0, {0.0f, 0.0f}).x == doctest::Approx(1.0f));     // bord : pas de repli de l'autre côté
        CHECK(rd::sampleLightmap(data, 0, {1.0f, 1.0f}).x == doctest::Approx(4.0f));
        CHECK(rd::sampleLightmap(data, 1, {0.3f, 0.9f}).x == doctest::Approx(8.0f));
        CHECK(rd::sampleLightmap(data, 2, {0.5f, 0.5f}).x == doctest::Approx(4.0f));     // UV2 × 0,5 + 0,5 = (0,75 ; 0,75)
        CHECK(rd::sampleLightmap(data, 3, {0.5f, 0.5f}) == glm::vec3(0.0f));             // objet inconnu
        data.objects[1].page = 2;
        CHECK_FALSE(data.consistent());
        CHECK(rd::sampleLightmap(data, 0, {0.5f, 0.5f}) == glm::vec3(0.0f));
    }

    TEST_CASE("M10-L7c6 bakeLightmaps: a Baked light gives direct and bounces, a Mixed light its bounces only, a Realtime light nothing")
    {
        const Room room;
        rd::LightmapBakeReport report;
        const rd::LightmapData baked = bake(room.input(rd::LightBakeRole::kFull), nullptr, &report);
        REQUIRE(baked.consistent());
        CHECK(report.tracerPasses == 1);
        CHECK(report.pageCount == baked.pageCount);
        CHECK(report.texels > 500u);
        CHECK(baked.objects.size() == 2);
        CHECK(baked.fingerprint.objects.size() == 2);
        rd::LightmapBakeReport mixedReport;
        const rd::LightmapData mixed = bake(room.input(rd::LightBakeRole::kIndirect), nullptr, &mixedReport);
        CHECK(mixedReport.tracerPasses == 2);
        const rd::LightmapData direct = bake(room.input(rd::LightBakeRole::kFull, 0));
        const rd::LightmapData realtime = bake(room.input(rd::LightBakeRole::kNone));
        rd::LightmapBakeInput none = room.input(rd::LightBakeRole::kFull);
        none.scene.lights.clear();
        none.lightRoles.clear();
        const rd::LightmapData unlit = bake(std::move(none));
        REQUIRE(mixed.texels.size() == baked.texels.size());
        REQUIRE(direct.texels.size() == baked.texels.size());

        // Realtime : exactement la cuisson sans la lumière (ici : noir, pas de ciel).
        CHECK(realtime.texels == unlit.texels);
        // UV2 d'un point du sol : sous la lumière et près du mur rouge.
        const auto floorAt = [&](const rd::LightmapData &data, const glm::vec2 &uv) { return rd::sampleLightmap(data, 0, uv); };
        const glm::vec2 under = room.floor.uv2At({-0.5f, 0.0f, 0.0f});
        const glm::vec2 nearWall = room.floor.uv2At({-1.7f, 0.0f, 0.0f});
        const glm::vec3 bakedUnder = floorAt(baked, under);
        const glm::vec3 mixedUnder = floorAt(mixed, under);
        const glm::vec3 directUnder = floorAt(direct, under);
        const glm::vec3 unlitUnder = floorAt(realtime, under);
        MESSAGE("floor under the light: Baked ", bakedUnder.x, " ", bakedUnder.y, " ", bakedUnder.z, ", Mixed ", mixedUnder.x, " ", mixedUnder.y,
                " ", mixedUnder.z, ", direct only ", directUnder.x, ", Realtime ", unlitUnder.x);
        CHECK(unlitUnder == glm::vec3(0.0f));
        // Sous la lumière : le direct domine (intensité × atténuation du moteur à 1,5 m, portée 12 m : 0,16).
        CHECK(directUnder.x > 0.12f);
        CHECK(directUnder.x < 0.2f);
        CHECK(bakedUnder.x > directUnder.x);            // + rebonds du mur
        CHECK(mixedUnder.x < 0.25f * directUnder.x);    // Mixed : pas de direct
        CHECK(mixedUnder.x > 0.0f);
        // Près du mur rouge, le rebond est rouge.
        const glm::vec3 mixedWall = floorAt(mixed, nearWall);
        CHECK(mixedWall.x > 2.0f * mixedWall.y);
        // Baked = direct + rebonds, Mixed = rebonds : Baked - Mixed = direct, sur tous les texels des charts (mêmes chemins tirés
        // dans les deux cuissons ; écart : arrondi des demi-flottants).
        float largest = 0.0f;
        std::size_t compared = 0;
        for (std::size_t i = 0; i < baked.texels.size(); i += 4)
        {
            if (baked.texels[i + 3] == 0)
            {
                continue;
            }
            ++compared;
            for (std::size_t c = 0; c < 3; ++c)
            {
                const float full = rd::lightmapHalfValue(baked.texels[i + c]);
                const float sum = rd::lightmapHalfValue(mixed.texels[i + c]) + rd::lightmapHalfValue(direct.texels[i + c]);
                largest = std::max(largest, std::abs(full - sum) / std::max(full, 0.05f));
            }
        }
        MESSAGE("Baked - (Mixed + direct only): largest relative difference ", largest, " over ", compared, " texels");
        CHECK(compared > 500u);
        CHECK(largest < 0.01f);
    }

    TEST_CASE("M10-L7c6 bakeLightmaps determinism: same bytes twice, with 1 or N threads, frozen checksum")
    {
        const Room room;
        const rd::LightmapData first = bake(room.input(rd::LightBakeRole::kIndirect));
        const rd::LightmapData second = bake(room.input(rd::LightBakeRole::kIndirect));
        core::TaskSystem one(1);
        core::TaskSystem many(8);
        const rd::LightmapData withOne = bake(room.input(rd::LightBakeRole::kIndirect), &one);
        const rd::LightmapData withMany = bake(room.input(rd::LightBakeRole::kIndirect), &many);
        CHECK(second.texels == first.texels);
        CHECK(withOne.texels == first.texels);
        CHECK(withMany.texels == first.texels);
        CHECK(checksum(withMany) == checksum(first));
        MESSAGE("lightmap bake checksum ", checksum(first), " (", first.pageCount, " page(s) of ", first.pageSize, " texels)");
        // Somme figée, la même sur toutes les plateformes (règle 9) : un écart est un bug de déterminisme.
        CHECK(checksum(first) == 0x13f11160c26754a1ull);
    }

    TEST_CASE("M10-L7c6 bakeLightmaps errors: no instance, light roles of another length, bad settings, too many pages")
    {
        const Room room;
        rd::CpuLightmapTracer tracer;
        rd::LightmapBakeInput empty = room.input(rd::LightBakeRole::kFull);
        empty.instances = {};
        CHECK((errorOf(rd::bakeLightmaps(std::move(empty), tracer)) == ErrorCode::kInvalidArgument));
        rd::LightmapBakeInput roles = room.input(rd::LightBakeRole::kFull);
        roles.lightRoles.push_back(rd::LightBakeRole::kNone);
        CHECK((errorOf(rd::bakeLightmaps(std::move(roles), tracer)) == ErrorCode::kInvalidArgument));
        rd::LightmapBakeInput settings = room.input(rd::LightBakeRole::kFull);
        settings.settings.texelsPerUnit = -1.0f;
        CHECK((errorOf(rd::bakeLightmaps(std::move(settings), tracer)) == ErrorCode::kInvalidArgument));
        // 300 objets de 16 texels imposés dans des pages de 16 : 300 pages, plus que kMaxLightmapPages.
        std::vector<rd::LightmapAtlasInstance> many(300, room.floor.instance());
        for (rd::LightmapAtlasInstance &instance : many)
        {
            instance.resolution = 16;
        }
        rd::LightmapBakeInput pages = room.input(rd::LightBakeRole::kFull);
        pages.instances = many;
        pages.settings.maxAtlasSize = 16;
        pages.settings.padding = 0;
        const auto refused = rd::bakeLightmaps(std::move(pages), tracer);
        CHECK((errorOf(refused) == ErrorCode::kOutOfRange));
    }

    TEST_CASE("M10-L7c6 scene fingerprint: same scene matches; mesh, count, scale or a move refuse; a last-bit change of the transform or "
              "the sign of a zero does not")
    {
        const Room room;
        const rd::LightmapSceneFingerprint baked = rd::lightmapSceneFingerprint(room.instances);
        REQUIRE(baked.objects.size() == 2);
        CHECK(baked.objects[0].vertexCount == room.floor.positions.size());
        CHECK(baked.objects[0].indexCount == room.floor.indices.size());
        CHECK(baked.objects[0].geometry != baked.objects[1].geometry);
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(room.instances)).empty());

        // Une rotation recalculée sur une autre plateforme diffère d'un ulp : acceptée.
        std::vector<rd::LightmapAtlasInstance> nudged = room.instances;
        nudged[1].transform[3].x = std::nextafter(nudged[1].transform[3].x, 0.0f);
        nudged[1].transform[0].x = std::nextafter(1.0f, 2.0f);
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(nudged)).empty());
        // Zéro négatif dans la géométrie : même hachage.
        Shape signedZero = room.floor;
        for (glm::vec3 &p : signedZero.positions)
        {
            if (p.y == 0.0f)
            {
                p.y = -0.0f;
            }
        }
        std::vector<rd::LightmapAtlasInstance> zeros = room.instances;
        zeros[0] = signedZero.instance();
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(zeros)).empty());

        std::vector<rd::LightmapAtlasInstance> moved = room.instances;
        moved[1].transform[3].x += 0.01f;
        const std::string movedWhy = rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(moved));
        CHECK(movedWhy.find("static object 1") != std::string::npos);
        CHECK(movedWhy.find("moved") != std::string::npos);

        Shape edited = room.floor;
        edited.positions[0].x += 0.5f;
        std::vector<rd::LightmapAtlasInstance> changed = room.instances;
        changed[0] = edited.instance();
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(changed)).find("mesh changed") != std::string::npos);
        Shape otherUv = room.floor;
        otherUv.uv2[0].x += 0.01f;
        changed[0] = otherUv.instance();
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(changed)).find("mesh changed") != std::string::npos);

        std::vector<rd::LightmapAtlasInstance> scaled = room.instances;
        scaled[0].lightmapScale = 2.0f;
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(scaled)).find("lightmap scale") != std::string::npos);
        scaled = room.instances;
        scaled[0].resolution = 32;
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(scaled)).find("resolution") != std::string::npos);

        std::vector<rd::LightmapAtlasInstance> fewer = {room.instances[0]};
        CHECK(rd::lightmapFingerprintMismatch(baked, rd::lightmapSceneFingerprint(fewer)).find("2 static objects were baked") !=
              std::string::npos);
        // La cuisson garde l'empreinte de ses instances.
        const rd::LightmapData data = bake(room.input(rd::LightBakeRole::kFull, 0));
        CHECK(rd::lightmapFingerprintMismatch(data.fingerprint, baked).empty());
        CHECK_FALSE(rd::lightmapFingerprintMismatch(data.fingerprint, rd::lightmapSceneFingerprint(moved)).empty());
    }
}
