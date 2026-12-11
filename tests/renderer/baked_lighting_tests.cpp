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
#include <string>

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
        rd::BakedLighting a, b;
        a.volume = validVolume({.boxMin = {-1, 0, -1}, .boxMax = {1, 2, 1}, .spacing = 1.0f});
        b.volume = a.volume;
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
