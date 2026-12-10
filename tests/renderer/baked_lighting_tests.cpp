// M10 L7 (REN-16) : éclairage précalculé, côté CPU (suite « renderer/baked-lighting », sans GPU). Rôle des lumières dans la
// cuisson et comportement résolu avec ou sans données cuites (resolveShadowBehavior), direct d'une lumière Baked ajouté à la
// grille (directionnelle, ponctuelle, projecteur, rectangle ; caché par un mur ; sondes vides ou dans un objet ignorées), format
// « OGBL » (aller-retour par octets et par fichier, refus propres). La cuisson elle-même et le chargement sont testés sur GPU
// (gi_tests.cpp, suite « renderer/baked-lighting/gpu »).
#include <doctest/doctest.h>

#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/shadows.hpp>

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <filesystem>
#include <limits>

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

template <typename R> core::ErrorCode codeOf(const R &result) { return result.has_value() ? core::ErrorCode::kUnknown : result.error().code; }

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
        rd::Light lamp = rd::pointLight({.position = {0, 2, 0}, .color = glm::vec3(1.0f), .intensity = 1.5f,
                                         .range = std::numeric_limits<float>::infinity()});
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
        rd::addDirectLight(spot, rd::spotLight({.position = {0, 3, 0}, .direction = {0, -1, 0}, .intensity = 1.0f,
                                                .range = std::numeric_limits<float>::infinity(), .outerAngleDegrees = 30.0f,
                                                .innerAngleDegrees = 25.0f}));
        CHECK(spot.irradiance[spot.layout.probeIndex({0, 0, 0})].evaluate({0, 1, 0}).r == doctest::Approx(1.0f).epsilon(0.07));
        CHECK(spot.irradiance[spot.layout.probeIndex({1, 0, 0})].evaluate({0, 1, 0}).r == 0.0f); // à 53° de l'axe

        // Rectangle de 1 × 1 m à 2 m au-dessus, tourné vers le bas : facteur de forme au centre de la sonde.
        rd::IrradianceVolumeData rect = validVolume({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 1.0f});
        const rd::Light panel = rd::rectLight({.position = {0, 2, 0}, .direction = {0, -1, 0}, .widthAxis = {1, 0, 0}, .width = 1.0f,
                                               .height = 1.0f, .intensity = 3.0f, .range = std::numeric_limits<float>::infinity()});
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
        newer[4] = std::byte{2};
        CHECK((codeOf(rd::decodeBakedLighting(newer)) == core::ErrorCode::kVersionMismatch));
        std::vector<std::byte> trailing = bytes;
        trailing.push_back(std::byte{0});
        CHECK((codeOf(rd::decodeBakedLighting(trailing)) == core::ErrorCode::kParse));
        std::vector<std::byte> tooMany = bytes;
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
}
