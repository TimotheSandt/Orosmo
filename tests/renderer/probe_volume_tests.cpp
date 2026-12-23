// M10 L6 (REN-15) : données de l'éclairage global par sondes, côté CPU (suite « renderer/probe-volume », sans GPU). Placement
// déterministe de la grille, indexation, faces de capture, projection d'un environnement connu (harmoniques sphériques et
// moments de distance), poids de Chebyshev, interpolation, hystérésis, sérialisation aller-retour, sondes de reflet.
#include <doctest/doctest.h>

#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/probe_volume.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <random>

namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

bool close(const glm::vec3 &a, const glm::vec3 &b, float tolerance)
{
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
}

rd::IrradianceVolumeLayout layoutOf(const rd::IrradianceVolumeDesc &desc)
{
    auto layout = rd::IrradianceVolumeLayout::create(desc);
    REQUIRE(layout.has_value());
    return *layout;
}

// Capture uniforme : chaque texel touche une surface de radiance `radiance` à la distance `distance` (0 : rien touché).
rd::ProbeCapture uniformCapture(std::uint32_t size, const glm::vec3 &radiance, float distance)
{
    rd::ProbeCapture c;
    c.size = size;
    for (auto &face : c.faces)
    {
        face.assign(std::size_t{size} * size, glm::vec4(radiance, distance));
    }
    return c;
}

// Volume valide partout : irradiance uniforme `value`, rien ne cache rien.
rd::IrradianceVolumeData filled(const rd::IrradianceVolumeLayout &layout, const glm::vec3 &value)
{
    rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(layout);
    for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
    {
        data.irradiance[p] = rd::ShIrradiance::uniform(value);
        data.state[p] = rd::kProbeValid;
    }
    return data;
}

} // namespace

TEST_SUITE("renderer/probe-volume")
{
    TEST_CASE("Irradiance volume layout: deterministic placement from the box and the spacing, indexing, refusals")
    {
        const rd::IrradianceVolumeLayout layout = layoutOf({.boxMin = {-5, 0, -2}, .boxMax = {5, 3, 2}, .spacing = 2.5f});
        CHECK(layout.counts() == glm::uvec3(5, 3, 3)); // 10 / 2,5 = 4 cellules ; 3 / 2,5 -> 2 ; 4 / 2,5 -> 2
        CHECK(layout.probeCount() == 45);
        CHECK(close(layout.cellSize(), {2.5f, 1.5f, 2.0f}, 1e-6f));
        CHECK(close(layout.probePosition(0), {-5, 0, -2}, 1e-6f));
        CHECK(close(layout.probePosition(layout.probeCount() - 1), {5, 3, 2}, 1e-5f));
        for (std::uint32_t i = 0; i < layout.probeCount(); ++i)
        {
            CHECK(layout.probeIndex(layout.probeCoords(i)) == i);
        }
        CHECK(layout.probeIndex({1, 2, 1}) == 1 + 5 * (2 + 3 * 1));
        CHECK(close(layout.probePosition(layout.probeIndex({1, 2, 1})), {-2.5f, 3.0f, 0.0f}, 1e-5f));
        // Même entrée, même grille (règle 9).
        CHECK(layoutOf({.boxMin = {-5, 0, -2}, .boxMax = {5, 3, 2}, .spacing = 2.5f}) == layout);
        // Une boîte plus petite que l'espacement garde deux sondes par axe.
        CHECK(layoutOf({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 5.0f}).counts() == glm::uvec3(2, 2, 2));
        // Poids : 1 dans la boîte, 0 à une demi-cellule (la plus petite, 1,5 m) au-delà.
        CHECK(layout.blendWeight({0, 1, 0}) == doctest::Approx(1.0f));
        CHECK(layout.blendWeight({5.375f, 1, 0}) == doctest::Approx(0.5f));
        CHECK(layout.blendWeight({6.0f, 1, 0}) == doctest::Approx(0.0f));
        // Atlas de visibilité : 45 tuiles de 10 texels sur une ligne.
        CHECK(layout.visibilityAtlasSize() == glm::uvec2(450, 10));
        CHECK(layout.visibilityTileOrigin(3) == glm::uvec2(30, 0));

        CHECK_FALSE(rd::IrradianceVolumeLayout::create({.boxMin = {0, 0, 0}, .boxMax = {0, 1, 1}, .spacing = 1.0f}).has_value());
        CHECK_FALSE(rd::IrradianceVolumeLayout::create({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 0.0f}).has_value());
        CHECK_FALSE(rd::IrradianceVolumeLayout::create({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = NAN}).has_value());
        auto tooMany = rd::IrradianceVolumeLayout::create({.boxMin = {0, 0, 0}, .boxMax = {100, 100, 100}, .spacing = 1.0f});
        REQUIRE_FALSE(tooMany.has_value());
        CHECK((tooMany.error().code == core::ErrorCode::kOutOfRange));
    }

    TEST_CASE("Probe captures: octahedral round trip, face directions agree with the face view-projection, solid angles sum to 4 pi")
    {
        for (const glm::vec3 d :
             {glm::vec3(1, 0, 0), glm::vec3(0, -1, 0), glm::normalize(glm::vec3(1, 2, -3)), glm::normalize(glm::vec3(-0.2f, 0.1f, -1))})
        {
            CHECK(close(rd::giOctDecode(rd::giOctEncode(d)), d, 1e-5f));
        }
        constexpr std::uint32_t kSize = 8;
        const glm::mat4 projection = rd::captureProjection(0.05f);
        const glm::vec3 probe(1.0f, 2.0f, 3.0f);
        float total = 0.0f;
        for (std::uint32_t face = 0; face < rd::kCaptureFaces; ++face)
        {
            for (std::uint32_t y = 0; y < kSize; ++y)
            {
                for (std::uint32_t x = 0; x < kSize; ++x)
                {
                    total += rd::captureTexelSolidAngle(x, y, kSize);
                    // Le point dans la direction du texel se projette au centre de ce texel (ligne 0 en haut, A26).
                    const glm::vec3 d = rd::captureTexelDirection(face, x, y, kSize);
                    const glm::vec4 clip = projection * rd::captureFaceView(face, probe) * glm::vec4(probe + 3.0f * d, 1.0f);
                    REQUIRE(clip.w > 0.0f);
                    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
                    CHECK(ndc.x * 0.5f * kSize + 0.5f * kSize == doctest::Approx(x + 0.5f).epsilon(1e-4));
                    CHECK((1.0f - ndc.y) * 0.5f * kSize == doctest::Approx(y + 0.5f).epsilon(1e-4));
                    // Reverse-Z : near / distance le long de l'axe de la face.
                    CHECK(ndc.z == doctest::Approx(0.05f / (3.0f * glm::dot(d, rd::captureFaceForward(face)))).epsilon(1e-4));
                }
            }
        }
        CHECK(total == doctest::Approx(4.0f * std::numbers::pi_v<float>).epsilon(0.01));
    }

    TEST_CASE("Probe projection: a uniform sky gives that irradiance; a known half-red environment matches the IBL projection; moments")
    {
        const float maxDistance = 4.0f;
        // Ciel uniforme vu partout : irradiance / π = radiance, pour toute normale ; moments à la distance maximale.
        const rd::ProbeProjection sky = rd::projectProbeCapture(
            uniformCapture(8, glm::vec3(0), 0.0f), [](const glm::vec3 &) { return glm::vec3(0.5f, 1, 2); }, maxDistance);
        for (const glm::vec3 n : {glm::vec3(0, 1, 0), glm::vec3(-1, 0, 0), glm::normalize(glm::vec3(1, -1, 1))})
        {
            CHECK(close(sky.irradiance.evaluate(n), {0.5f, 1, 2}, 1e-3f));
        }
        CHECK(sky.visibility[0].x == doctest::Approx(maxDistance));
        CHECK(sky.visibility[27].y == doctest::Approx(maxDistance * maxDistance));
        CHECK(sky.backfaceFraction == doctest::Approx(0.0f));

        // Murs rouges du côté +X à 1 m, blancs ailleurs à 3 m : même irradiance que la projection équirectangulaire de l'IBL.
        rd::ProbeCapture walls;
        walls.size = 16;
        rd::EquirectImage reference;
        reference.width = 128;
        reference.height = 64;
        reference.texels.resize(std::size_t{reference.width} * reference.height);
        for (std::uint32_t y = 0; y < reference.height; ++y)
        {
            for (std::uint32_t x = 0; x < reference.width; ++x)
            {
                const glm::vec3 d = rd::equirectDirection({(x + 0.5f) / reference.width, (y + 0.5f) / reference.height});
                reference.texels[std::size_t{y} * reference.width + x] = d.x > 0.0f ? glm::vec3(1, 0, 0) : glm::vec3(1);
            }
        }
        for (std::uint32_t face = 0; face < rd::kCaptureFaces; ++face)
        {
            walls.faces[face].resize(std::size_t{walls.size} * walls.size);
            for (std::uint32_t y = 0; y < walls.size; ++y)
            {
                for (std::uint32_t x = 0; x < walls.size; ++x)
                {
                    const glm::vec3 d = rd::captureTexelDirection(face, x, y, walls.size);
                    walls.faces[face][std::size_t{y} * walls.size + x] = d.x > 0.0f ? glm::vec4(1, 0, 0, 1.0f) : glm::vec4(1, 1, 1, 3.0f);
                }
            }
        }
        const rd::ProbeProjection projected = rd::projectProbeCapture(walls, {}, maxDistance);
        auto expected = rd::projectEquirect(reference);
        REQUIRE(expected.has_value());
        for (const glm::vec3 n : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0)})
        {
            INFO("n = " << n.x << ", " << n.y << ", " << n.z);
            CHECK(close(projected.irradiance.evaluate(n), expected->evaluate(n), 0.03f));
        }
        // Vers +X, la surface rouge reçoit surtout du rouge ; vers -X, du blanc.
        CHECK(projected.irradiance.evaluate({1, 0, 0}).g < 0.3f);
        CHECK(projected.irradiance.evaluate({-1, 0, 0}).g > 0.8f);
        // Moments : 1 m vers +X, 3 m vers -X (lobe étroit) ; variance faible loin du bord.
        rd::IrradianceVolumeData one =
            rd::IrradianceVolumeData::empty(layoutOf({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 1.0f}));
        rd::blendProbe(one, 0, projected, 0.9f);
        CHECK(one.state[0] == rd::kProbeValid);
        CHECK(rd::sampleVisibility(one, 0, {1, 0, 0}).x == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(rd::sampleVisibility(one, 0, {-1, 0, 0}).x == doctest::Approx(3.0f).epsilon(0.05));
        CHECK(rd::sampleVisibility(one, 0, glm::normalize(glm::vec3(-1, 0.5f, 0.5f))).x == doctest::Approx(3.0f).epsilon(0.05));

        // Faces arrière : sonde dans un objet.
        const rd::ProbeProjection inside = rd::projectProbeCapture(uniformCapture(8, glm::vec3(1), -0.5f), {}, maxDistance);
        CHECK(inside.backfaceFraction == doctest::Approx(1.0f));
        CHECK(close(inside.irradiance.evaluate({0, 1, 0}), glm::vec3(0), 1e-6f));
        rd::blendProbe(one, 1, inside, 0.9f);
        CHECK(one.state[1] == rd::kProbeInside);
    }

    TEST_CASE("Chebyshev visibility: visible up to the mean distance, falls off behind it")
    {
        CHECK(rd::chebyshevVisibility({2.0f, 4.0f}, 1.5f) == doctest::Approx(1.0f));
        CHECK(rd::chebyshevVisibility({2.0f, 4.0f}, 2.0f) == doctest::Approx(1.0f));
        CHECK(rd::chebyshevVisibility({2.0f, 4.0f}, 2.5f) == doctest::Approx(0.0f)); // variance nulle : caché
        // Variance 0,25 (écart type 0,5) : un peu derrière, en partie visible.
        const float behind = rd::chebyshevVisibility({2.0f, 4.25f}, 2.5f);
        CHECK(behind == doctest::Approx(0.125f)); // (0,25 / 0,5)³
        CHECK(rd::chebyshevVisibility({2.0f, 4.25f}, 4.0f) < 0.01f);
    }

    TEST_CASE("Volume sampling: trilinear inside, fades outside the box, ignores empty probes, a wall hides the probe behind it")
    {
        const rd::IrradianceVolumeLayout layout = layoutOf({.boxMin = {0, 0, 0}, .boxMax = {2, 2, 2}, .spacing = 1.0f});
        rd::IrradianceVolumeData data = filled(layout, glm::vec3(0.4f, 0.5f, 0.6f));
        const glm::vec3 up(0, 1, 0);
        rd::VolumeSample s = rd::sampleIrradianceVolume(data, {0.7f, 0.4f, 1.3f}, up, up, 0.1f, 0.1f);
        CHECK(s.weight == doctest::Approx(1.0f));
        CHECK(close(s.irradiance, {0.4f, 0.5f, 0.6f}, 1e-4f));
        CHECK(rd::sampleIrradianceVolume(data, {5, 5, 5}, up, up, 0.1f, 0.1f).weight == 0.0f);
        CHECK(rd::sampleIrradianceVolume(data, {2.25f, 1, 1}, up, up, 0.0f, 0.0f).weight == doctest::Approx(0.5f));
        // Point exactement sur une sonde, sans décalage : pas de normalize(vec3(0)), donc pas de NaN (même garde dans gi.glsl).
        s = rd::sampleIrradianceVolume(data, {1.0f, 1.0f, 1.0f}, up, up, 0.0f, 0.0f);
        CHECK(std::isfinite(s.irradiance.x));
        CHECK(std::isfinite(s.irradiance.y));
        CHECK(std::isfinite(s.irradiance.z));
        CHECK(close(s.irradiance, {0.4f, 0.5f, 0.6f}, 1e-4f));

        // Gradient en x : sondes x = 0 à 0, x = 1 à 1, x = 2 à 2 : au point x = 0,25 (pas de décalage), 0,25.
        for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
        {
            data.irradiance[p] = rd::ShIrradiance::uniform(glm::vec3(static_cast<float>(layout.probeCoords(p).x)));
        }
        const glm::vec3 side(0, 0, 1);
        s = rd::sampleIrradianceVolume(data, {0.25f, 1.0f, 1.0f}, side, side, 0.0f, 0.0f);
        CHECK(s.irradiance.x == doctest::Approx(0.25f).epsilon(0.02));
        // Une sonde vide ne compte pas : le point prend la valeur des sondes x = 1.
        for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
        {
            if (layout.probeCoords(p).x == 0)
            {
                data.state[p] = rd::kProbeEmpty;
            }
        }
        s = rd::sampleIrradianceVolume(data, {0.25f, 1.0f, 1.0f}, side, side, 0.0f, 0.0f);
        CHECK(s.irradiance.x == doctest::Approx(1.0f).epsilon(0.01));

        // Mur en x = 0,5 : les sondes x = 0 sont rouges et voient le mur à 0,5 m vers +X ; les sondes x = 1 sont noires. Un point à
        // x = 0,7 (côté sombre, normale -X vers le mur) ne reçoit presque rien du rouge.
        data = filled(layout, glm::vec3(0.0f));
        for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
        {
            if (layout.probeCoords(p).x == 0)
            {
                data.irradiance[p] = rd::ShIrradiance::uniform({1, 0, 0});
                for (std::uint32_t t = 0; t < rd::kGiVisibilityTexels * rd::kGiVisibilityTexels; ++t)
                {
                    data.visibility[std::size_t{p} * rd::kGiVisibilityTexels * rd::kGiVisibilityTexels + t] = glm::vec2(0.5f, 0.25f);
                }
            }
        }
        const glm::vec3 towardWall(-1, 0, 0);
        const rd::VolumeSample hidden = rd::sampleIrradianceVolume(data, {0.7f, 1.0f, 1.0f}, towardWall, towardWall, 0.05f, 0.05f);
        CHECK(hidden.irradiance.r < 0.03f);
        // Sans le mur (moments à la distance maximale), le même point reçoit une bonne part de rouge.
        data = filled(layout, glm::vec3(0.0f));
        for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
        {
            if (layout.probeCoords(p).x == 0)
            {
                data.irradiance[p] = rd::ShIrradiance::uniform({1, 0, 0});
            }
        }
        const rd::VolumeSample open = rd::sampleIrradianceVolume(data, {0.7f, 1.0f, 1.0f}, towardWall, towardWall, 0.05f, 0.05f);
        CHECK(open.irradiance.r > 0.2f);
    }

    TEST_CASE("Hysteresis: the first capture is taken as is, later ones blend with the history")
    {
        const rd::IrradianceVolumeLayout layout = layoutOf({.boxMin = {0, 0, 0}, .boxMax = {1, 1, 1}, .spacing = 1.0f});
        rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(layout);
        auto sky = [](float v) { return [v](const glm::vec3 &) { return glm::vec3(v); }; };
        rd::blendProbe(data, 2, rd::projectProbeCapture(uniformCapture(4, glm::vec3(0), 0.0f), sky(1.0f), 2.0f), 0.75f);
        CHECK(data.state[2] == rd::kProbeValid);
        CHECK(data.irradiance[2].evaluate({0, 1, 0}).x == doctest::Approx(1.0f).epsilon(1e-3));
        rd::blendProbe(data, 2, rd::projectProbeCapture(uniformCapture(4, glm::vec3(0), 0.0f), sky(0.0f), 2.0f), 0.75f);
        CHECK(data.irradiance[2].evaluate({0, 1, 0}).x == doctest::Approx(0.75f).epsilon(1e-3));
        rd::blendProbe(data, 2, rd::projectProbeCapture(uniformCapture(4, glm::vec3(0), 0.0f), sky(0.0f), 2.0f), 0.75f);
        CHECK(data.irradiance[2].evaluate({0, 1, 0}).x == doctest::Approx(0.5625f).epsilon(1e-3));
        CHECK(data.state[0] == rd::kProbeEmpty); // les autres sondes n'ont pas bougé
    }

    TEST_CASE("Visibility atlas: octahedral borders copy the folded neighbours, and the atlas reads back")
    {
        CHECK(rd::visibilityBorderSource({1, 1}) == glm::uvec2(0, 0));
        CHECK(rd::visibilityBorderSource({8, 8}) == glm::uvec2(7, 7));
        CHECK(rd::visibilityBorderSource({3, 0}) == glm::uvec2(5, 0)); // ligne du haut : miroir
        CHECK(rd::visibilityBorderSource({3, 9}) == glm::uvec2(5, 7));
        CHECK(rd::visibilityBorderSource({0, 2}) == glm::uvec2(0, 6)); // colonne de gauche : miroir
        CHECK(rd::visibilityBorderSource({9, 2}) == glm::uvec2(7, 6));
        CHECK(rd::visibilityBorderSource({0, 0}) == glm::uvec2(7, 7)); // coins : le coin opposé
        CHECK(rd::visibilityBorderSource({9, 9}) == glm::uvec2(0, 0));
        // La bordure prolonge la carte : un texel de bordure et le texel intérieur qu'il recopie visent des directions voisines.
        const auto direction = [](glm::vec2 tile)
        { return rd::giOctDecode((tile - 1.0f + 0.5f) / static_cast<float>(rd::kGiVisibilityTexels)); };
        for (const glm::uvec2 border : {glm::uvec2(3, 0), glm::uvec2(0, 5), glm::uvec2(9, 9), glm::uvec2(9, 4)})
        {
            const glm::uvec2 src = rd::visibilityBorderSource(border);
            CHECK(glm::dot(direction(glm::vec2(border)), direction(glm::vec2(src) + 1.0f)) > 0.8f);
        }

        const rd::IrradianceVolumeLayout layout = layoutOf({.boxMin = {0, 0, 0}, .boxMax = {2, 1, 1}, .spacing = 1.0f});
        rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(layout);
        for (std::size_t i = 0; i < data.visibility.size(); ++i)
        {
            data.visibility[i] = glm::vec2(0.25f * static_cast<float>(i % 13), 0.5f * static_cast<float>(i % 7));
        }
        const std::vector<std::uint16_t> atlas = rd::visibilityAtlasTexels(data);
        auto back = rd::visibilityFromAtlas(layout, atlas);
        REQUIRE(back.has_value());
        CHECK(*back == data.visibility); // valeurs exactes en demi-flottant
        CHECK_FALSE(rd::visibilityFromAtlas(layout, std::span(atlas).first(8)).has_value());
    }

    TEST_CASE("Serialization: irradiance volumes and reflection probes round-trip through bytes and files; damaged files are refused")
    {
        const rd::IrradianceVolumeLayout layout = layoutOf({.boxMin = {-1, 0, -1}, .boxMax = {1, 2, 1}, .spacing = 1.0f});
        rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(layout);
        for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
        {
            for (std::size_t k = 0; k < 9; ++k)
            {
                data.irradiance[p].coefficients[k] = glm::vec3(0.1f * static_cast<float>(p), 0.01f * static_cast<float>(k), -0.5f);
            }
            data.state[p] = p % 3 == 0 ? rd::kProbeValid : (p % 3 == 1 ? rd::kProbeInside : rd::kProbeEmpty);
        }
        data.visibility[17] = glm::vec2(0.3f, 0.11f);
        const std::vector<std::byte> bytes = rd::encodeIrradianceVolume(data);
        auto decoded = rd::decodeIrradianceVolume(bytes);
        REQUIRE(decoded.has_value());
        CHECK(decoded->layout == data.layout);
        CHECK(decoded->state == data.state);
        CHECK(decoded->visibility == data.visibility);
        for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
        {
            CHECK(decoded->irradiance[p].coefficients == data.irradiance[p].coefficients);
        }
        const auto codeOf = [](const auto &result) { return result.has_value() ? core::ErrorCode::kUnknown : result.error().code; };
        CHECK((codeOf(rd::decodeIrradianceVolume(std::span(bytes).first(bytes.size() - 4))) == core::ErrorCode::kParse));
        std::vector<std::byte> wrongTag = bytes;
        wrongTag[0] = std::byte{'X'};
        CHECK((codeOf(rd::decodeIrradianceVolume(wrongTag)) == core::ErrorCode::kParse));
        std::vector<std::byte> newer = bytes;
        newer[4] = std::byte{2};
        CHECK((codeOf(rd::decodeIrradianceVolume(newer)) == core::ErrorCode::kVersionMismatch));

        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "orosmo_probe_volume_tests";
        std::filesystem::create_directories(dir);
        REQUIRE(rd::saveIrradianceVolume(dir / "volume.ogiv", data).has_value());
        auto loaded = rd::loadIrradianceVolume(dir / "volume.ogiv");
        REQUIRE(loaded.has_value());
        CHECK(rd::encodeIrradianceVolume(*loaded) == bytes);
        CHECK((codeOf(rd::loadIrradianceVolume(dir / "missing.ogiv")) == core::ErrorCode::kNotFound));

        rd::ReflectionProbeData probe;
        probe.desc = {.position = {0, 1, 0}, .boxMin = {-2, 0, -2}, .boxMax = {2, 3, 2}, .blendDistance = 0.25f};
        probe.size = 8;
        probe.mipLevels = 3;
        for (std::uint32_t i = 0; i < probe.mipLevels; ++i)
        {
            const std::size_t side = probe.size >> i;
            probe.levels.emplace_back(side * side * 4, glm::packHalf1x16(0.5f * static_cast<float>(i + 1)));
        }
        REQUIRE(probe.consistent());
        REQUIRE(rd::saveReflectionProbe(dir / "probe.ogir", probe).has_value());
        auto probeBack = rd::loadReflectionProbe(dir / "probe.ogir");
        REQUIRE(probeBack.has_value());
        CHECK(probeBack->desc == probe.desc);
        CHECK(probeBack->levels == probe.levels);
        const std::vector<std::byte> probeBytes = rd::encodeReflectionProbe(probe);
        CHECK_FALSE(rd::decodeReflectionProbe(std::span(probeBytes).first(probeBytes.size() - 2)).has_value());
        std::filesystem::remove_all(dir);
    }

    TEST_CASE("Reflection probes: validation, influence weight with a blend band, box projection toward the capture point")
    {
        const rd::ReflectionProbeDesc desc{.position = {0, 1, 0}, .boxMin = {-2, 0, -2}, .boxMax = {2, 2, 2}, .blendDistance = 0.5f};
        CHECK(rd::validateReflectionProbe(desc).has_value());
        CHECK_FALSE(rd::validateReflectionProbe({.position = {5, 0, 0}, .boxMin = {-1, -1, -1}, .boxMax = {1, 1, 1}}).has_value());
        CHECK_FALSE(rd::validateReflectionProbe({.position = {0, 0, 0}, .boxMin = {1, 1, 1}, .boxMax = {1, 2, 2}}).has_value());
        CHECK(rd::reflectionProbeWeight(desc, {0, 1, 0}) == doctest::Approx(1.0f));
        CHECK(rd::reflectionProbeWeight(desc, {1.75f, 1, 0}) == doctest::Approx(0.5f));
        CHECK(rd::reflectionProbeWeight(desc, {2.5f, 1, 0}) == doctest::Approx(0.0f));
        // Depuis le point de capture, la direction ne change pas.
        CHECK(close(rd::boxProjectedDirection(desc, {0, 1, 0}, {1, 0, 0}), {1, 0, 0}, 1e-5f));
        // Depuis (1, 1, 0) vers +Z : le rayon sort en (1, 1, 2), vu depuis (0, 1, 0) : (1, 0, 2) normalisé.
        CHECK(close(rd::boxProjectedDirection(desc, {1, 1, 0}, {0, 0, 1}), glm::normalize(glm::vec3(1, 0, 2)), 1e-5f));
    }

    TEST_CASE("G1481 captureFaceMask: a rejected face would not have received a single texel; most small or far boxes are rejected")
    {
        std::mt19937 random(1481); // mêmes tirages partout : `mt19937` est fixé par la norme, pas les distributions
        const auto unit = [&] { return static_cast<float>(random() >> 8) / static_cast<float>(1u << 24); };
        const auto within = [&](const glm::vec3 &lo, const glm::vec3 &hi) { return lo + (hi - lo) * glm::vec3(unit(), unit(), unit()); };
        int wrong = 0;
        std::uint32_t kept = 0;
        std::uint32_t inFrustum = 0;
        std::uint32_t tested = 0;
        for (int k = 0; k < 6000; ++k)
        {
            const std::uint32_t size = k % 3 == 0 ? 4u : (k % 3 == 1 ? 16u : 21u);
            const float nearPlane = 0.05f;
            const glm::vec3 offset = k % 5 == 0 ? glm::vec3(900.0f, -40.0f, 700.0f) : glm::vec3(0.0f); // loin de l'origine
            const glm::vec3 probe = offset + within(glm::vec3(-1.0f), glm::vec3(1.0f));
            const glm::vec3 half = glm::vec3(0.01f) + (k % 2 == 0 ? 0.25f : 2.0f) * glm::vec3(unit(), unit(), unit());
            const glm::vec3 center = offset + within(glm::vec3(-9.0f), glm::vec3(9.0f));
            const rd::Aabb bounds{center - half, center + half};
            const std::uint32_t mask = rd::captureFaceMask(bounds, probe, size, nearPlane);
            for (std::uint32_t face = 0; face < rd::kCaptureFaces; ++face)
            {
                const glm::mat4 clip = rd::captureProjection(nearPlane) * rd::captureFaceView(face, probe);
                const bool visible = (mask >> face & 1u) != 0;
                ++tested;
                kept += visible ? 1u : 0u;
                inFrustum += rd::Frustum::fromMatrix(clip).test(bounds) != rd::CullResult::kOutside ? 1u : 0u;
                if (visible)
                {
                    continue;
                }
                // Face écartée : aucun point de la boîte n'est derrière le centre d'un texel. Rayon de chaque texel contre la boîte
                // (dalles), au-delà du plan proche.
                for (std::uint32_t y = 0; y < size; ++y)
                {
                    for (std::uint32_t x = 0; x < size; ++x)
                    {
                        const glm::vec3 direction = rd::captureTexelDirection(face, x, y, size);
                        const float toNear = nearPlane / glm::dot(direction, rd::captureFaceForward(face));
                        float enter = toNear;
                        float leave = 1e30f;
                        for (int a = 0; a < 3; ++a)
                        {
                            if (std::abs(direction[a]) < 1e-12f)
                            {
                                leave = probe[a] < bounds.min[a] || probe[a] > bounds.max[a] ? -1.0f : leave;
                                continue;
                            }
                            const float t0 = (bounds.min[a] - probe[a]) / direction[a];
                            const float t1 = (bounds.max[a] - probe[a]) / direction[a];
                            enter = std::max(enter, std::min(t0, t1));
                            leave = std::min(leave, std::max(t0, t1));
                        }
                        wrong += enter < leave ? 1 : 0;
                    }
                }
            }
        }
        CHECK(wrong == 0);
        INFO(kept, " faces kept, ", inFrustum, " in the view frustum, of ", tested);
        CHECK(kept < inFrustum);     // des boîtes visibles, mais entre les centres des texels
        CHECK(kept > inFrustum / 4); // et rien d'écarté sans raison
        // La sonde dans la boîte : toutes les faces ; une boîte derrière le mur d'une seule direction : cette face seule.
        CHECK(rd::captureFaceMask({glm::vec3(-1.0f), glm::vec3(1.0f)}, glm::vec3(0.0f), 16, 0.05f) == 0x3Fu);
        CHECK(rd::captureFaceMask({{3.0f, -1.0f, -1.0f}, {4.0f, 1.0f, 1.0f}}, glm::vec3(0.0f), 16, 0.05f) == 0x01u);
        CHECK(rd::captureFaceMask({{-1.0f, -4.0f, -1.0f}, {1.0f, -3.0f, 1.0f}}, glm::vec3(0.0f), 16, 0.05f) == 0x08u);
        // Petit objet à 8 m, entre deux centres de texels (le centre de l'image est un coin de texel) : rien.
        CHECK(rd::captureFaceMask({{-0.1f, -0.1f, 7.9f}, {0.1f, 0.1f, 8.1f}}, glm::vec3(0.0f), 16, 0.05f) == 0u);
    }
}
