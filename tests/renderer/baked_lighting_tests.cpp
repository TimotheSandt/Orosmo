// M10 L7 (REN-16) : éclairage précalculé, côté CPU (suite « renderer/baked-lighting », sans GPU). Rôle des lumières dans la
// cuisson et comportement résolu avec ou sans données cuites (resolveShadowBehavior), direct d'une lumière Baked ajouté à la
// grille (directionnelle, ponctuelle, projecteur, rectangle ; caché par un mur ; sondes vides ou dans un objet ignorées), format
// « OGBL » (aller-retour par octets et par fichier, refus propres). La cuisson elle-même et le chargement sont testés sur GPU
// (gi_tests.cpp, suite « renderer/baked-lighting/gpu »).
#include <doctest/doctest.h>

#include <orosmo/core/container.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/shadows.hpp>

#include <glm/gtc/packing.hpp>

#include "support/result_support.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

rd::IrradianceVolumeData validVolume(const rd::IrradianceVolumeDesc &desc)
{
    auto layout = rd::IrradianceVolumeLayout::create(desc);
    REQUIRE(layout.has_value());
    rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(*layout); // rien ne cache rien
    for (float &state : data.state)
    {
        state = rd::kProbeValid;
    }
    return data;
}

rd::ReflectionProbeData reflection(std::uint32_t size, std::uint32_t levels, float value)
{
    rd::ReflectionProbeData probe;
    probe.desc = {.position = {0, 1, 0}, .boxMin = {-2, 0, -2}, .boxMax = {2, 3, 2}, .blendDistance = 0.25f};
    probe.size = size;
    probe.mipLevels = levels;
    for (std::uint32_t i = 0; i < levels; ++i)
    {
        const std::size_t side = std::max(size >> i, 1u);
        probe.levels.emplace_back(side * side * 4, glm::packHalf1x16(value));
    }
    return probe;
}

template <typename R> core::ErrorCode codeOf(const R &result)
{
    return result.has_value() ? core::ErrorCode::kUnknown : result.error().code;
}

} // namespace

TEST_SUITE("renderer/baked-lighting")
{
    TEST_CASE("Light bake roles (Realtime, Mixed, Baked) and the resolved behavior with no baked data, while baking, and loaded")
    {
        using M = rd::LightMobility;
        using S = rd::ShadowMode;
        using St = rd::ShadowStatus;
        using B = rd::BakedLightingState;
        CHECK((rd::lightBakeRole(M::kDynamic, S::kBaked) == rd::LightBakeRole::kNone));
        CHECK((rd::lightBakeRole(M::kDynamic, S::kNone) == rd::LightBakeRole::kNone));
        CHECK((rd::lightBakeRole(M::kStatic, S::kBaked) == rd::LightBakeRole::kFull));
        CHECK((rd::lightBakeRole(M::kStationary, S::kBaked) == rd::LightBakeRole::kFull));
        CHECK((rd::lightBakeRole(M::kStatic, S::kCached) == rd::LightBakeRole::kIndirect));
        CHECK((rd::lightBakeRole(M::kStationary, S::kNone) == rd::LightBakeRole::kIndirect));

        // Sans données cuites : exactement le comportement d'avant (REN-06), toutes les lumières éclairent.
        for (const M mobility : {M::kStatic, M::kStationary, M::kDynamic})
        {
            for (const S mode : {S::kNone, S::kBaked, S::kDynamic, S::kCached})
            {
                const rd::ShadowBehavior before = rd::resolveShadowBehavior(mobility, mode);
                const rd::ShadowBehavior none = rd::resolveShadowBehavior(mobility, mode, B::kNone);
                INFO("mobility ", int(mobility), " mode ", int(mode));
                CHECK(before.lights);
                CHECK(none.lights);
                CHECK(none.status == before.status);
                CHECK(none.realtime == before.realtime);
                CHECK(none.cacheStatic == before.cacheStatic);
            }
        }
        CHECK((rd::resolveShadowBehavior(M::kStatic, S::kBaked).status == St::kBakedFallback));

        // Données chargées : une lumière Baked n'éclaire plus et n'a plus d'ombre ; les autres ne changent pas.
        const rd::ShadowBehavior loaded = rd::resolveShadowBehavior(M::kStatic, S::kBaked, B::kLoaded);
        CHECK_FALSE(loaded.lights);
        CHECK_FALSE(loaded.realtime);
        CHECK((loaded.status == St::kBaked));
        CHECK((rd::resolveShadowBehavior(M::kStationary, S::kBaked, B::kLoaded).status == St::kBaked));
        const rd::ShadowBehavior mixed = rd::resolveShadowBehavior(M::kStatic, S::kCached, B::kLoaded);
        CHECK(mixed.lights);
        CHECK(mixed.realtime);
        CHECK((mixed.status == St::kRealtime));
        const rd::ShadowBehavior invalid = rd::resolveShadowBehavior(M::kDynamic, S::kBaked, B::kLoaded);
        CHECK(invalid.lights); // une lumière mobile ne se cuit pas : repli temps réel
        CHECK((invalid.status == St::kInvalidCombination));

        // Pendant la cuisson : les lumières Dynamic n'éclairent pas les captures ; une Baked les éclaire (repli Cached, sans
        // avertissement : ShadowFeature ne l'écrit qu'en kNone).
        const rd::ShadowBehavior realtimeWhileBaking = rd::resolveShadowBehavior(M::kDynamic, S::kDynamic, B::kBaking);
        CHECK_FALSE(realtimeWhileBaking.lights);
        CHECK_FALSE(realtimeWhileBaking.realtime);
        const rd::ShadowBehavior bakedWhileBaking = rd::resolveShadowBehavior(M::kStatic, S::kBaked, B::kBaking);
        CHECK(bakedWhileBaking.lights);
        CHECK(bakedWhileBaking.realtime);
        CHECK((bakedWhileBaking.status == St::kBakedFallback));
    }

    TEST_CASE("Direct light of a Baked light added to the volume: facing the light the probe gives its irradiance, away from it "
              "nothing; hidden by a wall, empty or inside an object: nothing")
    {
        // Soleil vers le bas, intensité 2 : une surface tournée vers le haut reçoit ≈ 2 (comme mesh.frag : couleur × intensité × n·l).
        rd::IrradianceVolumeData sun = validVolume({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 1.0f});
        rd::addDirectLight(sun, rd::directionalLight({.direction = {0, -1, 0}, .color = {1, 0.5f, 0.25f}, .intensity = 2.0f}));
        const glm::vec3 up = sun.irradiance[0].evaluate({0, 1, 0});
        CHECK(up.r == doctest::Approx(2.0f).epsilon(0.07));
        CHECK(up.g == doctest::Approx(1.0f).epsilon(0.07));
        CHECK(up.b == doctest::Approx(0.5f).epsilon(0.07));
        CHECK(glm::length(sun.irradiance[0].evaluate({0, -1, 0})) < 0.15f); // dos à la lumière (léger rebond des harmoniques)
        const glm::vec3 side = sun.irradiance[0].evaluate(glm::normalize(glm::vec3(1, 1, 0)));
        CHECK(side.r == doctest::Approx(2.0f * std::sqrt(0.5f)).epsilon(0.12)); // n·l = cos 45°

        // Ponctuelle sans atténuation (portée infinie) au-dessus de la sonde (0, 0, 0), à 2 m : irradiance = intensité.
        rd::IrradianceVolumeData point = validVolume({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 1.0f});
        point.state[1] = rd::kProbeInside; // ignorées
        point.state[2] = rd::kProbeEmpty;
        // Sonde 3 : un mur à 0,3 m dans toutes les directions (moments de distance), la lumière est à plus de 2 m.
        for (std::uint32_t t = 0; t < rd::kGiVisibilityTexels * rd::kGiVisibilityTexels; ++t)
        {
            point.visibility[std::size_t{3} * rd::kGiVisibilityTexels * rd::kGiVisibilityTexels + t] = glm::vec2(0.3f, 0.09f);
        }
        rd::Light lamp = rd::pointLight(
            {.position = {0, 2, 0}, .color = glm::vec3(1.0f), .intensity = 1.5f, .range = std::numeric_limits<float>::infinity()});
        rd::addDirectLight(point, lamp);
        CHECK(point.irradiance[0].evaluate({0, 1, 0}).r == doctest::Approx(1.5f).epsilon(0.07));
        CHECK(point.irradiance[1].evaluate({0, 1, 0}).r == 0.0f);
        CHECK(point.irradiance[2].evaluate({0, 1, 0}).r == 0.0f);
        CHECK(point.irradiance[3].evaluate({0, 1, 0}).r == 0.0f);
        // Ambiante : rien (elle est déjà le ciel des captures).
        rd::IrradianceVolumeData ambient = validVolume({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 1.0f});
        rd::addDirectLight(ambient, rd::ambientLight(glm::vec3(1.0f), 1.0f));
        CHECK(ambient.irradiance[0].evaluate({0, 1, 0}).r == 0.0f);

        // Projecteur vers le bas, cône de 30° : la sonde sous lui est éclairée, une sonde hors du cône non.
        rd::IrradianceVolumeData spot = validVolume({.boxMin = {0, 0, 0}, .boxMax = {4, 1, 1}, .spacing = 4.0f});
        rd::addDirectLight(spot, rd::spotLight({.position = {0, 3, 0},
                                                .direction = {0, -1, 0},
                                                .intensity = 1.0f,
                                                .range = std::numeric_limits<float>::infinity(),
                                                .outerAngleDegrees = 30.0f,
                                                .innerAngleDegrees = 25.0f}));
        CHECK(spot.irradiance[spot.layout.probeIndex({0, 0, 0})].evaluate({0, 1, 0}).r == doctest::Approx(1.0f).epsilon(0.07));
        CHECK(spot.irradiance[spot.layout.probeIndex({1, 0, 0})].evaluate({0, 1, 0}).r == 0.0f); // à 53° de l'axe

        // Rectangle de 1 × 1 m à 2 m au-dessus, tourné vers le bas : facteur de forme au centre de la sonde.
        rd::IrradianceVolumeData rect = validVolume({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 1.0f});
        const rd::Light panel = rd::rectLight({.position = {0, 2, 0},
                                               .direction = {0, -1, 0},
                                               .widthAxis = {1, 0, 0},
                                               .width = 1.0f,
                                               .height = 1.0f,
                                               .intensity = 3.0f,
                                               .range = std::numeric_limits<float>::infinity()});
        rd::addDirectLight(rect, panel);
        const float expected = 3.0f * rd::areaLightWindow(panel, {0, 0, 0}) * rd::areaLightFormFactor(panel, {0, 0, 0}, {0, 1, 0});
        CHECK(expected > 0.0f);
        CHECK(rect.irradiance[0].evaluate({0, 1, 0}).r == doctest::Approx(expected).epsilon(0.07));
    }

    TEST_CASE("OGBL baked lighting: round trip through bytes and files; damaged, newer, mixed or empty data refused")
    {
        rd::BakedLighting data;
        data.volume = validVolume({.boxMin = {-1, 0, -1}, .boxMax = {1, 2, 1}, .spacing = 1.0f});
        data.volume->irradiance[5].coefficients[2] = glm::vec3(0.25f, -0.5f, 1.0f);
        data.volume->visibility[33] = glm::vec2(0.4f, 0.2f);
        data.volume->state[7] = rd::kProbeInside;
        data.reflections = {reflection(8, 3, 0.5f), reflection(8, 3, 2.0f)};
        REQUIRE(data.consistent());
        const std::vector<std::byte> bytes = rd::encodeBakedLighting(data);
        auto decoded = rd::decodeBakedLighting(bytes);
        INFO((decoded ? std::string() : decoded.error().message));
        REQUIRE(decoded.has_value());
        REQUIRE(decoded->volume.has_value());
        CHECK(rd::encodeIrradianceVolume(*decoded->volume) == rd::encodeIrradianceVolume(*data.volume));
        REQUIRE(decoded->reflections.size() == 2);
        CHECK(decoded->reflections[1].levels == data.reflections[1].levels);
        CHECK(decoded->reflections[0].desc == data.reflections[0].desc);
        CHECK(rd::encodeBakedLighting(*decoded) == bytes);

        // Sondes de reflet seules (pas de grille).
        rd::BakedLighting reflectionsOnly;
        reflectionsOnly.reflections = {reflection(16, 2, 1.0f)};
        auto back = rd::decodeBakedLighting(rd::encodeBakedLighting(reflectionsOnly));
        REQUIRE(back.has_value());
        CHECK_FALSE(back->volume.has_value());
        CHECK(back->reflections.size() == 1);

        CHECK((codeOf(rd::decodeBakedLighting(std::span(bytes).first(bytes.size() - 3))) == core::ErrorCode::kParse)); // tronqué
        CHECK((codeOf(rd::decodeBakedLighting(std::span(bytes).first(10))) == core::ErrorCode::kParse));
        std::vector<std::byte> wrongTag = bytes;
        wrongTag[3] = std::byte{'X'};
        CHECK((codeOf(rd::decodeBakedLighting(wrongTag)) == core::ErrorCode::kParse));
        std::vector<std::byte> newer = bytes;
        newer[4] = std::byte{3};
        CHECK((codeOf(rd::decodeBakedLighting(newer)) == core::ErrorCode::kVersionMismatch));
        std::vector<std::byte> trailing = bytes;
        trailing.push_back(std::byte{0});
        CHECK((codeOf(rd::decodeBakedLighting(trailing)) == core::ErrorCode::kParse));

        // Version 1 (M10 L7, sans conteneur) : toujours lue, mêmes données ; ses fichiers abîmés sont refusés comme avant.
        const std::vector<std::byte> v1 = rd::encodeBakedLightingV1(data);
        CHECK(v1 != bytes);
        CHECK(static_cast<int>(v1[4]) == 1);
        CHECK(static_cast<int>(bytes[4]) == 2);
        auto old = rd::decodeBakedLighting(v1);
        INFO((old ? std::string() : old.error().message));
        REQUIRE(old.has_value());
        CHECK_FALSE(old->lightmaps.has_value());
        CHECK(rd::encodeBakedLighting(*old) == bytes); // relue puis réécrite : la version 2 des mêmes données
        CHECK(rd::encodeBakedLightingV1(*old) == v1);
        CHECK((codeOf(rd::decodeBakedLighting(std::span(v1).first(v1.size() - 3))) == core::ErrorCode::kParse));
        std::vector<std::byte> v1Trailing = v1;
        v1Trailing.push_back(std::byte{0});
        CHECK((codeOf(rd::decodeBakedLighting(v1Trailing)) == core::ErrorCode::kParse));
        std::vector<std::byte> tooMany = v1;
        tooMany[12] = std::byte{9}; // plus de kMaxReflectionProbes
        CHECK((codeOf(rd::decodeBakedLighting(tooMany)) == core::ErrorCode::kParse));

        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "orosmo_baked_lighting_tests";
        std::filesystem::create_directories(dir);
        REQUIRE(rd::saveBakedLighting(dir / "scene.oglight", data).has_value());
        auto loaded = rd::loadBakedLighting(dir / "scene.oglight");
        REQUIRE(loaded.has_value());
        CHECK(rd::encodeBakedLighting(*loaded) == bytes);
        CHECK((codeOf(rd::loadBakedLighting(dir / "missing.oglight")) == core::ErrorCode::kNotFound));
        CHECK((codeOf(rd::saveBakedLighting(dir / "empty.oglight", rd::BakedLighting{})) == core::ErrorCode::kInvalidArgument));
        rd::BakedLighting mixed = data;
        mixed.reflections.push_back(reflection(16, 3, 1.0f)); // autre taille
        CHECK_FALSE(mixed.consistent());
        CHECK((codeOf(rd::saveBakedLighting(dir / "mixed.oglight", mixed)) == core::ErrorCode::kInvalidArgument));
        std::filesystem::remove_all(dir);
    }

    TEST_CASE("M10-L7c6 OGBL v2: lightmaps round trip (pages, objects, scene fingerprint), same bytes at each write; a wrong CRC, "
              "a truncated file, missing or inconsistent sections are refused; unknown optional sections are skipped")
    {
        rd::BakedLighting data;
        data.volume = validVolume({.boxMin = {-1, 0, -1}, .boxMax = {1, 2, 1}, .spacing = 1.0f});
        data.reflections = {reflection(8, 3, 0.5f)};
        rd::LightmapData lightmaps;
        lightmaps.pageSize = 4;
        lightmaps.pageCount = 3;
        lightmaps.texels.resize(3 * 4 * 4 * 4);
        for (std::size_t i = 0; i < lightmaps.texels.size(); ++i)
        {
            lightmaps.texels[i] = rd::lightmapHalf(static_cast<float>(i) * 0.37f);
        }
        lightmaps.objects = {{.page = 0, .scaleOffset = {0.5f, 0.5f, 0.0f, 0.0f}},
                             {.page = 2, .scaleOffset = {0.25f, 0.25f, 0.5f, 0.75f}},
                             {.page = 1, .scaleOffset = {1.0f, 1.0f, 0.0f, 0.0f}}};
        lightmaps.fingerprint.objects.resize(3);
        for (std::uint32_t i = 0; i < 3; ++i)
        {
            rd::LightmapObjectFingerprint &object = lightmaps.fingerprint.objects[i];
            object.geometry = 0x0123456789abcdefull + i;
            object.vertexCount = 24 + i;
            object.indexCount = 36 * (i + 1);
            object.transform[3] = glm::vec4(1.5f * static_cast<float>(i), -2.0f, 0.25f, 1.0f);
            object.lightmapScale = 1.0f + static_cast<float>(i);
            object.resolution = 16 * i;
        }
        REQUIRE(lightmaps.consistent());
        data.lightmaps = lightmaps;
        REQUIRE(data.consistent());
        CHECK_FALSE(data.empty());

        const std::vector<std::byte> bytes = rd::encodeBakedLighting(data);
        CHECK(rd::encodeBakedLighting(data) == bytes); // écriture déterministe
        const std::string_view magic(reinterpret_cast<const char *>(bytes.data()), 4);
        CHECK(magic == "OGBL");
        auto decoded = rd::decodeBakedLighting(bytes);
        INFO((decoded ? std::string() : decoded.error().message));
        REQUIRE(decoded.has_value());
        REQUIRE(decoded->volume.has_value());
        CHECK(decoded->reflections.size() == 1);
        REQUIRE(decoded->lightmaps.has_value());
        const rd::LightmapData &back = *decoded->lightmaps;
        CHECK(back.pageSize == 4);
        CHECK(back.pageCount == 3);
        CHECK(back.texels == lightmaps.texels);
        REQUIRE(back.objects.size() == 3);
        CHECK(back.objects[1].page == 2);
        CHECK(back.objects[1].scaleOffset == glm::vec4(0.25f, 0.25f, 0.5f, 0.75f));
        REQUIRE(back.fingerprint.objects.size() == 3);
        CHECK(back.fingerprint.objects[2].geometry == 0x0123456789abcdefull + 2);
        CHECK(back.fingerprint.objects[2].vertexCount == 26);
        CHECK(back.fingerprint.objects[2].indexCount == 108);
        CHECK(back.fingerprint.objects[2].transform == lightmaps.fingerprint.objects[2].transform);
        CHECK(back.fingerprint.objects[2].lightmapScale == 3.0f);
        CHECK(back.fingerprint.objects[2].resolution == 32);
        CHECK(rd::lightmapFingerprintMismatch(back.fingerprint, lightmaps.fingerprint).empty());
        CHECK(rd::encodeBakedLighting(*decoded) == bytes);

        // Lightmaps seules : un fichier valable ; la version 1 ne les écrit pas.
        rd::BakedLighting only;
        only.lightmaps = lightmaps;
        CHECK_FALSE(only.empty());
        auto onlyBack = rd::decodeBakedLighting(rd::encodeBakedLighting(only));
        REQUIRE(onlyBack.has_value());
        CHECK_FALSE(onlyBack->volume.has_value());
        CHECK(onlyBack->reflections.empty());
        REQUIRE(onlyBack->lightmaps.has_value());
        CHECK(onlyBack->lightmaps->texels == lightmaps.texels);
        auto v1 = rd::decodeBakedLighting(rd::encodeBakedLightingV1(data));
        REQUIRE(v1.has_value());
        CHECK_FALSE(v1->lightmaps.has_value());

        // Un octet abîmé n'importe où (en-tête, table, sections) : CRC faux, refusé ; jamais de données fausses.
        std::size_t refused = 0;
        for (std::size_t at = 8; at < bytes.size(); at += 37)
        {
            std::vector<std::byte> damaged = bytes;
            damaged[at] ^= std::byte{0x40};
            const auto result = rd::decodeBakedLighting(damaged);
            if (result)
            {
                // Seuls les octets de remplissage entre deux sections (hors CRC) peuvent changer sans effet.
                CHECK(rd::encodeBakedLighting(*result) == bytes);
            }
            else
            {
                ++refused;
                CHECK((result.error().code == core::ErrorCode::kParse || result.error().code == core::ErrorCode::kVersionMismatch ||
                       result.error().code == core::ErrorCode::kUnsupported));
            }
        }
        CHECK(refused > bytes.size() / 37 * 9 / 10);
        std::vector<std::byte> badPage = bytes;
        badPage[bytes.size() / 2] ^= std::byte{1}; // dans les sections
        CHECK((codeOf(rd::decodeBakedLighting(badPage)) == core::ErrorCode::kParse));
        CHECK((codeOf(rd::decodeBakedLighting(std::span(bytes).first(bytes.size() - 16))) == core::ErrorCode::kParse)); // tronqué
        CHECK((codeOf(rd::decodeBakedLighting(std::span(bytes).first(40))) == core::ErrorCode::kParse));
        std::vector<std::byte> longer = bytes;
        longer.resize(bytes.size() + 16, std::byte{0});
        CHECK((codeOf(rd::decodeBakedLighting(longer)) == core::ErrorCode::kParse));

        // Fichiers faits à la main avec le même conteneur : sections manquantes, incohérentes, inconnues.
        const core::ContainerInfo info{.magic = {'O', 'G', 'B', 'L', 2, 0, 0, 0}, .formatVersion = 2, .minReader = 2, .kind = 0};
        core::ContainerReadOptions options;
        std::copy(std::begin(info.magic), std::end(info.magic), std::begin(options.magic));
        options.readerVersion = 2;
        const core::ContainerReader reader = tests::valueOf(core::ContainerReader::open(bytes, options, "test"));
        REQUIRE(reader.sections().size() == 7); // OGIV, OGIR, 3 LMPG, LMOB, SCNH
        CHECK(reader.sections()[0].tag == core::fourcc("OGIV"));
        CHECK(reader.sections()[1].tag == core::fourcc("OGIR"));
        CHECK(reader.sections()[2].tag == core::fourcc("LMPG"));
        CHECK(reader.sections()[5].tag == core::fourcc("LMOB"));
        CHECK(reader.sections()[6].tag == core::fourcc("SCNH"));
        CHECK(reader.find(core::fourcc("LMDR")) == nullptr); // réservée, pas écrite
        // Copie du fichier, avec `edit(tag, octets)` : faux pour retirer la section ; `extra` ajoutée à la fin.
        struct Extra
        {
            std::uint32_t tag;
            std::uint32_t flags;
        };
        const auto rebuildAs = [&](const core::ContainerInfo &header, const auto &edit, std::optional<Extra> extra)
        {
            core::ContainerWriter writer(header);
            for (const core::SectionView &section : reader.sections())
            {
                std::vector<std::byte> content(section.data.begin(), section.data.end());
                if (edit(section.tag, content))
                {
                    writer.add(section.tag, content, section.flags);
                }
            }
            if (extra)
            {
                const std::array<std::byte, 5> payload{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}};
                writer.add(extra->tag, payload, extra->flags);
            }
            return tests::valueOf(writer.finish());
        };
        const auto rebuild = [&](const auto &edit, std::optional<Extra> extra = std::nullopt) { return rebuildAs(info, edit, extra); };
        const auto keep = [](std::uint32_t, std::vector<std::byte> &) { return true; };
        CHECK(rebuild(keep) == bytes);
        // Section optionnelle inconnue (ex. « LMDR » d'un moteur plus récent) : ignorée, mêmes données.
        auto withOptional = rd::decodeBakedLighting(rebuild(keep, Extra{core::fourcc("LMDR"), core::kSectionOptional}));
        INFO((withOptional ? std::string() : withOptional.error().message));
        REQUIRE(withOptional.has_value());
        CHECK(rd::encodeBakedLighting(*withOptional) == bytes);
        // Section obligatoire inconnue : refusée.
        CHECK((codeOf(rd::decodeBakedLighting(rebuild(keep, Extra{core::fourcc("XXXX"), 0}))) == core::ErrorCode::kUnsupported));
        // Fichier d'un moteur plus récent (minReader 3) : kVersionMismatch.
        const core::ContainerInfo future{.magic = {'O', 'G', 'B', 'L', 2, 0, 0, 0}, .formatVersion = 3, .minReader = 3, .kind = 0};
        CHECK((codeOf(rd::decodeBakedLighting(rebuildAs(future, keep, std::nullopt))) == core::ErrorCode::kVersionMismatch));
        // Pages sans empreinte, sans objets, ou objets sans pages : refusés.
        for (const std::uint32_t tag : {core::fourcc("SCNH"), core::fourcc("LMOB"), core::fourcc("LMPG")})
        {
            const auto without = rebuild([tag](std::uint32_t t, std::vector<std::byte> &) { return t != tag; });
            CAPTURE(tag);
            CHECK((codeOf(rd::decodeBakedLighting(without)) == core::ErrorCode::kParse));
        }
        // Sans aucune des trois : un fichier de sondes, valable.
        auto probesOnly = rd::decodeBakedLighting(
            rebuild([](std::uint32_t t, std::vector<std::byte> &) { return t == core::fourcc("OGIV") || t == core::fourcc("OGIR"); }));
        REQUIRE(probesOnly.has_value());
        CHECK_FALSE(probesOnly->lightmaps.has_value());
        // Objet sur une page qui n'existe pas ; empreinte d'un autre nombre d'objets ; format de page inconnu ; page d'une autre taille.
        CHECK((codeOf(rd::decodeBakedLighting(rebuild(
                   [](std::uint32_t t, std::vector<std::byte> &content)
                   {
                       if (t == core::fourcc("LMOB"))
                       {
                           content[4] = std::byte{3}; // page du premier objet
                       }
                       return true;
                   }))) == core::ErrorCode::kParse));
        CHECK((codeOf(rd::decodeBakedLighting(rebuild(
                   [](std::uint32_t t, std::vector<std::byte> &content)
                   {
                       if (t == core::fourcc("SCNH"))
                       {
                           content[0] = std::byte{2};
                           content.resize(4 + 2 * 88);
                       }
                       return true;
                   }))) == core::ErrorCode::kParse));
        CHECK((codeOf(rd::decodeBakedLighting(rebuild(
                   [](std::uint32_t t, std::vector<std::byte> &content)
                   {
                       if (t == core::fourcc("LMPG"))
                       {
                           content[4] = std::byte{7}; // format
                       }
                       return true;
                   }))) == core::ErrorCode::kUnsupported));
        bool first = true;
        CHECK((codeOf(rd::decodeBakedLighting(rebuild(
                   [&first](std::uint32_t t, std::vector<std::byte> &content)
                   {
                       if (t == core::fourcc("LMPG") && !first)
                       {
                           content[0] = std::byte{2};
                           content.resize(8 + 2 * 2 * 4 * 2);
                       }
                       first = first && t != core::fourcc("LMPG");
                       return true;
                   }))) == core::ErrorCode::kParse));

        // Fichier : écrit, relu, mêmes octets ; des lightmaps incohérentes ne s'écrivent pas.
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "orosmo_baked_lighting_v2_tests";
        std::filesystem::create_directories(dir);
        REQUIRE(rd::saveBakedLighting(dir / "scene.oglight", data).has_value());
        auto loaded = rd::loadBakedLighting(dir / "scene.oglight");
        REQUIRE(loaded.has_value());
        CHECK(rd::encodeBakedLighting(*loaded) == bytes);
        rd::BakedLighting broken = data;
        broken.lightmaps->objects.pop_back();
        CHECK_FALSE(broken.consistent());
        CHECK((codeOf(rd::saveBakedLighting(dir / "broken.oglight", broken)) == core::ErrorCode::kInvalidArgument));
        std::filesystem::remove_all(dir);
    }

    // M10 L7d : keyframed bake (lumière sur un chemin connu) : keyframes voisines de t, noms des fichiers, blend.
    TEST_CASE("M10-L7d keyframe blend: neighbours of t, clamped, back and forth the same; keyframe files named from the scene's file")
    {
        auto same = [](const rd::KeyframeBlend &b, std::uint32_t first, float weight)
        { return b.first == first && b.second == first + 1 && b.weight == doctest::Approx(weight); };
        CHECK(same(rd::keyframeBlend(0.0f, 2), 0, 0.0f));
        CHECK(same(rd::keyframeBlend(1.0f, 2), 0, 1.0f));
        CHECK(same(rd::keyframeBlend(0.25f, 2), 0, 0.25f));
        CHECK(same(rd::keyframeBlend(0.5f, 3), 1, 0.0f)); // exactement la keyframe du milieu
        CHECK(rd::keyframeBlend(0.5f, 3).weight == 0.0f);
        CHECK(same(rd::keyframeBlend(0.75f, 3), 1, 0.5f));
        CHECK(same(rd::keyframeBlend(1.0f, 5), 3, 1.0f));
        CHECK(same(rd::keyframeBlend(-2.0f, 5), 0, 0.0f));
        CHECK(same(rd::keyframeBlend(7.0f, 5), 3, 1.0f));
        CHECK(same(rd::keyframeBlend(std::numeric_limits<float>::quiet_NaN(), 5), 0, 0.0f));
        const rd::KeyframeBlend none = rd::keyframeBlend(0.5f, 1);
        CHECK((none.first == 0 && none.second == 0 && none.weight == 0.0f));
        CHECK(rd::keyframeBlend(0.5f, rd::kMaxBakedKeyframes + 1).second == 0);
        // Aller-retour : même t, même blend (aucun état).
        const rd::KeyframeBlend going = rd::keyframeBlend(0.3f, 4);
        (void)rd::keyframeBlend(0.9f, 4);
        const rd::KeyframeBlend back = rd::keyframeBlend(0.3f, 4);
        CHECK((going.first == back.first && going.weight == back.weight));

        CHECK(rd::bakedKeyframePath("lighting/room.oglight", 0) == std::filesystem::path("lighting/room.k0.oglight"));
        CHECK(rd::bakedKeyframePath("room.oglight", 12) == std::filesystem::path("room.k12.oglight"));
        CHECK(rd::bakedKeyframePath("room", 2) == std::filesystem::path("room.k2"));
    }

    TEST_CASE("M10-L7d blend of two keyframes: exact keyframe at 0 and 1, the mean at 0.5, geometry of the nearest; other scenes "
              "refused; keyframe files loaded together, a missing one named")
    {
        rd::BakedLighting a;
        a.volume = validVolume({.boxMin = {-1, 0, -1}, .boxMax = {1, 2, 1}, .spacing = 1.0f});
        rd::BakedLighting b = a; // copie entière (GCC 13 voyait un faux « maybe-uninitialized » sur b.volume = a.volume)
        for (std::size_t p = 0; p < a.volume->irradiance.size(); ++p)
        {
            a.volume->irradiance[p].coefficients[0] = glm::vec3(0.2f, 0.4f, 0.6f) * static_cast<float>(p + 1);
            b.volume->irradiance[p].coefficients[0] = glm::vec3(1.0f, 0.0f, 0.5f);
            b.volume->irradiance[p].coefficients[3] = glm::vec3(-0.5f);
        }
        b.volume->visibility[3] = glm::vec2(0.5f, 0.25f); // une autre géométrie, pour voir laquelle est gardée
        a.reflections = {reflection(8, 2, 1.0f)};
        b.reflections = {reflection(8, 2, 3.0f)};
        REQUIRE(rd::compatibleBakedLighting(a, b));

        rd::BakedLighting out;
        REQUIRE(rd::blendBakedLighting(a, b, 0.0f, out).has_value());
        CHECK(rd::encodeBakedLighting(out) == rd::encodeBakedLighting(a));
        REQUIRE(rd::blendBakedLighting(a, b, 1.0f, out).has_value());
        CHECK(rd::encodeBakedLighting(out) == rd::encodeBakedLighting(b));
        REQUIRE(rd::blendBakedLighting(a, b, 0.5f, out).has_value());
        REQUIRE(out.volume.has_value());
        for (std::size_t p = 0; p < out.volume->irradiance.size(); ++p)
        {
            const glm::vec3 mean0 = (a.volume->irradiance[p].coefficients[0] + b.volume->irradiance[p].coefficients[0]) * 0.5f;
            CHECK(out.volume->irradiance[p].coefficients[0].x == doctest::Approx(mean0.x));
            CHECK(out.volume->irradiance[p].coefficients[0].z == doctest::Approx(mean0.z));
            CHECK(out.volume->irradiance[p].coefficients[3].y == doctest::Approx(-0.25f));
        }
        CHECK(out.volume->visibility == b.volume->visibility); // 0,5 : la seconde est la plus proche
        CHECK(glm::unpackHalf1x16(out.reflections[0].levels[1][5]) == doctest::Approx(2.0f));
        REQUIRE(rd::blendBakedLighting(a, b, 0.25f, out).has_value());
        CHECK(out.volume->visibility == a.volume->visibility);
        CHECK(glm::unpackHalf1x16(out.reflections[0].levels[0][0]) == doctest::Approx(1.5f));
        // Bornes : hors de [0, 1] ou NaN, la keyframe la plus proche.
        REQUIRE(rd::blendBakedLighting(a, b, 4.0f, out).has_value());
        CHECK(rd::encodeBakedLighting(out) == rd::encodeBakedLighting(b));
        REQUIRE(rd::blendBakedLighting(a, b, std::numeric_limits<float>::quiet_NaN(), out).has_value());
        CHECK(rd::encodeBakedLighting(out) == rd::encodeBakedLighting(a));

        // Autre scène : autre grille, autres sondes de reflet, grille absente.
        rd::BakedLighting other = b;
        other.volume = validVolume({.boxMin = {-1, 0, -1}, .boxMax = {1, 2, 1}, .spacing = 0.5f});
        CHECK_FALSE(rd::compatibleBakedLighting(a, other));
        CHECK((codeOf(rd::blendBakedLighting(a, other, 0.5f, out)) == core::ErrorCode::kInvalidArgument));
        other = b;
        other.reflections[0].desc.position.x = 0.5f;
        CHECK_FALSE(rd::compatibleBakedLighting(a, other));
        other = b;
        other.volume.reset();
        CHECK_FALSE(rd::compatibleBakedLighting(a, other));

        // Fichiers des keyframes : tous lus, compatibles ; un manquant est nommé.
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "orosmo_baked_keyframes_tests";
        std::filesystem::create_directories(dir);
        const std::filesystem::path file = dir / "room.oglight";
        REQUIRE(rd::saveBakedLighting(rd::bakedKeyframePath(file, 0), a).has_value());
        REQUIRE(rd::saveBakedLighting(rd::bakedKeyframePath(file, 1), b).has_value());
        auto two = rd::loadBakedLightingKeyframes(file, 2);
        INFO((two ? std::string() : two.error().message));
        REQUIRE(two.has_value());
        REQUIRE(two->size() == 2);
        CHECK(rd::encodeBakedLighting((*two)[1]) == rd::encodeBakedLighting(b));
        auto three = rd::loadBakedLightingKeyframes(file, 3);
        REQUIRE_FALSE(three.has_value());
        CHECK((three.error().code == core::ErrorCode::kNotFound));
        CHECK(three.error().message.find("room.k2.oglight") != std::string::npos);
        CHECK((codeOf(rd::loadBakedLightingKeyframes(file, 1)) == core::ErrorCode::kInvalidArgument));
        REQUIRE(rd::saveBakedLighting(rd::bakedKeyframePath(file, 2), other).has_value()); // sans grille : autre scène
        CHECK((codeOf(rd::loadBakedLightingKeyframes(file, 3)) == core::ErrorCode::kInvalidArgument));
        std::filesystem::remove_all(dir);
    }
}
