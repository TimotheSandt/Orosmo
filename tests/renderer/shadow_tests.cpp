// REN-06, REN-07, REN-08 : ombres. Partie CPU (comportement de chaque combinaison mobilité × mode, cascades stables, atlas, matrices)
// sans GPU ; partie GPU (plugin ShadowFeature dans le graphe de SceneRenderer) sur chaque backend, couches de validation à 0.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/core/log.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/renderer/gpu_timer.hpp>

#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/forward_plus.hpp>
#include <orosmo/renderer/instance_renderer.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/mesh_pool.hpp>
#include <orosmo/renderer/object_set.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/shadows.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <span>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <chrono>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

std::string readText(const fs::path &path)
{
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

rd::CameraShape perspectiveShape()
{
    rd::Camera camera;
    camera.setPosition({3.0f, 4.0f, 5.0f});
    camera.setOrientation(glm::normalize(glm::vec3(0.3f, -0.2f, -1.0f)));
    camera.setFovDegrees(60.0f);
    camera.setAspect(16.0f / 9.0f);
    camera.setNearPlane(0.25f);
    return rd::cameraShapeFrom(camera.viewMatrix(), camera.projectionMatrix(), glm::vec3(0.0f));
}

} // namespace

// Suite CPU hors du filtre `renderer/*` (GPU_TEST_SUITES du Makefile) : elle tourne dans `make demo-test-unit`.
TEST_SUITE("shadows")
{
    TEST_CASE("resolveShadowBehavior: documented behavior of every (mobility, shadow mode) combination (REN-06)")
    {
        using M = rd::LightMobility;
        using S = rd::ShadowMode;
        using St = rd::ShadowStatus;
        struct Row
        {
            M mobility;
            S mode;
            bool realtime;
            bool cache;
            St status;
        };
        const Row rows[] = {
            {M::kStatic, S::kNone, false, false, St::kNone},           {M::kStatic, S::kBaked, true, true, St::kBakedFallback},
            {M::kStatic, S::kDynamic, true, false, St::kRealtime},     {M::kStatic, S::kCached, true, true, St::kRealtime},
            {M::kStationary, S::kNone, false, false, St::kNone},       {M::kStationary, S::kBaked, true, true, St::kBakedFallback},
            {M::kStationary, S::kDynamic, true, false, St::kRealtime}, {M::kStationary, S::kCached, true, true, St::kRealtime},
            {M::kDynamic, S::kNone, false, false, St::kNone},          {M::kDynamic, S::kBaked, true, false, St::kInvalidCombination},
            {M::kDynamic, S::kDynamic, true, false, St::kRealtime},    {M::kDynamic, S::kCached, true, true, St::kRealtime},
        };
        for (const Row &row : rows)
        {
            const rd::ShadowBehavior b = rd::resolveShadowBehavior(row.mobility, row.mode);
            INFO("mobility ", int(row.mobility), " mode ", int(row.mode));
            CHECK(b.realtime == row.realtime);
            CHECK(b.cacheStatic == row.cache);
            CHECK(b.status == row.status);
            CHECK(b.mayMove == (row.mobility == M::kDynamic));
            CHECK(b.mayRecolor == (row.mobility != M::kStatic));
        }
        rd::Light defaults;
        CHECK(defaults.mobility == M::kDynamic);
        CHECK(defaults.shadowMode == S::kNone); // une lumière existante n'a pas d'ombre sans le demander
    }

    TEST_CASE("cascadeSplits and cameraShapeFrom (REN-07)")
    {
        const auto splits = rd::cascadeSplits(0.1f, 100.0f, 4, 0.75f);
        REQUIRE(splits.size() == 4);
        CHECK(splits.back() == 100.0f);
        for (std::size_t i = 1; i < splits.size(); ++i)
        {
            CHECK(splits[i] > splits[i - 1]);
        }
        const auto uniform = rd::cascadeSplits(0.0f + 1.0f, 9.0f, 4, 0.0f);
        CHECK(uniform[0] == doctest::Approx(3.0f));
        CHECK(uniform[1] == doctest::Approx(5.0f));
        CHECK(rd::cascadeSplits(1.0f, 2.0f, 0, 0.5f).empty());

        // Perspective infinie, perspective finie, orthographique : plan proche, champ et position retrouvés depuis les matrices.
        rd::Camera camera;
        camera.setPosition({1.0f, 2.0f, 3.0f});
        camera.setFovDegrees(70.0f);
        camera.setAspect(2.0f);
        camera.setNearPlane(0.3f);
        camera.setJitter({0.01f, -0.02f}); // ignoré
        for (int kind = 0; kind < 3; ++kind)
        {
            if (kind == 1)
            {
                camera.setFarPlane(500.0f);
            }
            if (kind == 2)
            {
                camera.setOrthographic(10.0f);
            }
            const rd::CameraShape s = rd::cameraShapeFrom(camera.relativeViewMatrix(), camera.projectionMatrix(), camera.position());
            INFO("kind ", kind);
            CHECK(s.nearPlane == doctest::Approx(0.3f).epsilon(1e-3));
            CHECK(glm::length(s.position - camera.position()) < 1e-4f);
            CHECK(glm::length(s.forward - camera.orientation()) < 1e-4f);
            CHECK(s.orthographic == (kind == 2));
            if (kind == 2)
            {
                CHECK(s.halfY == doctest::Approx(5.0f));
                CHECK(s.halfX == doctest::Approx(10.0f));
            }
            else
            {
                CHECK(s.halfY == doctest::Approx(std::tan(glm::radians(35.0f))));
                CHECK(s.halfX == doctest::Approx(2.0f * std::tan(glm::radians(35.0f))));
            }
        }
    }

    TEST_CASE("fitCascade: the slice is inside the cascade; translation moves it by whole texels; rotation keeps its size (REN-07)")
    {
        const glm::vec3 toLight = glm::normalize(glm::vec3(0.4f, 1.0f, 0.3f));
        const std::uint32_t resolution = 1024;
        rd::CameraShape camera = perspectiveShape();
        const rd::ShadowViewFit fit = rd::fitCascade(camera, 2.0f, 15.0f, toLight, resolution, 20.0f);
        CHECK(fit.texelWorld == doctest::Approx(2.0f * fit.radius / (resolution - 2.0f))); // marge d'un texel de chaque côté
        for (const glm::vec3 &corner : rd::sliceCorners(camera, 2.0f, 15.0f))
        {
            const glm::vec4 clip = fit.viewProjection * glm::vec4(corner, 1.0f);
            CHECK(std::abs(clip.x) <= 1.0f);
            CHECK(std::abs(clip.y) <= 1.0f);
            CHECK(clip.z >= 0.0f);
            CHECK(clip.z <= 1.0f);
        }
        // Un point de lumière vers la sphère (20 m de plus) reste dans la profondeur : casters hors de la tranche.
        const glm::vec4 caster = fit.viewProjection * glm::vec4(fit.center + toLight * (fit.radius + 15.0f), 1.0f);
        CHECK(caster.z >= 0.0f);

        // Stabilité : déplacements quelconques (sous-texel compris) de la caméra. Un point fixe du monde se projette au même
        // endroit à un nombre ENTIER de texels près : la grille de l'ombre ne glisse pas, les bords ne scintillent pas.
        const glm::vec3 probe(5.0f, 1.0f, -7.0f);
        int identical = 0;
        for (int step = 1; step <= 40; ++step)
        {
            rd::CameraShape moved = camera;
            moved.position +=
                glm::vec3(0.013f * static_cast<float>(step), -0.007f * static_cast<float>(step), 0.021f * static_cast<float>(step));
            const rd::ShadowViewFit other = rd::fitCascade(moved, 2.0f, 15.0f, toLight, resolution, 20.0f);
            CHECK(other.radius == fit.radius);
            const glm::vec2 a = glm::vec2(fit.viewProjection * glm::vec4(probe, 1.0f)) * (0.5f * static_cast<float>(resolution));
            const glm::vec2 b = glm::vec2(other.viewProjection * glm::vec4(probe, 1.0f)) * (0.5f * static_cast<float>(resolution));
            const glm::vec2 shift = a - b;
            CHECK(std::abs(shift.x - std::round(shift.x)) < 2e-2f);
            CHECK(std::abs(shift.y - std::round(shift.y)) < 2e-2f);
            identical += other.viewProjection == fit.viewProjection ? 1 : 0;
        }
        CHECK(identical > 0); // un déplacement sous-texel ne change pas la matrice du tout (le cache reste valide)

        // Rotation : même rayon (la taille de la projection ne « respire » pas quand la caméra tourne).
        rd::CameraShape turned = camera;
        turned.forward = glm::normalize(glm::vec3(-0.8f, -0.1f, -0.4f));
        turned.right = glm::normalize(glm::cross(turned.forward, glm::vec3(0, 1, 0)));
        turned.up = glm::cross(turned.right, turned.forward);
        CHECK(rd::fitCascade(turned, 2.0f, 15.0f, toLight, resolution, 20.0f).radius == fit.radius);

        // Orthographique aussi, et lumière verticale (vecteur haut de secours).
        camera.orthographic = true;
        camera.halfX = 8.0f;
        camera.halfY = 4.5f;
        const rd::ShadowViewFit ortho = rd::fitCascade(camera, 0.0f, 30.0f, glm::vec3(0, 1, 0), 512, 10.0f);
        for (const glm::vec3 &corner : rd::sliceCorners(camera, 0.0f, 30.0f))
        {
            const glm::vec4 clip = ortho.viewProjection * glm::vec4(corner, 1.0f);
            CHECK(std::abs(clip.x) <= 1.0f);
            CHECK(std::abs(clip.y) <= 1.0f);
            CHECK(std::isfinite(clip.z));
        }
    }

    TEST_CASE("fitCascade: the quantized center never uncovers the bounding sphere, whatever the sub-texel camera offset (REN-07)")
    {
        const glm::vec3 toLight = glm::normalize(glm::vec3(0.4f, 1.0f, 0.3f));
        const std::uint32_t resolution = 256;
        const rd::CameraShape camera = perspectiveShape();
        for (int step = 0; step < 200; ++step)
        {
            rd::CameraShape moved = camera;
            moved.position +=
                glm::vec3(0.0371f * static_cast<float>(step), -0.0219f * static_cast<float>(step), 0.0113f * static_cast<float>(step));
            const rd::ShadowViewFit fit = rd::fitCascade(moved, 2.0f, 15.0f, toLight, resolution, 0.0f);
            const glm::vec3 axes[3] = {glm::vec3(fit.view[0][0], fit.view[1][0], fit.view[2][0]),
                                       glm::vec3(fit.view[0][1], fit.view[1][1], fit.view[2][1]),
                                       glm::vec3(-fit.view[0][2], -fit.view[1][2], -fit.view[2][2])};
            for (const glm::vec3 &axis : axes)
            {
                for (const float sign : {-1.0f, 1.0f})
                {
                    const glm::vec4 clip = fit.viewProjection * glm::vec4(fit.center + axis * (sign * fit.radius), 1.0f);
                    INFO("step ", step);
                    CHECK(std::abs(clip.x) <= 1.0f);
                    CHECK(std::abs(clip.y) <= 1.0f);
                    CHECK(clip.z >= 0.0f);
                    CHECK(clip.z <= 1.0f);
                }
            }
        }
    }

    TEST_CASE("fitSpot: view built without position + direction (far from the origin), full cone kept or refused, near/far stored (REN-08)")
    {
        // Loin de l'origine, position + dir ne change pas en simple précision : la vue reste pourtant valide (centre du cône projeté au
        // milieu).
        const glm::vec3 far(3.0e7f, 12.0f, -2.0e7f);
        const rd::ShadowViewFit spot = rd::fitSpot(far, {0.0f, 0.0f, -1.0f}, glm::radians(30.0f), 0.5f, 20.0f, 512);
        REQUIRE(spot.valid);
        const glm::vec4 onAxis = spot.viewProjection * glm::vec4(far + glm::vec3(0.0f, 0.0f, -8.0f), 1.0f);
        CHECK(onAxis.w == doctest::Approx(8.0f).epsilon(1e-3));
        CHECK(onAxis.x / onAxis.w == doctest::Approx(0.0f).epsilon(1e-3));
        CHECK(onAxis.y / onAxis.w == doctest::Approx(0.0f).epsilon(1e-3));
        // Base droite et identique à lookAtRH près de l'origine.
        const rd::ShadowViewFit near = rd::fitSpot({1, 8, 2}, {0.3f, -1, 0.2f}, glm::radians(40.0f), 0.5f, 20.0f, 512);
        const glm::mat4 reference =
            glm::lookAtRH(glm::vec3(1, 8, 2), glm::vec3(1, 8, 2) + glm::normalize(glm::vec3(0.3f, -1, 0.2f)), glm::vec3(0, 1, 0));
        for (int c = 0; c < 4; ++c)
        {
            for (int r = 0; r < 4; ++r)
            {
                CHECK(near.view[c][r] == doctest::Approx(reference[c][r]).epsilon(1e-4).scale(1.0));
            }
        }
        CHECK(near.nearPlane == doctest::Approx(0.5f));
        CHECK(near.farPlane == doctest::Approx(20.0f));
        // Plans bornés : proche 0 -> 1e-3, lointain < 2 x proche -> 2 x proche ; la vue décrit ces valeurs.
        const rd::ShadowViewFit clamped = rd::fitSpot({0, 5, 0}, {0, -1, 0}, glm::radians(30.0f), 0.0f, 0.0f, 256);
        CHECK(clamped.nearPlane == doctest::Approx(1e-3f));
        CHECK(clamped.farPlane == doctest::Approx(2e-3f));
        // Cône de 80 degrés : projeté entier (coin du cône sur le bord de la vue).
        const rd::ShadowViewFit wide = rd::fitSpot({0, 5, 0}, {0, -1, 0}, glm::radians(80.0f), 0.5f, 20.0f, 256);
        REQUIRE(wide.valid);
        const glm::vec4 edge = wide.viewProjection * glm::vec4(5.0f * std::tan(glm::radians(80.0f)) * 0.999f, 0.0f, 0.0f, 1.0f);
        CHECK(std::abs(edge.x / edge.w) < 1.0f);
        // Au-delà de 85 degrés : refusé, jamais tronqué en silence.
        CHECK_FALSE(rd::fitSpot({0, 5, 0}, {0, -1, 0}, glm::radians(100.0f), 0.5f, 20.0f, 256).valid);
        CHECK_FALSE(rd::fitSpot({0, 5, 0}, {0, -1, 0}, glm::radians(89.0f), 0.5f, 20.0f, 256).valid);
    }

    TEST_CASE("fitSphere: the sphere is inside the view, with a border, whatever the light (API-14)")
    {
        for (const glm::vec3 toLight : {glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, -0.3f), glm::vec3(1.0f, 0.05f, 0.0f)})
        {
            const glm::vec3 center(3.3f, -2.0f, 7.7f);
            const float radius = 1.5f;
            const rd::ShadowViewFit fit = rd::fitSphere(center, radius, toLight, 256);
            CHECK(fit.texelWorld == doctest::Approx(3.0f / 246.0f));
            for (const glm::vec3 axis : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1), glm::vec3(-1, 0, 0),
                                         glm::vec3(0, -1, 0), glm::vec3(0, 0, -1)})
            {
                const glm::vec4 clip = fit.viewProjection * glm::vec4(center + axis * radius, 1.0f);
                CHECK(std::abs(clip.x) <= 1.0f - 8.0f / 256.0f);
                CHECK(std::abs(clip.y) <= 1.0f - 8.0f / 256.0f);
                CHECK(clip.z >= 0.0f);
                CHECK(clip.z <= 1.0f);
            }
            // Nearer to the light : smaller depth.
            const float near = (fit.viewProjection * glm::vec4(center + glm::normalize(toLight) * radius, 1.0f)).z;
            const float far = (fit.viewProjection * glm::vec4(center - glm::normalize(toLight) * radius, 1.0f)).z;
            CHECK(near < far);
        }
    }

    TEST_CASE("nextPowerOfTwo and the atlas allocator: saturation instead of overflow, oversized requests refused (REN-08)")
    {
        CHECK(rd::nextPowerOfTwo(0) == 1);
        CHECK(rd::nextPowerOfTwo(1000) == 1024);
        CHECK(rd::nextPowerOfTwo(1024) == 1024);
        CHECK(rd::nextPowerOfTwo(0x80000000u) == 0x80000000u);
        CHECK(rd::nextPowerOfTwo(0x80000001u) == 0x80000000u); // saturé : jamais de bit_ceil non représentable
        CHECK(rd::nextPowerOfTwo(0xFFFFFFFFu) == 0x80000000u);
        rd::ShadowAtlasAllocator atlas(1024, 64);
        CHECK_FALSE(atlas.allocate(0xFFFFFFFFu).has_value());
        CHECK_FALSE(atlas.allocate(2048).has_value());
        CHECK_FALSE(atlas.allocate(1025).has_value());
        const auto tile = atlas.allocate(1000); // 1000 -> 1024 : admissible
        REQUIRE(tile.has_value());
        CHECK(tile->size == 1024);
        rd::ShadowAtlasAllocator huge(0xFFFFFFFFu, 64); // réglage démesuré : borné, sans comportement indéfini
        CHECK_FALSE(huge.allocate(0xFFFFFFFFu).has_value());
    }

    TEST_CASE("shadowServiceBefore: priority wins until a view is overdue, then age wins (no starvation) (REN-07)")
    {
        const rd::ShadowServiceKey fresh{false, 0, 0};
        const rd::ShadowServiceKey highRecent{true, 10, 2};
        const rd::ShadowServiceKey lowRecent{true, 0, 5};
        const rd::ShadowServiceKey lowOverdue{true, 0, rd::kShadowServiceDeadlineFrames + 1};
        const rd::ShadowServiceKey highOverdue{true, 10, rd::kShadowServiceDeadlineFrames + 40};
        CHECK(rd::shadowServiceBefore(fresh, highRecent));     // jamais dessinée : d'abord
        CHECK(rd::shadowServiceBefore(highRecent, lowRecent)); // avant l'échéance : la priorité
        CHECK_FALSE(rd::shadowServiceBefore(lowRecent, highRecent));
        CHECK(rd::shadowServiceBefore(lowOverdue, highRecent));  // après l'échéance : le retard passe devant
        CHECK(rd::shadowServiceBefore(highOverdue, lowOverdue)); // en retard toutes deux : la plus ancienne
        CHECK_FALSE(rd::shadowServiceBefore(lowOverdue, lowOverdue));
    }

    TEST_CASE("fitSpot and atlasTileMatrix: receiver depth formula, tile mapping with v = 0 at the top (REN-08)")
    {
        const rd::ShadowViewFit spot = rd::fitSpot({1, 8, 2}, {0, -1, 0}, glm::radians(30.0f), 0.5f, 20.0f, 512);
        const glm::vec4 onAxis = spot.viewProjection * glm::vec4(1, 0, 2, 1); // 8 m sous le projecteur
        CHECK(onAxis.x / onAxis.w == doctest::Approx(0.0f).epsilon(1e-5));
        CHECK(onAxis.y / onAxis.w == doctest::Approx(0.0f).epsilon(1e-5));
        const float d = 8.0f, n = 0.5f, f = 20.0f;
        CHECK(onAxis.z / onAxis.w == doctest::Approx(f * (d - n) / (d * (f - n))).epsilon(1e-5)); // formule de shadow_receiver.glsl
        CHECK(spot.texelWorld == doctest::Approx(2.0f * std::tan(glm::radians(30.0f)) / 512.0f));

        const rd::AtlasTile tile{256, 512, 256};
        const glm::mat4 m = rd::atlasTileMatrix(tile, 1024);
        const glm::vec4 topLeft = m * glm::vec4(-1, 1, 0.25f, 1);
        const glm::vec4 bottomRight = m * glm::vec4(1, -1, 0.75f, 1);
        CHECK(topLeft.x == doctest::Approx(0.25f));
        CHECK(topLeft.y == doctest::Approx(0.5f));
        CHECK(topLeft.z == doctest::Approx(0.25f));
        CHECK(bottomRight.x == doctest::Approx(0.5f));
        CHECK(bottomRight.y == doctest::Approx(0.75f));
    }

    TEST_CASE("ShadowAtlasAllocator: power-of-two tiles, deterministic placement, buddy merge, full atlas (REN-08)")
    {
        rd::ShadowAtlasAllocator atlas(2048, 64);
        auto a = atlas.allocate(1024);
        auto b = atlas.allocate(1000); // arrondi à 1024
        auto c = atlas.allocate(1024);
        auto d = atlas.allocate(1024);
        REQUIRE(a);
        REQUIRE(b);
        REQUIRE(c);
        REQUIRE(d);
        CHECK(*a == rd::AtlasTile{0, 0, 1024});
        CHECK(*b == rd::AtlasTile{1024, 0, 1024});
        CHECK(*c == rd::AtlasTile{0, 1024, 1024});
        CHECK(*d == rd::AtlasTile{1024, 1024, 1024});
        CHECK_FALSE(atlas.allocate(64)); // plein
        CHECK(atlas.freeArea() == 0);
        atlas.release(*b);
        auto small = atlas.allocate(10); // au moins minTile
        REQUIRE(small);
        CHECK(*small == rd::AtlasTile{1024, 0, 64});
        atlas.release(*small);
        atlas.release(*a);
        atlas.release(*c);
        atlas.release(*d);
        atlas.release(*d); // double libération : sans effet
        CHECK(atlas.freeArea() == 2048ull * 2048ull);
        auto whole = atlas.allocate(2048); // les quatre quarts ont fusionné
        REQUIRE(whole);
        CHECK(*whole == rd::AtlasTile{0, 0, 2048});
        CHECK_FALSE(atlas.allocate(4096)); // plus grand que l'atlas

        rd::ShadowHash h1, h2, h3;
        h1.value(1.0f);
        h2.value(1.0f);
        h3.value(2.0f);
        CHECK(h1.digest() == h2.digest());
        CHECK(h1.digest() != h3.digest());
    }

    TEST_CASE("G1316 the array sizes of the receiver block are the same in shadow_receiver.glsl and in ShadowReceiverData")
    {
        std::ifstream file(shaderDir() / "shadow_receiver.glsl");
        REQUIRE(file.good());
        std::map<std::string, std::uint32_t> sizes;
        for (std::string line; std::getline(file, line);)
        {
            std::istringstream words(line);
            std::string directive;
            std::string name;
            std::uint32_t value = 0;
            if (words >> directive >> name >> value && directive == "#define")
            {
                sizes[name] = value;
            }
        }
        const rd::ShadowReceiverData data{};
        CHECK(sizes["OROSMO_SHADOW_LIGHTS"] == std::size(data.lights));
        CHECK(sizes["OROSMO_SHADOW_FACES"] == std::size(data.faces));
        CHECK(sizes["OROSMO_SHADOW_VIEWS"] == std::size(data.views));
        CHECK(sizes["OROSMO_SHADOW_DISK"] == std::size(data.disk));
        CHECK(sizes["OROSMO_SHADOW_DISK_SEARCH"] == rd::kShadowDiskSearch);
    }

    TEST_CASE(
        "G1316 packShadowReceiver: every view keeps its projection, lights by rank, dedicated views grouped, bounds never leave one out")
    {
        // Vues dessinées à la main : une cascade et son image de casters mobiles, une ombre dédiée du soleil, un projecteur et une
        // ponctuelle avec une ombre dédiée chacun, écrites entremêlées.
        constexpr float kAtlas = 1024.0f;
        const auto tileOf = [](std::uint32_t x, std::uint32_t y, std::uint32_t size) { return rd::AtlasTile{x, y, size}; };
        const auto rectOf = [](const rd::AtlasTile &t)
        {
            return glm::vec4(static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.x + t.size),
                             static_cast<float>(t.y + t.size)) /
                   kAtlas;
        };
        const auto atlasOf = [&](const rd::AtlasTile &t, const glm::mat4 &m)
        { return rd::atlasTileMatrix(t, static_cast<std::uint32_t>(kAtlas)) * m; };
        rd::ShadowGpuData g{};
        g.atlas = {1.0f / kAtlas, kAtlas, 1.0f, 2.0f}; // un projecteur, deux ombres dédiées du soleil
        g.filter = {1.0f, 1.0f, 1.5f, 1.0f};
        g.soft = {16.0f, 8.0f, 8.0f, 1.0f};
        g.softSun.x = 0.04f;
        g.directional = {7.0f, 2.0f, 60.0f, 80.0f};
        const glm::vec3 toSun = glm::normalize(glm::vec3(-0.3f, 1.0f, -0.2f));
        const rd::AtlasTile cascade = tileOf(0, 0, 256);
        const rd::ShadowViewFit sun = rd::fitSphere({1.0f, 0.5f, -2.0f}, 6.0f, toSun, 256);
        g.cascadeMatrix[0] = atlasOf(cascade, sun.viewProjection);
        g.cascadeRect[0] = rectOf(cascade);
        g.cascadeParams[0] = {sun.texelWorld, 1.0f / sun.depthRange, 1.0f, 0.01f};
        const rd::AtlasTile mobile = tileOf(256, 0, 256);
        g.cascadeMoving[0] = {atlasOf(mobile, sun.viewProjection), rectOf(mobile), {sun.texelWorld, 1.0f / sun.depthRange, 1.0f, 0.0f}};
        for (std::uint32_t d = 0; d < 2; ++d)
        {
            const rd::AtlasTile t = tileOf(512 + 128 * d, 0, 128);
            const rd::ShadowViewFit fit = rd::fitSphere({2.0f + 1.5f * static_cast<float>(d), 0.5f, 1.0f}, 0.6f, toSun, 128);
            g.dedicated[d] = {atlasOf(t, fit.viewProjection), rectOf(t), {fit.texelWorld, 1.0f / fit.depthRange, 1.0f, 0.0f}};
        }
        const glm::vec3 lamp(-1.0f, 3.0f, 0.5f);
        const rd::AtlasTile spotTile = tileOf(0, 256, 256);
        const rd::ShadowViewFit spot = rd::fitSpot(lamp, {0, -1, 0}, glm::radians(40.0f), 0.1f, 20.0f, 256);
        g.spotMatrix[0] = atlasOf(spotTile, spot.viewProjection);
        g.spotRect[0] = rectOf(spotTile);
        g.spotParams[0] = {3.0f, spot.nearPlane, spot.farPlane, spot.texelWorld};
        g.spotPosition[0] = glm::vec4(lamp, 40.0f);
        g.spotDirection[0] = {0.0f, -1.0f, 0.0f, 50.0f};
        g.spotSource[0].x = 0.25f;
        const glm::vec3 bulb(0.5f, 2.0f, 0.5f);
        g.points = {1.0f, 2.0f, 0.0f, 0.0f};
        g.pointPosition[0] = glm::vec4(bulb, 40.0f);
        g.pointParams[0] = {5.0f, 0.1f, 20.0f, 50.0f};
        const float tanHalf = rd::pointShadowTanHalf(128, 10);
        for (std::uint32_t face = 0; face < 5; ++face) // la sixième n'est pas dessinée
        {
            const rd::AtlasTile t = tileOf(128 * face, 512, 128);
            g.pointFaceRect[face] = rectOf(t);
            g.pointFaceParams[face] = {tanHalf, 2.0f * tanHalf / 128.0f, 1.0f, 0.05f};
        }
        const auto local = [&](std::uint32_t rank, const glm::vec3 &from, float light, std::uint32_t x)
        {
            const rd::AtlasTile t = tileOf(x, 640, 128);
            const rd::ShadowViewFit fit = rd::fitSphereFromPoint(from, {0.0f, 0.4f, 0.0f}, 0.4f, 0.1f, 20.0f, 128);
            REQUIRE(fit.valid);
            g.dedicated[rank] = {atlasOf(t, fit.viewProjection), rectOf(t), {fit.texelWorld, fit.nearPlane, fit.farPlane, light}};
        };
        local(2, bulb, 5.0f, 0);
        local(3, lamp, 3.0f, 128);

        rd::ShadowReceiverData out{};
        const std::uint32_t views = rd::packShadowReceiver(g, out);
        CHECK(views ==
              2 + 1 + 2 + 1 + 1 + 1); // deux cascades (une vide), mobiles, dédiées, projecteur et sa dédiée, dédiée de la ponctuelle
        CHECK(out.atlas.z == 3.0f);
        CHECK(out.owners[0] == glm::vec4(7.0f, 3.0f, 5.0f, -1.0f));
        CHECK(out.owners[1] == glm::vec4(-1.0f));
        CHECK(out.lights[0].axis.w == 3.0f);
        CHECK(glm::vec3(out.lights[0].dedicated) == glm::vec3(3.0f, 2.0f, 2.0f));
        CHECK(out.lights[1].position.w == 5.0f);
        CHECK(out.lights[1].dedicated == glm::vec4(6.0f, 1.0f, 1.0f, 0.0f));
        CHECK(out.lights[2].position.w == 0.0f); // première face
        CHECK(out.lights[2].dedicated == glm::vec4(7.0f, 1.0f, 1.0f, 1.0f));
        CHECK(glm::vec2(out.lights[2].axis) == glm::vec2(0.05f, g.pointFaceParams[0].y));
        CHECK(out.views[1].params == glm::vec4(0.0f)); // cascade pas dessinée : tuile vide
        CHECK(out.views[1].tile == glm::vec4(0.0f));
        CHECK(out.faces[5].z == 0.0f);
        CHECK(out.faces[4].x == doctest::Approx((128.0f * 4.5f) / kAtlas));
        CHECK(glm::vec2(out.disk[0]) == rd::vogelDiskSample(0, 8, 0.0f));
        CHECK(glm::vec2(out.disk[rd::kShadowDiskSearch + 7].z, out.disk[rd::kShadowDiskSearch + 7].w) == rd::vogelDiskSample(15, 16, 0.0f));

        // Pénombre : taux × écart de profondeur dans l'atlas = les formules de shadows.hpp (projecteur, soleil).
        const auto depthAt = [](const rd::ShadowReceiverView &v, float distance) { return v.params.z - v.params.w / distance; };
        const rd::ShadowReceiverView &spotView = out.views[5];
        CHECK(spotView.tile.w * (depthAt(spotView, 5.0f) - depthAt(spotView, 2.0f)) ==
              doctest::Approx(rd::pcssPerspectivePenumbra(0.25f, 5.0f, 2.0f, spot.texelWorld)).epsilon(1e-3));
        CHECK(out.views[0].tile.w * (3.0f / sun.depthRange) == doctest::Approx(rd::pcssOrthoPenumbra(0.04f, 3.0f, sun.texelWorld)));
        CHECK(out.views[6].tile.w == 0.0f); // ombre dédiée d'une lumière locale : PCF

        // Projection de chaque vue comparée à sa matrice, sur des points de la scène ; un point d'une tuile dédiée est dans la borne.
        const auto rowOf = [](const glm::vec4 &row, const glm::vec3 &p) { return glm::dot(glm::vec3(row), p) + row.w; };
        std::uint32_t insideSun = 0;
        std::uint32_t insideLocal = 0;
        for (std::uint32_t i = 0; i < 4000; ++i)
        {
            const glm::vec3 p(-6.0f + 12.0f * static_cast<float>(i % 20) / 19.0f, -1.0f + 3.0f * static_cast<float>(i / 20 % 10) / 9.0f,
                              -6.0f + 12.0f * static_cast<float>(i / 200) / 19.0f);
            const auto ortho = [&](std::uint32_t view, const glm::mat4 &m)
            {
                const glm::vec3 expected(m * glm::vec4(p, 1.0f));
                const rd::ShadowReceiverView &v = out.views[view];
                const glm::vec3 found(rowOf(v.u, p), rowOf(v.v, p), rowOf(v.depth, p));
                CHECK(glm::length(found - expected) < 1e-5f);
                return glm::max(std::abs(found.x - v.tile.x), std::abs(found.y - v.tile.y)) <= v.tile.z;
            };
            ortho(0, g.cascadeMatrix[0]);
            ortho(2, g.cascadeMoving[0].matrix);
            const bool dedicated = ortho(3, g.dedicated[0].matrix) || ortho(4, g.dedicated[1].matrix);
            const glm::vec3 d = p - glm::vec3(out.lights[0].bound);
            const float along = glm::dot(d, glm::vec3(out.lights[0].axis));
            if (dedicated)
            {
                ++insideSun;
                CHECK(glm::dot(d, d) - along * along <= out.lights[0].bound.w);
            }
            const auto perspective = [&](std::uint32_t view, const glm::mat4 &m, std::uint32_t slot, bool bounded)
            {
                const glm::vec4 clip = m * glm::vec4(p, 1.0f);
                const rd::ShadowReceiverView &v = out.views[view];
                const float w = rowOf(v.depth, p);
                CHECK(w == doctest::Approx(clip.w).epsilon(1e-4));
                if (clip.w < 0.2f)
                {
                    return;
                }
                const glm::vec2 found = glm::vec2(rowOf(v.u, p), rowOf(v.v, p)) / w;
                CHECK(glm::length(found - glm::vec2(clip) / clip.w) < 2e-4f);
                CHECK(v.params.z - v.params.w / w == doctest::Approx(clip.z / clip.w).epsilon(1e-3)); // profondeur de l'atlas
                const bool inTile = glm::max(std::abs(found.x - v.tile.x), std::abs(found.y - v.tile.y)) <= v.tile.z;
                if (bounded && inTile)
                {
                    ++insideLocal;
                    const rd::ShadowReceiverLight &light = out.lights[slot];
                    const glm::vec3 q = p - glm::vec3(light.position);
                    const float a = glm::dot(q, glm::vec3(light.bound));
                    CHECK(light.bound.w > 0.0f);
                    CHECK(a > 0.0f);
                    CHECK(a * a >= light.bound.w * glm::dot(q, q));
                }
            };
            perspective(5, g.spotMatrix[0], 1, false);
            perspective(6, g.dedicated[3].matrix, 1, true);
            perspective(7, g.dedicated[2].matrix, 2, true);
        }
        CHECK(insideSun > 50);
        CHECK(insideLocal > 50);

        // Vue dédiée dessinée avant que la lumière ne bouge : plus de borne (elle serait fausse), l'ombre est toujours lue.
        g.pointPosition[0].x += 0.5f;
        rd::packShadowReceiver(g, out);
        CHECK(out.lights[2].bound.w < 0.0f);
        // Rien d'ombré : aucune vue, la directionnelle absente garde son rang.
        CHECK(rd::packShadowReceiver(rd::ShadowGpuData{}, out) == 0);
        CHECK(out.owners[0] == glm::vec4(-1.0f));
        CHECK(out.atlas.z == 1.0f);
    }

    TEST_CASE("Point shadow faces: right-handed bases, dominant face, view matches lookAt, shader projection matches the matrices (REN-09)")
    {
        for (std::uint32_t face = 0; face < rd::kPointShadowFaces; ++face)
        {
            const rd::PointFaceBasis b = rd::pointFaceBasis(face);
            CHECK(glm::dot(b.forward, b.up) == doctest::Approx(0.0f));
            CHECK(glm::length(b.right) == doctest::Approx(1.0f));
            CHECK(glm::dot(glm::cross(b.right, b.up), -b.forward) == doctest::Approx(1.0f)); // repère direct (x, y, -z)
            CHECK(rd::pointShadowFace(b.forward * 3.0f + b.up * 0.5f) == face);              // l'axe de la face la choisit
        }
        CHECK(rd::pointShadowFace({1.0f, 1.0f, 1.0f}) == 0); // à égalité : x, puis y, puis z (comme le shader)
        CHECK(rd::pointShadowFace({0.0f, -1.0f, 1.0f}) == 3);
        CHECK(rd::pointShadowFace({0.0f, 0.0f, -2.0f}) == 5);
        // Bande de garde : 64 texels, garde 3 -> tangente 64 / 58 ; garde démesurée ramenée au quart de la tuile.
        CHECK(rd::pointShadowTanHalf(64, 3) == doctest::Approx(64.0f / 58.0f));
        CHECK(rd::pointShadowTanHalf(16, 100) == doctest::Approx(2.0f));
        CHECK(rd::pointShadowTanHalf(512, 0) == doctest::Approx(1.0f));

        const glm::vec3 light(1.5f, 4.0f, -2.0f);
        const rd::AtlasTile tile{512, 256, 256};
        const std::uint32_t atlasSize = 1024;
        const std::uint32_t guard = 3;
        const float tanHalf = rd::pointShadowTanHalf(tile.size, guard);
        for (std::uint32_t face = 0; face < rd::kPointShadowFaces; ++face)
        {
            const rd::ShadowViewFit fit = rd::fitPointFace(light, face, 0.2f, 25.0f, tile.size, guard);
            const rd::PointFaceBasis b = rd::pointFaceBasis(face);
            const glm::mat4 reference = glm::lookAtRH(light, light + b.forward, b.up);
            for (int c = 0; c < 4; ++c)
            {
                for (int r = 0; r < 4; ++r)
                {
                    CHECK(fit.view[c][r] == doctest::Approx(reference[c][r]).epsilon(1e-5).scale(1.0));
                }
            }
            CHECK(1.0f / fit.projection[1][1] == doctest::Approx(tanHalf).epsilon(1e-5));
            CHECK(fit.texelWorld == doctest::Approx(2.0f * tanHalf / 256.0f));
            CHECK(fit.nearPlane == doctest::Approx(0.2f));
            CHECK(fit.farPlane == doctest::Approx(25.0f));
            // Points de la région dominante de la face, jusqu'à ses arêtes et ses coins : NDC du shader == matrices, et au moins
            // `guard` texels du bord de la tuile ; profondeur du récepteur == profondeur de la vue.
            const glm::mat4 toAtlas = rd::atlasTileMatrix(tile, atlasSize) * fit.viewProjection;
            for (const glm::vec2 st :
                 {glm::vec2(0.0f), glm::vec2(0.999f, 0.999f), glm::vec2(-0.999f, 0.3f), glm::vec2(0.99f, -0.999f), glm::vec2(-0.4f, -0.7f)})
            {
                const float distance = 6.0f;
                const glm::vec3 fromLight = distance * (b.forward + st.x * b.right + st.y * b.up);
                REQUIRE(rd::pointShadowFace(fromLight) == face);
                const glm::vec3 ndc = rd::pointFaceNdc(fromLight, face, tanHalf);
                const glm::vec4 clip = fit.viewProjection * glm::vec4(light + fromLight, 1.0f);
                CHECK(ndc.x == doctest::Approx(clip.x / clip.w).epsilon(1e-4).scale(1.0));
                CHECK(ndc.y == doctest::Approx(clip.y / clip.w).epsilon(1e-4).scale(1.0));
                CHECK(ndc.z == doctest::Approx(clip.w).epsilon(1e-4));
                const float n = fit.nearPlane, f = fit.farPlane, d = ndc.z;
                CHECK(clip.z / clip.w == doctest::Approx(f * (d - n) / (d * (f - n))).epsilon(1e-4)); // formule de shadow_receiver.glsl
                const glm::vec4 atlas = toAtlas * glm::vec4(light + fromLight, 1.0f);
                const glm::vec2 uv = glm::vec2(atlas) / atlas.w;
                // Même calcul que le shader : mix(u0, u1, 0.5 + 0.5 x), mix(v0, v1, 0.5 - 0.5 y).
                const float u0 = 512.0f / 1024.0f, v0 = 256.0f / 1024.0f, side = 256.0f / 1024.0f;
                CHECK(uv.x == doctest::Approx(u0 + side * (0.5f + 0.5f * ndc.x)).epsilon(1e-4));
                CHECK(uv.y == doctest::Approx(v0 + side * (0.5f - 0.5f * ndc.y)).epsilon(1e-4));
                const float texel = 1.0f / 1024.0f;
                CHECK(uv.x >= u0 + guard * texel - 1e-5f);
                CHECK(uv.x <= u0 + side - guard * texel + 1e-5f);
                CHECK(uv.y >= v0 + guard * texel - 1e-5f);
                CHECK(uv.y <= v0 + side - guard * texel + 1e-5f);
            }
        }
        // Loin de l'origine : la face reste centrée sur son axe (translation en double précision, comme fitSpot).
        const glm::vec3 far(3.0e7f, 12.0f, -2.0e7f);
        const rd::ShadowViewFit farFit = rd::fitPointFace(far, 4, 0.1f, 30.0f, 512, 3);
        const glm::vec4 onAxis = farFit.viewProjection * glm::vec4(far + glm::vec3(0.0f, 0.0f, 8.0f), 1.0f);
        CHECK(onAxis.w == doctest::Approx(8.0f).epsilon(1e-3));
        CHECK(onAxis.x / onAxis.w == doctest::Approx(0.0f).epsilon(1e-3).scale(1.0));
        CHECK(onAxis.y / onAxis.w == doctest::Approx(0.0f).epsilon(1e-3).scale(1.0));
    }

    TEST_CASE("Point shadow faces for a wide spot: only the faces the cone reaches; a point light, all six (REN-09, G174)")
    {
        const glm::vec3 down(0.0f, -1.0f, 0.0f);
        const auto bit = [](std::uint32_t face) { return 1u << face; };
        // 86 et 100 degrés vers le bas : tout sauf la face +Y ; 130 degrés : les six (le cône dépasse l'horizontale de 40 degrés).
        CHECK(rd::pointShadowFacesForCone(down, glm::radians(86.0f)) == (rd::kAllPointShadowFaces & ~bit(2)));
        CHECK(rd::pointShadowFacesForCone(down, glm::radians(100.0f)) == (rd::kAllPointShadowFaces & ~bit(2)));
        CHECK(rd::pointShadowFacesForCone(down, glm::radians(130.0f)) == rd::kAllPointShadowFaces);
        CHECK(rd::pointShadowFacesForCone(down, glm::pi<float>()) == rd::kAllPointShadowFaces);
        CHECK(rd::pointShadowFacesForCone(glm::vec3(0.0f), glm::radians(90.0f)) == rd::kAllPointShadowFaces); // sans axe : toutes
        // Étroit le long de +X : la face +X seule.
        CHECK(rd::pointShadowFacesForCone({1.0f, 0.0f, 0.0f}, glm::radians(20.0f)) == bit(0));
        // Conservatif : toute direction du cône tombe dans une face retenue.
        const glm::vec3 axis = glm::normalize(glm::vec3(0.4f, -1.0f, 0.3f));
        const float half = glm::radians(95.0f);
        const std::uint32_t mask = rd::pointShadowFacesForCone(axis, half);
        for (int i = 0; i < 2000; ++i)
        {
            // Directions déterministes sur la sphère (spirale de Fibonacci).
            const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / 2000.0f;
            const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
            const float phi = static_cast<float>(i) * 2.39996323f;
            const glm::vec3 v(r * std::cos(phi), y, r * std::sin(phi));
            if (std::acos(std::clamp(glm::dot(v, axis), -1.0f, 1.0f)) < half)
            {
                CHECK((mask & bit(rd::pointShadowFace(v))) != 0);
            }
        }
    }

    TEST_CASE("Point shadow atlas budget: default settings fit four cascades and four cubes of 512 in the 4096 atlas (REN-09)")
    {
        const rd::ShadowSettings settings;
        CHECK(settings.pointResolution == 512);
        CHECK(settings.maxPointShadows == rd::kMaxPointShadows);
        rd::ShadowAtlasAllocator atlas(settings.atlasSize, settings.minTileSize);
        for (std::uint32_t c = 0; c < settings.cascadeCount; ++c)
        {
            REQUIRE(atlas.allocate(settings.cascadeResolution));
        }
        for (std::uint32_t face = 0; face < rd::kMaxPointShadowFaces; ++face)
        {
            REQUIRE(atlas.allocate(settings.pointResolution));
        }
        // Reste : 16 M - 4 M (cascades) - 24 × 256 K (faces) = 6 M texels, de quoi six projecteurs de 1024.
        CHECK(atlas.freeArea() == 4096ull * 4096ull - 4ull * 1024ull * 1024ull - 24ull * 512ull * 512ull);
    }
}

// ── GPU ────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{

constexpr std::uint32_t kSize = 32;
// Sol gris 0.5 : à l'ombre, l'ambiante seule (0.5 × 0.2 → 26) ; éclairé, ambiante + diffuse + spéculaire (au moins 0.5 × 1.2,
// la spéculaire dépend du point : la caméra orthographique est traitée comme un point par mesh.frag).
constexpr int kLit = 140;

// Carré horizontal (normale +Y) à la hauteur y, couleur des sommets donnée.
rd::MeshData quadData(float x0, float z0, float x1, float z1, float y, float gray, const char *name)
{
    rd::MeshData d;
    d.vertices = {x0, y, z0, 0, 1, 0, gray, gray, gray, //
                  x1, y, z0, 0, 1, 0, gray, gray, gray, //
                  x1, y, z1, 0, 1, 0, gray, gray, gray, //
                  x0, y, z1, 0, 1, 0, gray, gray, gray};
    d.indices = {0, 1, 2, 0, 2, 3};
    d.attributeSizes = {3, 3, 3};
    d.name = name;
    return d;
}

// Pixel de l'image (32 × 32, caméra orthographique de 20 m vue d'en haut) au-dessus du point (x, 0, z) du sol.
std::pair<int, int> pixelOf(float x, float z)
{
    return {static_cast<int>((x + 10.0f) * kSize / 20.0f), static_cast<int>((z + 10.0f) * kSize / 20.0f)};
}

// REN-09 : boules (sphères de rayon `radius`, sommets colorés) réunies dans un seul maillage caster.
rd::Mesh spheresMesh(orosmo::rhi::Device &device, const std::vector<glm::vec3> &centers, float radius)
{
    rd::MeshBuilder builder(rd::MeshLayout::kColored);
    builder.setName("spheres");
    for (const glm::vec3 &center : centers)
    {
        builder.addSphere(glm::vec3(radius), glm::vec4(1.0f), center);
    }
    auto mesh = builder.create(device);
    INFO((mesh ? std::string() : mesh.error().message));
    REQUIRE(mesh.has_value());
    return std::move(*mesh);
}

struct ShadowScene
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    rd::ShadowFeature *shadows = nullptr;
    rd::LightManager lights;
    rd::Camera camera;
    rd::Mesh ground;
    rd::Mesh caster;
    TextureHandle out;

    explicit ShadowScene(Backend backend, rd::ShadowSettings settings = smallSettings()) : gpu(backend)
    {
        if (!gpu.device)
        {
            return;
        }
        rd::ShaderLibraryConfig config;
        config.includeRoots = {shaderDir()};
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device, config);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        INFO((created ? std::string() : created.error().message));
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        auto feature = rd::ShadowFeature::create(*gpu.device, *library, *pipelines, shaderDir(), settings);
        INFO((feature ? std::string() : feature.error().message));
        REQUIRE(feature.has_value());
        auto added = renderer->addFeature(std::move(*feature));
        REQUIRE(added.has_value());
        shadows = static_cast<rd::ShadowFeature *>(*added);
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights = std::move(*l);
        lights.setAmbientLight({1, 1, 1}, 0.2f);
        renderer->setLights(&lights);
        shadows->setLights(&lights);
        renderer->setOutputResolution(kSize, kSize);
        camera.setPosition({0.0f, 10.0f, 0.0f});
        camera.setOrientation({0.0f, -1.0f, 0.0f});
        camera.setUp({0.0f, 0.0f, -1.0f}); // haut de l'image : -Z ; droite : +X
        camera.setAspect(kSize, kSize);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(50.0f);
        camera.setOrthographic(20.0f);

        auto g = rd::Mesh::create(*gpu.device, quadData(-10, -10, 10, 10, 0.0f, 0.5f, "ground"));
        auto c = rd::Mesh::create(*gpu.device, quadData(-6, -2, -2, 2, 2.0f, 1.0f, "caster"));
        REQUIRE(g.has_value());
        REQUIRE(c.has_value());
        ground = std::move(*g);
        caster = std::move(*c);
        ground.setProgram(shadows->receiverProgram());
        ground.setMaterialGroup(shadows->receiverGroup());
        out = gpu.target(Format::kRGBA8Unorm, {kSize, kSize}, "output");
    }
    ~ShadowScene() { renderer.reset(); }

    static rd::ShadowSettings smallSettings()
    {
        rd::ShadowSettings s;
        s.atlasSize = 512;
        s.cascadeCount = 2;
        s.cascadeResolution = 256;
        s.maxDistance = 20.0f;
        s.cascadeUpdateInterval = {1, 1, 1, 1};
        return s;
    }

    void sun(rd::LightMobility mobility, rd::ShadowMode mode, glm::vec3 direction = {0, 1, 0}, glm::vec3 color = {1, 1, 1})
    {
        rd::Light light = rd::directionalLight(direction, color, 1.0f);
        light.mobility = mobility;
        light.shadowMode = mode;
        if (lights.lights().empty())
        {
            lights.addLight(light);
        }
        else
        {
            REQUIRE(lights.setLight(0, light).has_value());
        }
        REQUIRE(lights.upload().has_value());
    }

    rd::ShadowStats frame(rd::Mesh *receiver = nullptr)
    {
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                REQUIRE(renderer->drawMesh(receiver != nullptr ? *receiver : ground, camera).has_value());
                auto r = renderer->endFrame({out, Format::kRGBA8Unorm, {kSize, kSize}});
                INFO((r ? std::string() : r.error().message));
                REQUIRE(r.has_value());
            });
        return shadows->stats();
    }

    int red(float x, float z)
    {
        const auto [px, py] = pixelOf(x, z);
        return rgba(gpu.pixel(out, px, py))[0];
    }
};

} // namespace

TEST_SUITE("renderer/shadows-gpu")
{
    TEST_CASE("Mesh::setReceivesShadows: a receiver that refuses shadows stays lit under the caster, same program, per draw (API-24)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            CHECK(scene.ground.receivesShadows()); // the default
            scene.frame();
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            const auto program = scene.ground.program();
            scene.ground.setReceivesShadows(false);
            scene.frame();
            CHECK(scene.red(-4.0f, 0.0f) > kLit); // no shadow : lit as anywhere else
            CHECK(scene.red(4.0f, 0.0f) > kLit);
            CHECK(scene.ground.program() == program); // a bit of the model block, not another pipeline
            scene.ground.setReceivesShadows(true);
            scene.frame();
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShadowFeature: cascaded shadow under a caster, lit elsewhere, same image in camera-relative rendering (REN-07)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            const rd::ShadowStats stats = scene.frame();
            CHECK(stats.views == 2);
            CHECK(stats.viewsUpdated == 2);
            CHECK(stats.fullRedraws == 2);
            CHECK(stats.renderPasses == 2); // effacement initial du cache + atlas
            CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime);
            // Lumière verticale : ombre du carré (-6..-2, -2..2) juste dessous.
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            CHECK(scene.red(4.0f, 0.0f) > kLit);
            CHECK(scene.red(-4.0f, 6.0f) > kLit);
            const auto order = scene.renderer->renderGraph().executionOrder();
            const auto at = [&](const char *name) { return std::find(order.begin(), order.end(), name) - order.begin(); };
            REQUIRE(at("scene") < static_cast<std::ptrdiff_t>(order.size()));
            CHECK(at("shadow.cache") < at("shadow.atlas"));
            CHECK(at("shadow.atlas") < at("scene")); // passes d'ombre avant la scène (plugin, cœur du graphe inchangé)

            // Rendu relatif à la caméra : même image, caméra et monde déplacés ensemble.
            const auto before = scene.gpu.pixel(scene.out, 5, 16);
            scene.renderer->setCameraRelative(true);
            scene.frame();
            CHECK(rgba(scene.gpu.pixel(scene.out, 5, 16)) == rgba(before));
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("REN-35 (G1043): cascade debug view tints each pixel with the color of the shadow cascade that shades it")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.cascadeCount = 2;
            // Coupure des cascades à ~6,5 m (cascadeSplits, lambda 0,75) : la tuile de la cascade 0 (sphère englobante de la
            // tranche projetée le long de la lumière verticale) couvre le sol jusqu'à z ≈ -0,8 ; les deux patchs sont de part
            // et d'autre de ce bord, chacun bien à l'intérieur (2,8 m) ou à l'extérieur (5,2 m) de sa cascade.
            settings.maxDistance = 40.0f;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            // Caméra en perspective au-dessus du sol : (0, 0, 2) à ~9,9 m, (0, 0, -6) à ~16,6 m.
            scene.camera.setPosition({0.0f, 7.0f, 9.0f});
            scene.camera.setOrientation(glm::normalize(glm::vec3(0.0f, -7.0f, -9.0f)));
            scene.camera.setPerspective();
            auto program = scene.shadows->receiverProgramWith({{"OROSMO_CASCADE_DEBUG", "1"}});
            REQUIRE(program.has_value());

            // Pixel de l'image (32 x 32) d'un point du sol, d'après les matrices de la dernière image.
            const auto pixelOf = [&](const glm::vec3 &world)
            {
                const glm::vec4 clip = scene.renderer->frameData().viewProj * glm::vec4(world, 1.0f);
                const glm::vec2 ndc = glm::vec2(clip) / clip.w;
                return std::pair<int, int>{static_cast<int>((ndc.x * 0.5f + 0.5f) * kSize),
                                           static_cast<int>((0.5f - ndc.y * 0.5f) * kSize)};
            };
            // Référence : programme ordinaire (sans la macro) et vue kNone — l'image ne doit rien montrer de plus.
            scene.frame();
            const auto [nx, ny] = pixelOf({0.0f, 0.0f, 2.0f});
            const auto [fx, fy] = pixelOf({0.0f, 0.0f, -6.0f});
            const auto baseNear = rgba(scene.gpu.pixel(scene.out, nx, ny));
            CHECK(std::abs(static_cast<int>(baseNear[0]) - static_cast<int>(baseNear[1])) <= 2); // sans vue : gris, aucune teinte

            scene.ground.setProgram(*program);
            REQUIRE(scene.renderer->setDebugView(rd::DebugView::kCascades).has_value());
            scene.frame();
            const auto nearPx = rgba(scene.gpu.pixel(scene.out, nx, ny));
            const auto farPx = rgba(scene.gpu.pixel(scene.out, fx, fy));
            // Cascade 0 : rouge ; cascade 1 : vert (couleurs fixes de orosmoCascadeDebugColor), en mélange 50 % sur l'image.
            CHECK(nearPx[0] > nearPx[1] + 30);
            CHECK(nearPx[0] > nearPx[2] + 30);
            CHECK(farPx[1] > farPx[0] + 30);
            CHECK(farPx[1] > farPx[2] + 30);

            scene.ground.setProgram(scene.shadows->receiverProgram());
            REQUIRE(scene.renderer->setDebugView(rd::DebugView::kNone).has_value());
            scene.frame();
            CHECK(rgba(scene.gpu.pixel(scene.out, nx, ny)) == baseNear); // vue éteinte : image de référence
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShadowFeature cache: nothing redrawn when nothing moves; a movable caster redraws over the cached static geometry (REN-08)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            rd::Mesh wall;
            auto w = rd::Mesh::create(*scene.gpu.device, quadData(2, -8, 6, -4, 3.0f, 1.0f, "static"));
            REQUIRE(w.has_value());
            wall = std::move(*w);
            REQUIRE(scene.shadows->addMeshCaster(wall, {{2, 3, -8}, {6, 3, -4}}, rd::CasterMobility::kStatic).has_value());
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kMovable).has_value());
            scene.sun(rd::LightMobility::kStationary, rd::ShadowMode::kCached);

            rd::ShadowStats s = scene.frame();
            CHECK(s.staticRedraws == 2);
            CHECK(s.cacheCopies == 2);
            CHECK(s.movableRedraws == 2);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2)); // mobile
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, -6.0f)), 26, 2)); // fixe (recopiée depuis le cache)

            s = scene.frame(); // image statique
            CHECK(s.viewsUpdated == 0);
            CHECK(s.cacheHits == 2);
            CHECK(s.renderPasses == 0);
            CHECK(s.drawCalls == 0);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));

            // Le caster mobile bouge : recopie du cache + caster mobile seulement (la géométrie fixe n'est pas redessinée).
            scene.caster.setPosition({0.0f, 0.0f, 6.0f});
            s = scene.frame();
            CHECK(s.staticRedraws == 0);
            CHECK(s.cacheCopies == 2);
            CHECK(s.movableRedraws == 2);
            CHECK(s.renderPasses == 1);
            CHECK(s.drawCalls == 2);
            CHECK(scene.red(-4.0f, 0.0f) > kLit);                                  // l'ancienne ombre a disparu
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 6.0f)), 26, 2)); // la nouvelle est là
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, -6.0f)), 26, 2)); // la fixe est restée

            // La géométrie fixe bouge : le cache est invalidé et redessiné.
            wall.setPosition({0.0f, 0.0f, 10.0f});
            s = scene.frame();
            CHECK(s.staticRedraws == 2);
            CHECK(scene.red(4.0f, -6.0f) > kLit);
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, 4.0f)), 26, 2));

            // La caméra bouge de plus d'une cellule du cache des cascades (M10 bis L11, G156 : 32 texels ; en deçà, le cache est recopié
            // décalé) : la vue change, tout est redessiné ; puis plus rien.
            scene.camera.setPosition({8.0f, 10.0f, 0.0f});
            s = scene.frame();
            CHECK(s.staticRedraws >= 1);
            s = scene.frame();
            CHECK(s.viewsUpdated == 0);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1317 keepUnchangedViews: a still Dynamic light is not redrawn, same picture; a caster moved or reshaped, it is")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.keepUnchangedViews = true;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kMovable).has_value());
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            CHECK(scene.frame().fullRedraws == 2);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            rd::ShadowStats s = scene.frame();
            CHECK(s.viewsUpdated == 0);
            CHECK(s.renderPasses == 0);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            CHECK(scene.red(4.0f, 0.0f) > kLit);
            scene.caster.setPosition({0.0f, 0.0f, 6.0f});
            CHECK(scene.frame().fullRedraws == 2);
            CHECK(scene.red(-4.0f, 0.0f) > kLit);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 6.0f)), 26, 2));
            CHECK(scene.frame().viewsUpdated == 0);
            // Sommets réécrits, même place : l'empreinte suit `Mesh::vertexRevision`.
            REQUIRE(scene.caster.updateVertices(quadData(2, -2, 6, 2, 2.0f, 1.0f, "caster").vertices).has_value());
            CHECK(scene.frame().fullRedraws == 2);
            CHECK(scene.red(-4.0f, 6.0f) > kLit);
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, 6.0f)), 26, 2));
            // Le soleil tourne : la vue change.
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic, glm::normalize(glm::vec3(0.0f, 1.0f, 0.5f)));
            CHECK(scene.frame().fullRedraws == 2);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShadowFeature: every (mobility, mode) combination on a static scene; mobility violations (REN-06)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            for (const auto mobility : {rd::LightMobility::kStatic, rd::LightMobility::kStationary, rd::LightMobility::kDynamic})
            {
                for (const auto mode : {rd::ShadowMode::kNone, rd::ShadowMode::kBaked, rd::ShadowMode::kDynamic, rd::ShadowMode::kCached})
                {
                    const rd::ShadowBehavior expected = rd::resolveShadowBehavior(mobility, mode);
                    INFO("mobility ", int(mobility), " mode ", int(mode));
                    scene.sun(mobility, mode);
                    scene.shadows->invalidate();
                    scene.frame();
                    scene.frame();
                    const rd::ShadowStats third = scene.frame(); // image statique
                    CHECK(scene.shadows->lightStatus(0) == expected.status);
                    if (!expected.realtime)
                    {
                        CHECK(third.views == 0);
                        CHECK(scene.red(-4.0f, 0.0f) > kLit); // pas d'ombre
                        continue;
                    }
                    CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
                    if (expected.cacheStatic)
                    {
                        CHECK(third.viewsUpdated == 0); // cache : rien ne bouge, rien n'est redessiné
                        CHECK(third.cacheHits == 2);
                    }
                    else
                    {
                        CHECK(third.fullRedraws == 2); // Dynamic : redessinée à chaque image
                    }
                }
            }
            // Violations : une lumière Static qui tourne ou change de couleur, une Stationary qui tourne. Recolorer une
            // Stationary et déplacer une Dynamic sont permis.
            const auto violations = [&] { return scene.shadows->stats().mobilityViolations; };
            scene.sun(rd::LightMobility::kStatic, rd::ShadowMode::kCached);
            scene.frame();
            std::uint32_t base = violations();
            scene.sun(rd::LightMobility::kStatic, rd::ShadowMode::kCached, glm::normalize(glm::vec3(0.1f, 1, 0)));
            rd::ShadowStats s = scene.frame();
            CHECK(violations() == base + 1);
            CHECK(s.staticRedraws == 2); // la vue suit quand même la lumière
            scene.sun(rd::LightMobility::kStatic, rd::ShadowMode::kCached, glm::normalize(glm::vec3(0.1f, 1, 0)), {1, 0.5f, 0.5f});
            scene.frame();
            CHECK(violations() == base + 2);
            scene.sun(rd::LightMobility::kStationary, rd::ShadowMode::kCached, glm::normalize(glm::vec3(0.1f, 1, 0)), {1, 1, 1});
            scene.frame();
            CHECK(violations() == base + 2);
            scene.sun(rd::LightMobility::kStationary, rd::ShadowMode::kCached, glm::vec3(0, 1, 0));
            scene.frame();
            CHECK(violations() == base + 3);
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kCached, glm::normalize(glm::vec3(-0.1f, 1, 0)));
            s = scene.frame();
            CHECK(violations() == base + 3);
            CHECK(s.staticRedraws == 2); // lumière mobile en Cached : le cache suit la lumière
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShadowFeature: update budget, amortized cascades, atlas priority (REN-08)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.maxViewUpdatesPerFrame = 1;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            rd::ShadowStats s = scene.frame();
            CHECK(s.viewsUpdated == 1);
            CHECK(s.deferred == 1);
            s = scene.frame(); // la vue jamais dessinée passe avant (pas de famine)
            CHECK(s.viewsUpdated == 1);
            CHECK(scene.shadows->gpuData().cascadeParams[0].z == 1.0f);
            CHECK(scene.shadows->gpuData().cascadeParams[1].z == 1.0f);
            s = scene.frame();
            CHECK(s.viewsUpdated == 1); // puis à tour de rôle
            CHECK(s.deferred == 1);

            // Amortissement : la cascade 1 une image sur trois.
            settings.maxViewUpdatesPerFrame = 8;
            settings.cascadeUpdateInterval = {1, 3, 1, 1};
            REQUIRE(scene.shadows->setSettings(settings).has_value());
            std::uint32_t updates = 0;
            for (int i = 0; i < 6; ++i)
            {
                updates += scene.frame().viewsUpdated;
            }
            CHECK(updates == 6 + 2);

            // Atlas plein : 4 cascades de 256 remplissent 512 ; un projecteur plus prioritaire prend la place de la dernière.
            settings.cascadeCount = 4;
            settings.cascadeUpdateInterval = {1, 1, 1, 1};
            REQUIRE(scene.shadows->setSettings(settings).has_value());
            rd::Light spot = rd::spotLight({0, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(30.0f)), 0.95f, 0.0f, 0.0f);
            spot.shadowMode = rd::ShadowMode::kCached;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(1, {.priority = 5, .maxResolution = 256});
            s = scene.frame();
            CHECK(s.views == 5);
            CHECK(s.dropped == 1);
            CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime); // trois cascades sur quatre
            CHECK(scene.shadows->lightStatus(1) == rd::ShadowStatus::kRealtime);
            CHECK(scene.shadows->gpuData().atlas.z == 1.0f);
            CHECK(scene.shadows->gpuData().cascadeParams[3].z == 0.0f);
            // Fondu : projecteur au-delà de sa distance de fondu (caméra à 2 m) : plus de vue.
            scene.shadows->setLightParams(1, {.priority = 5, .maxResolution = 256, .fadeStart = 0.5f, .fadeEnd = 1.0f});
            s = scene.frame();
            CHECK(scene.shadows->lightStatus(1) == rd::ShadowStatus::kFaded);
            CHECK(s.views == 4);
            CHECK(scene.shadows->gpuData().atlas.z == 0.0f);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "ShadowFeature: a nearer dedicated shadow takes the tile of a farther one, whose caster is back in the cascades at once (API-14)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings(); // deux cascades de 256 : deux places de 256 de reste
            settings.dedicatedResolution = 256;
            settings.cascadeUpdateInterval = {50, 50, 50, 50};
            settings.maxViewUpdatesPerFrame = 1;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            const rd::Aabb bounds{{-6, 2, -2}, {-2, 2, 2}};
            const auto add = [&](std::uint64_t group, glm::vec3 center, float radius)
            {
                auto id = scene.shadows->addMeshCaster(scene.caster, bounds, rd::CasterMobility::kStatic);
                REQUIRE(id.has_value());
                REQUIRE(scene.shadows->setCasterDedicated(*id, group, center, radius).has_value());
            };
            add(1, {-4.0f, 2.0f, 0.0f}, 3.0f); // la plus lointaine (caméra en (0, 10, 0))
            add(2, {3.0f, 2.0f, 0.0f}, 3.5f);
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            scene.frame();
            rd::ShadowStats s = scene.frame(); // budget d'une vue : les deux cascades sont dessinées
            CHECK(s.dedicatedViews == 2);
            const rd::ShadowGpuData &g = scene.shadows->gpuData();
            const float farTexel = std::min(g.dedicated[0].params.x, g.dedicated[1].params.x); // le plus petit rayon
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));

            add(3, {0.0f, 6.0f, 0.0f}, 4.0f); // la plus proche
            s = scene.frame();
            CHECK(s.dedicatedViews == 2);
            CHECK(s.dedicatedDropped == 1);
            for (std::uint32_t i = 0; i < 2; ++i) // celle de la plus lointaine n'y est plus
            {
                CHECK(scene.shadows->gpuData().dedicated[i].params.x > farTexel * 1.05f);
            }
            // La nouvelle dédiée et les deux cascades, malgré l'intervalle et le budget ; celle du groupe 2, inchangée, est gardée
            // (M10 L8, G622 : une ombre dédiée immobile n'est plus redessinée ; avant : 4).
            CHECK(s.viewsUpdated == 3);
            CHECK(s.deferred == 0);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Spot shadow in two pictures: each is compared in the pose it was drawn from (budget) (API-14)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.maxViewUpdatesPerFrame = 1;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kMovable).has_value());
            const std::string fs = R"(#version 450
#define OROSMO_SHADOWS 1
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec3 color;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 0, std140) uniform CamBlock { vec3 position; mat4 matrix; } camera;
#include "shadow_receiver.glsl"
void main()
{
    float s = orosmoLightShadow(0, crntPos, normalize(normal), vec3(0.0, 1.0, 0.0), camera.position);
    FragColor = vec4(s, 0.0, 0.0, 1.0);
}
)";
            auto program = scene.library->graphicsFromSource("shadow-visibility-split", readText(shaderDir() / "mesh.vert"), fs, {});
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            auto g = rd::Mesh::create(*scene.gpu.device, quadData(-10, -10, 10, 10, 0.0f, 0.5f, "probe"));
            REQUIRE(g.has_value());
            rd::Mesh probe = std::move(*g);
            probe.setProgram(*program);
            probe.setMaterialGroup(scene.shadows->receiverGroup());

            rd::Light spot = rd::spotLight({-4, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(30.0f)), 0.95f, 0.0f, 0.0f);
            spot.shadowMode = rd::ShadowMode::kDynamic;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            // Image mobile plus grande : servie en premier, donc la plus ancienne après les deux premières images.
            scene.shadows->setLightParams(
                0, {.maxResolution = 128, .spotNear = 0.5f, .spotRange = 30.0f, .splitMoving = true, .movingResolution = 256});
            scene.frame(&probe);
            scene.frame(&probe);
            CHECK(scene.red(-4.0f, 0.0f) == 0);
            spot.position = {-4, 16, 0};
            REQUIRE(scene.lights.setLight(0, spot).has_value());
            REQUIRE(scene.lights.upload().has_value());
            const rd::ShadowStats s = scene.frame(&probe);
            CHECK(s.viewsUpdated == 1);
            CHECK(s.deferred == 1);
            CHECK(scene.red(-4.0f, 0.0f) == 0);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Spot shadow and exact visibility through shadow_receiver.glsl (REN-08)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            // Matériau de test : sort la visibilité de la lumière LIGHT (rouge) telle que la calcule shadow_receiver.glsl.
            const std::string fs = R"(#version 450
#define OROSMO_SHADOWS 1
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec3 color;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 0, std140) uniform CamBlock { vec3 position; mat4 matrix; } camera;
#include "shadow_receiver.glsl"
void main()
{
    float s = orosmoLightShadow(LIGHT, crntPos, normalize(normal), vec3(0.0, 1.0, 0.0), camera.position);
    FragColor = vec4(s, 0.0, 0.0, 1.0);
}
)";
            auto program =
                scene.library->graphicsFromSource("shadow-visibility", readText(shaderDir() / "mesh.vert"), fs, {{"LIGHT", "0"}});
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            auto g = rd::Mesh::create(*scene.gpu.device, quadData(-10, -10, 10, 10, 0.0f, 0.5f, "probe"));
            REQUIRE(g.has_value());
            rd::Mesh probe = std::move(*g);
            probe.setProgram(*program);
            probe.setMaterialGroup(scene.shadows->receiverGroup());

            rd::Light spot = rd::spotLight({-4, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(30.0f)), 0.95f, 0.0f, 0.0f);
            spot.mobility = rd::LightMobility::kStatic;
            spot.shadowMode = rd::ShadowMode::kCached;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(0, {.maxResolution = 256, .spotNear = 0.5f, .spotRange = 20.0f});
            const rd::ShadowStats s = scene.frame(&probe);
            CHECK(s.views == 1);
            CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime);
            // Sous le carré : ombre ; dans le cône hors de l'ombre portée (x de -6.7 à -1.3) : éclairé ; hors du cône : 1.
            CHECK(scene.red(-4.0f, 0.0f) == 0);
            CHECK(scene.red(-4.0f, -3.5f) == 255);
            CHECK(scene.red(0.0f, 0.0f) == 255);
            CHECK(scene.red(8.0f, 8.0f) == 255);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Spot shadow in mesh.frag, forward and forward+ (with its depth pre-pass) (REN-08, REN-04)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            scene.lights.setAmbientLight({1, 1, 1}, 0.0f); // seul le projecteur éclaire : à l'ombre, noir
            rd::Light spot = rd::spotLight({-4, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(30.0f)),
                                           std::cos(glm::radians(25.0f)), 0.0f, 0.0f);
            spot.shadowMode = rd::ShadowMode::kCached;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(0, {.maxResolution = 256, .spotNear = 0.5f, .spotRange = 20.0f});
            for (const bool forwardPlus : {false, true})
            {
                INFO("forward+ ", forwardPlus);
                if (forwardPlus)
                {
                    if (!rd::ForwardPlusLighting::supportedBy(scene.gpu.device->capabilities()))
                    {
                        MESSAGE("forward+ unsupported by this device: skipped");
                        break;
                    }
                    auto fp = rd::enableForwardPlus(*scene.renderer, *scene.gpu.device, *scene.library, *scene.pipelines, shaderDir());
                    INFO((fp ? std::string() : fp.error().message));
                    REQUIRE(fp.has_value()); // périphérique compatible : un échec d'activation est un défaut
                }
                auto program = scene.shadows->receiverProgramWith(forwardPlus ? rd::forwardPlusDefines() : std::vector<rd::Define>{});
                INFO((program ? std::string() : program.error().message));
                REQUIRE(program.has_value());
                scene.ground.setProgram(*program);
                scene.shadows->invalidate();
                scene.frame();
                if (forwardPlus)
                {
                    const auto order = scene.renderer->renderGraph().executionOrder();
                    CHECK(std::find(order.begin(), order.end(), "depth-prepass") != order.end());
                }
                CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime);
                CHECK(scene.red(-4.0f, 0.0f) == 0);  // sous le carré : ombre du projecteur
                CHECK(scene.red(-4.0f, -3.5f) > 60); // dans le cône, hors de l'ombre portée
                CHECK(scene.red(8.0f, 8.0f) == 0);   // hors du cône
            }
            rd::disableForwardPlus(*scene.renderer);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShadowFeature: instanced ObjectSet casters, culled per cascade, one instanced draw per batch (REN-07, REN-28)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            auto instances = rd::InstanceRenderer::create(*scene.gpu.device, *scene.library, *scene.pipelines, shaderDir());
            REQUIRE(instances.has_value());
            auto unit = rd::Mesh::create(*scene.gpu.device, quadData(-1, -1, 1, 1, 0.0f, 1.0f, "unit"));
            REQUIRE(unit.has_value());
            auto meshId = (*instances)->addMesh(*unit);
            REQUIRE(meshId.has_value());
            rd::ObjectSet objects;
            const auto add = [&](glm::vec3 at)
            {
                rd::ObjectDesc desc;
                desc.lodMeshes = {*meshId};
                desc.localBounds = {{-1, 0, -1}, {1, 0, 1}};
                desc.transform = glm::translate(glm::mat4(1.0f), at);
                REQUIRE(objects.add(desc).has_value());
            };
            add({-4, 2, 0});
            add({-4, 2, 5});
            add({500, 2, 0}); // hors de toutes les cascades
            scene.shadows->addObjectCasters(objects, **instances, rd::CasterMobility::kMovable);
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            const rd::ShadowStats s = scene.frame();
            CHECK(s.drawCalls == 2);       // un lot par cascade
            CHECK(s.casterInstances == 4); // deux objets visibles par cascade ; le lointain est écarté
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 5.0f)), 26, 2));
            CHECK(scene.red(-4.0f, -5.0f) > kLit);
            scene.gpu.expectNoValidationErrors();
            scene.renderer.reset(); // le plugin référence les objets et les maillages : détruit avant eux
        }
    }

    TEST_CASE(
        "ShadowFeature: a light that changes type at the same index is redrawn at once, even when its view update is amortized (REN-08)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.cascadeUpdateInterval = {50, 50, 50, 50}; // une cascade reportée 49 images sur 50
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            rd::Light spot = rd::spotLight({-4, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(30.0f)),
                                           std::cos(glm::radians(25.0f)), 0.0f, 0.0f);
            spot.shadowMode = rd::ShadowMode::kDynamic;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(0, {.maxResolution = 256, .spotNear = 0.5f, .spotRange = 20.0f});
            scene.frame();
            CHECK(scene.shadows->gpuData().atlas.z == 1.0f); // un projecteur publié
            // Même index, autre type : la vue (même clé) ne doit pas publier la tuile du projecteur ni attendre son échéance.
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            const rd::ShadowStats s = scene.frame();
            CHECK(s.viewsUpdated == 2);
            CHECK(s.deferred == 0);
            CHECK(scene.shadows->gpuData().atlas.z == 0.0f);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShadowFeature: spot view uses the tile size actually allocated and publishes its real near/far planes (REN-08)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.spotResolution = 512; // ne tient pas : les cascades prennent la moitié de l'atlas, le projecteur est réduit à 256
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            rd::Light spot = rd::spotLight({-4, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(30.0f)),
                                           std::cos(glm::radians(25.0f)), 0.0f, 0.0f);
            spot.shadowMode = rd::ShadowMode::kDynamic;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(1, {.spotNear = 0.0f, .spotRange = 20.0f}); // proche 0 : borné à 1e-3 par la vue
            scene.frame();
            const rd::ShadowGpuData &g = scene.shadows->gpuData();
            REQUIRE(g.atlas.z == 1.0f);
            CHECK(g.spotParams[0].y == doctest::Approx(1e-3f)); // plans de la vue dessinée, pas ceux des réglages
            CHECK(g.spotParams[0].z == doctest::Approx(20.0f));
            CHECK(g.spotParams[0].w ==
                  doctest::Approx(2.0f * std::tan(glm::radians(30.0f)) / 256.0f).epsilon(1e-3)); // tuile de 256, pas 512
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("ShadowFeature: only the instances of the retained draws are uploaded (budget) (REN-07, REN-28)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.maxViewUpdatesPerFrame = 1;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            auto instances = rd::InstanceRenderer::create(*scene.gpu.device, *scene.library, *scene.pipelines, shaderDir());
            REQUIRE(instances.has_value());
            auto unit = rd::Mesh::create(*scene.gpu.device, quadData(-1, -1, 1, 1, 0.0f, 1.0f, "unit"));
            REQUIRE(unit.has_value());
            auto meshId = (*instances)->addMesh(*unit);
            REQUIRE(meshId.has_value());
            rd::ObjectSet objects;
            for (const glm::vec3 at : {glm::vec3(-4, 2, 0), glm::vec3(-4, 2, 5)})
            {
                rd::ObjectDesc desc;
                desc.lodMeshes = {*meshId};
                desc.localBounds = {{-1, 0, -1}, {1, 0, 1}};
                desc.transform = glm::translate(glm::mat4(1.0f), at);
                REQUIRE(objects.add(desc).has_value());
            }
            scene.shadows->addObjectCasters(objects, **instances, rd::CasterMobility::kMovable);
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            const rd::ShadowStats s = scene.frame();
            CHECK(s.viewsUpdated == 1);
            CHECK(s.deferred == 1);
            CHECK(s.casterInstances == 2);
            CHECK(s.uploadedInstances == 2); // la cascade reportée (budget) n'envoie rien
            scene.gpu.expectNoValidationErrors();
            scene.renderer.reset();
        }
    }

    // REN-09 : matériau de test qui sort la visibilité de la lumière 0 (rouge) telle que la calcule shadow_receiver.glsl.
    TEST_CASE("Point light shadow: spheres all around the light, every face of the cube, lit across the seams, exact visibility (REN-09)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.pointResolution = 128; // six faces de 128 dans l'atlas de 512 : aucune réduction
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            // Lumière à 2 m du sol ; une boule sous elle (face -Y) et une de chaque côté (faces ±X, ±Z) : ombres au sol en (0, 0),
            // (±6, 0) et (0, ±6) (rayon par le centre de la boule).
            rd::Mesh spheres = spheresMesh(*scene.gpu.device, {{0, 1, 0}, {3, 1, 0}, {-3, 1, 0}, {0, 1, 3}, {0, 1, -3}}, 0.5f);
            REQUIRE(scene.shadows->addMeshCaster(spheres, rd::Aabb::empty(), rd::CasterMobility::kStatic).has_value());
            const std::string fs = R"(#version 450
#define OROSMO_SHADOWS 1
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec3 color;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 0, std140) uniform CamBlock { vec3 position; mat4 matrix; } camera;
#include "shadow_receiver.glsl"
void main()
{
    float s = orosmoLightShadow(0, crntPos, normalize(normal), vec3(0.0), camera.position);
    FragColor = vec4(s, 0.0, 0.0, 1.0);
}
)";
            auto program = scene.library->graphicsFromSource("point-shadow-visibility", readText(shaderDir() / "mesh.vert"), fs);
            INFO((program ? std::string() : program.error().message));
            REQUIRE(program.has_value());
            auto g = rd::Mesh::create(*scene.gpu.device, quadData(-10, -10, 10, 10, 0.0f, 0.5f, "probe"));
            REQUIRE(g.has_value());
            rd::Mesh probe = std::move(*g);
            probe.setProgram(*program);
            probe.setMaterialGroup(scene.shadows->receiverGroup());

            rd::Light point = rd::pointLight({.position = {0, 2, 0}, .range = 20.0f});
            point.mobility = rd::LightMobility::kStatic;
            point.shadowMode = rd::ShadowMode::kCached;
            scene.lights.addLight(point);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(0, {.spotNear = 0.1f, .spotRange = 20.0f});
            const rd::ShadowStats s = scene.frame(&probe);
            CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime);
            CHECK(s.views == 6);
            CHECK(s.pointFaces == 6);
            CHECK(s.dropped == 0);
            CHECK(s.viewsUpdated == 6);
            const rd::ShadowGpuData &data = scene.shadows->gpuData();
            REQUIRE(data.points.x == 1.0f);
            CHECK(data.pointParams[0].x == 0.0f);
            for (std::uint32_t face = 0; face < rd::kPointShadowFaces; ++face)
            {
                CHECK(data.pointFaceParams[face].z == 1.0f);
                CHECK(data.pointFaceParams[face].x == doctest::Approx(rd::pointShadowTanHalf(128, 3)).epsilon(1e-4)); // PCF 1 : garde de 3
            }
            for (const auto &[x, z] :
                 {std::pair{0.0f, 0.0f}, std::pair{6.0f, 0.0f}, std::pair{-6.0f, 0.0f}, std::pair{0.0f, 6.0f}, std::pair{0.0f, -6.0f}})
            {
                INFO("shadow at ", x, ", ", z);
                CHECK(scene.red(x, z) == 0);
            }
            // Éclairé : à côté des ombres, et sur les arêtes du cube (diagonales : deux faces se rejoignent), sans fuite ni fausse ombre.
            for (const auto &[x, z] :
                 {std::pair{6.0f, 2.5f}, std::pair{-6.0f, -2.5f}, std::pair{2.5f, 6.0f}, std::pair{4.0f, 4.0f}, std::pair{-4.0f, 4.0f},
                  std::pair{4.0f, -4.0f}, std::pair{-4.0f, -4.0f}, std::pair{1.5f, 1.5f}, std::pair{-1.5f, -1.5f}})
            {
                INFO("lit at ", x, ", ", z);
                CHECK(scene.red(x, z) == 255);
            }
            // Cache : rien ne bouge, rien n'est redessiné.
            const rd::ShadowStats again = scene.frame(&probe);
            CHECK(again.viewsUpdated == 0);
            CHECK(again.cacheHits == 6);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Point light shadow in mesh.frag: a sphere shadowed by a point light, forward and forward+ (REN-09, REN-04)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.pointResolution = 128;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            rd::Mesh sphere = spheresMesh(*scene.gpu.device, {{0, 2, 0}}, 0.6f);
            const rd::Aabb bounds{{-0.6f, 1.4f, -0.6f}, {0.6f, 2.6f, 0.6f}};
            REQUIRE(scene.shadows->addMeshCaster(sphere, bounds, rd::CasterMobility::kStatic).has_value());
            scene.lights.setAmbientLight({1, 1, 1}, 0.0f); // seule la ponctuelle éclaire : à l'ombre, noir
            rd::Light point = rd::pointLight({0, 4, 0}, {1, 1, 1}, 1.0f, 0.0f, 0.0f);
            point.shadowMode = rd::ShadowMode::kDynamic;
            scene.lights.addLight(point);
            REQUIRE(scene.lights.upload().has_value());
            for (const bool forwardPlus : {false, true})
            {
                INFO("forward+ ", forwardPlus);
                if (forwardPlus)
                {
                    if (!rd::ForwardPlusLighting::supportedBy(scene.gpu.device->capabilities()))
                    {
                        MESSAGE("forward+ unsupported by this device: skipped");
                        break;
                    }
                    auto fp = rd::enableForwardPlus(*scene.renderer, *scene.gpu.device, *scene.library, *scene.pipelines, shaderDir());
                    INFO((fp ? std::string() : fp.error().message));
                    REQUIRE(fp.has_value());
                }
                auto program = scene.shadows->receiverProgramWith(forwardPlus ? rd::forwardPlusDefines() : std::vector<rd::Define>{});
                INFO((program ? std::string() : program.error().message));
                REQUIRE(program.has_value());
                scene.ground.setProgram(*program);
                scene.shadows->invalidate();
                scene.frame();
                CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime);
                CHECK(scene.red(0.0f, 0.0f) == 0); // sous la boule : ombre de la ponctuelle (rayon 1,26 m au sol)
                CHECK(scene.red(0.5f, -0.5f) == 0);
                CHECK(scene.red(3.0f, 0.0f) > 60); // hors de l'ombre : éclairé
                CHECK(scene.red(-3.0f, 3.0f) > 30);
                CHECK(scene.red(0.0f, -3.0f) > 60);
            }
            rd::disableForwardPlus(*scene.renderer);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Wide spot shadow (more than 85 degrees): drawn as the faces of a cube the cone reaches, no longer refused (REN-09, G174)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.pointResolution = 128;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            scene.lights.setAmbientLight({1, 1, 1}, 0.0f);
            rd::Mesh spheres = spheresMesh(*scene.gpu.device, {{3, 1, 0}, {0, 1, -3}}, 0.5f);
            REQUIRE(scene.shadows->addMeshCaster(spheres, rd::Aabb::empty(), rd::CasterMobility::kStatic).has_value());
            // 100 degrés de l'axe vers le bas : tout le sol et un peu au-dessus de l'horizontale ; aucune face +Y.
            const float outer = std::cos(glm::radians(100.0f));
            const float inner = std::cos(glm::radians(95.0f));
            rd::Light spot = rd::spotLight({0, 2, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, outer, inner, 0.0f, 0.0f); // sans atténuation
            spot.shadowMode = rd::ShadowMode::kDynamic;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            const rd::ShadowStats s = scene.frame();
            CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime); // kUnsupportedType avant REN-09
            CHECK(s.pointFaces == 5);
            CHECK(s.views == 5);
            CHECK(scene.shadows->gpuData().atlas.z == 0.0f); // pas une vue de projecteur
            REQUIRE(scene.shadows->gpuData().points.x == 1.0f);
            CHECK(scene.shadows->gpuData().pointFaceParams[2].z == 0.0f); // face +Y : hors du cône, pas dessinée
            CHECK(scene.red(6.0f, 0.0f) == 0);                            // ombres portées au sol par les faces +X et -Z
            CHECK(scene.red(0.0f, -6.0f) == 0);
            CHECK(scene.red(6.0f, 3.0f) > 10); // éclairé à côté
            CHECK(scene.red(-6.0f, 0.0f) > 10);
            CHECK(scene.red(0.0f, 0.0f) > 60);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Point light shadows: at most maxPointShadows, faces shrunk to fit the atlas, the faces of a cube updated together (REN-09)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.pointResolution = 512;      // 4 × 6 faces de 512 ne tiennent pas dans 512 x 512 : réduites d'avance
            settings.maxViewUpdatesPerFrame = 8; // une lumière (six faces), puis la suivante : elle dépasse le budget, jamais coupée
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            for (int i = 0; i < 5; ++i)
            {
                rd::Light point = rd::pointLight({.position = {-8.0f + 4.0f * static_cast<float>(i), 5.0f, 0.0f}, .range = 10.0f});
                point.shadowMode = rd::ShadowMode::kCached;
                scene.lights.addLight(point);
                // Splitmoving demandé : sans effet sur un cube (une seule image par face).
                scene.shadows->setLightParams(static_cast<std::size_t>(i), {.priority = 4 - i, .spotRange = 20.0f, .splitMoving = true});
            }
            REQUIRE(scene.lights.upload().has_value());
            const rd::ShadowStats first = scene.frame();
            CHECK(first.views == 24);
            CHECK(first.pointFaces == 24);
            CHECK(first.dropped == 0);
            CHECK(scene.shadows->lightStatus(4) == rd::ShadowStatus::kAtlasFull); // la cinquième, la moins prioritaire
            CHECK(first.viewsUpdated == 12); // deux cubes entiers : 8 du budget, 4 au-delà pour finir le second
            CHECK(first.deferred == 12);
            const auto complete = [&]
            {
                const rd::ShadowGpuData &data = scene.shadows->gpuData();
                for (std::uint32_t p = 0; p < static_cast<std::uint32_t>(data.points.x); ++p)
                {
                    for (std::uint32_t face = 0; face < rd::kPointShadowFaces; ++face)
                    {
                        const glm::vec4 rect = data.pointFaceRect[p * 6 + face];
                        const glm::vec4 params = data.pointFaceParams[p * 6 + face];
                        CHECK(params.z == 1.0f); // une lumière publiée l'est avec ses six faces
                        const float tile = (rect.z - rect.x) * 512.0f;
                        CHECK(tile < 512.0f);
                        CHECK(params.y == doctest::Approx(2.0f * params.x / tile).epsilon(1e-4)); // vue à la taille de la tuile
                    }
                }
            };
            CHECK(scene.shadows->gpuData().points.x == 2.0f);
            complete();
            const rd::ShadowStats second = scene.frame();
            CHECK(second.viewsUpdated == 12);
            CHECK(scene.shadows->gpuData().points.x == 4.0f);
            complete();
            const rd::ShadowStats third = scene.frame();
            CHECK(third.viewsUpdated == 0);
            CHECK(third.cacheHits == 24);
            scene.gpu.expectNoValidationErrors();
        }
    }
}

// ── M10 L8 : ombres dédiées sous toutes les lumières, objets d'un ObjectSet, cache et budget, tailles réduites signalées, coût ──────────
namespace
{

// Sol qui sort la visibilité (rouge, 0 à 255) de la lumière d'index 0 telle que la calcule shadow_receiver.glsl.
rd::Mesh visibilityProbe(ShadowScene &scene)
{
    const std::string fs = R"(#version 450
#define OROSMO_SHADOWS 1
layout(location = 0) in vec3 normal;
layout(location = 1) in vec3 crntPos;
layout(location = 2) in vec3 color;
layout(location = 0) out vec4 FragColor;
layout(set = 0, binding = 0, std140) uniform CamBlock { vec3 position; mat4 matrix; } camera;
#include "shadow_receiver.glsl"
void main()
{
    float s = orosmoLightShadow(0, crntPos, normalize(normal), vec3(0.0, 1.0, 0.0), camera.position);
    FragColor = vec4(s, 0.0, 0.0, 1.0);
}
)";
    auto program = scene.library->graphicsFromSource("shadow-visibility-dedicated", readText(shaderDir() / "mesh.vert"), fs, {});
    INFO((program ? std::string() : program.error().message));
    REQUIRE(program.has_value());
    auto g = rd::Mesh::create(*scene.gpu.device, quadData(-10, -10, 10, 10, 0.0f, 0.5f, "probe"));
    REQUIRE(g.has_value());
    rd::Mesh probe = std::move(*g);
    probe.setProgram(*program);
    probe.setMaterialGroup(scene.shadows->receiverGroup());
    return probe;
}

// Rend le profileur à son état d'origine (requêtes GPU vidées, aucun fournisseur) à la sortie du cas, même interrompu par un
// REQUIRE : déclaré APRÈS le fournisseur de minuteries, il est détruit avant lui (le profileur n'en garde que l'adresse).
struct GpuTimerReset
{
    GpuTimerReset() = default;
    GpuTimerReset(const GpuTimerReset &) = delete;
    GpuTimerReset &operator=(const GpuTimerReset &) = delete;
    ~GpuTimerReset()
    {
        orosmo::core::Profiler::ClearGpuQueries();
        orosmo::core::Profiler::SetGpuTimerFactory(nullptr);
    }
};

// Code d'erreur d'un résultat qui doit être un échec : vérifié d'abord (jamais `error()` sur un succès).
orosmo::core::ErrorCode errorOf(const orosmo::core::Result<> &result)
{
    REQUIRE_FALSE(result.has_value());
    return result.error().code;
}

// Nombre total d'écritures gardées au journal d'un message qui contient `text` (un doublon regroupé compte autant de fois qu'il a
// été écrit). À comparer avant / après : un doublon écrit à moins de 3 s d'un message identique est regroupé sur l'ANCIEN
// enregistrement (`repetition` augmente, pas de nouveau numéro d'ordre), invisible pour `RecordsSince(après)`.
std::size_t logged(const std::string &text)
{
    std::size_t count = 0;
    for (const orosmo::core::Logger::Record &record : orosmo::core::Logger::RecordsSince(0))
    {
        if (record.message.find(text) != std::string::npos)
        {
            count += record.repetition;
        }
    }
    return count;
}

} // namespace

TEST_SUITE("shadows")
{
    TEST_CASE("fitSphereFromPoint: the sphere is inside the view from the light; refused when the light is inside it or too near, or when "
              "the near plane cuts it (M10 L8)")
    {
        const glm::vec3 light(1.0f, 9.0f, -2.0f);
        const glm::vec3 center(-3.0f, 2.0f, 1.0f);
        const float radius = 1.5f;
        const rd::ShadowViewFit fit = rd::fitSphereFromPoint(light, center, radius, 0.1f, 30.0f, 256);
        REQUIRE(fit.valid);
        const float distance = glm::length(center - light);
        CHECK(fit.nearPlane <= distance - radius);
        CHECK(fit.nearPlane > 0.9f * (distance - radius));
        CHECK(fit.farPlane == doctest::Approx(30.0f));
        // Points de la sphère dans la vue, à au moins 4 texels du bord.
        for (const glm::vec3 &d : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, 1),
                                   glm::vec3(0, 0, -1), glm::normalize(glm::vec3(1, 1, 1)), glm::normalize(glm::vec3(-1, 1, -1))})
        {
            const glm::vec4 clip = fit.viewProjection * glm::vec4(center + d * radius, 1.0f);
            REQUIRE(clip.w > 0.0f);
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            CHECK(std::abs(ndc.x) < 1.0f - 8.0f / 256.0f);
            CHECK(std::abs(ndc.y) < 1.0f - 8.0f / 256.0f);
            CHECK(ndc.z > 0.0f);
            CHECK(ndc.z < 1.0f);
        }
        CHECK_FALSE(rd::fitSphereFromPoint(center, center, radius, 0.1f, 30.0f, 256).valid);                         // dans la sphère
        CHECK_FALSE(rd::fitSphereFromPoint(center + glm::vec3(0, 1.6f, 0), center, radius, 0.1f, 30.0f, 256).valid); // trop près
        CHECK(rd::fitSphereFromPoint(center + glm::vec3(0, 2.0f * radius, 0), center, radius, 0.1f, 30.0f, 256).valid);
        // Plan proche de la lumière (`spotNear`) au-delà de la surface de la sphère (à 3 m de la lumière) : il couperait l'objet
        // dans sa vue dédiée (le point (3,7 ; 0 ; 1,1), dans la sphère, serait à 3,62 m le long de l'axe) : refusée.
        CHECK_FALSE(rd::fitSphereFromPoint({0, 0, 0}, {4, 0, 3}, 2.0f, 3.65f, 30.0f, 256).valid);
        const rd::ShadowViewFit touching = rd::fitSphereFromPoint({0, 0, 0}, {4, 0, 3}, 2.0f, 2.9f, 30.0f, 256);
        REQUIRE(touching.valid);
        CHECK(touching.nearPlane == doctest::Approx(2.9f));
    }
}

TEST_SUITE("renderer/shadows-gpu")
{
    TEST_CASE("Dedicated shadow under a spot light and under a point light: a view from the light framed on the object, the others keep "
              "theirs (M10 L8, G620)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.spotResolution = 128;
            settings.pointResolution = 64;
            settings.dedicatedResolution = 256;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            rd::Mesh probe = visibilityProbe(scene);
            auto o = rd::Mesh::create(*scene.gpu.device, quadData(0, 2, 2, 4, 2.0f, 1.0f, "ordinary"));
            REQUIRE(o.has_value());
            rd::Mesh ordinary = std::move(*o);
            const auto dedicatedId = scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic);
            REQUIRE(dedicatedId.has_value());
            REQUIRE(scene.shadows->addMeshCaster(ordinary, {{0, 2, 2}, {2, 2, 4}}, rd::CasterMobility::kStatic).has_value());
            REQUIRE(scene.shadows->setCasterDedicated(*dedicatedId, 7, {-4.0f, 2.0f, 0.0f}, 2.9f).has_value());
            scene.lights.setAmbientLight({1, 1, 1}, 0.0f);
            for (const bool point : {false, true})
            {
                INFO("point light ", point);
                rd::Light light =
                    point ? rd::pointLight({.position = {-1.0f, 8.0f, 0.0f}, .range = 30.0f})
                          : rd::spotLight({-1, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(55.0f)), 0.95f, 0.0f, 0.0f);
                light.shadowMode = rd::ShadowMode::kDynamic;
                if (scene.lights.lights().empty())
                {
                    scene.lights.addLight(light);
                }
                else
                {
                    REQUIRE(scene.lights.setLight(0, light).has_value());
                }
                REQUIRE(scene.lights.upload().has_value());
                scene.shadows->setLightParams(0, {.spotNear = 0.5f, .spotRange = 20.0f});
                const rd::ShadowStats s = scene.frame(&probe);
                CHECK(scene.shadows->lightStatus(0) == rd::ShadowStatus::kRealtime);
                CHECK(s.dedicatedViews == 1);
                CHECK(s.views == (point ? 7u : 2u)); // six faces ou un projecteur, et l'ombre dédiée
                // Le carré dédié n'est dessiné que dans sa vue ; l'autre, dans la vue ordinaire (une face du cube : -Y).
                CHECK(s.drawCalls == 2);
                const rd::ShadowGpuData &g = scene.shadows->gpuData();
                CHECK(g.atlas.w == 0.0f); // aucune pour une directionnelle
                CHECK(g.points.y == 1.0f);
                CHECK(g.dedicated[0].params.w == 0.0f); // la lumière 0
                CHECK(g.dedicated[0].params.y > 3.0f);  // proche : près de la surface de la sphère (6,7 m de la lumière, rayon 2,9)
                // Lumière en (-1, 8, 0), carré dédié à 2 m (x de -6 à -2) : ombre au sol de x = -7,67 à -2,33 ; z de -2,67 à 2,67.
                CHECK(scene.red(-4.0f, 0.0f) == 0);
                CHECK(scene.red(-5.5f, 1.5f) == 0);
                CHECK(scene.red(-1.6f, 0.0f) == 255);
                CHECK(scene.red(-4.0f, -3.6f) == 255);
                CHECK(scene.red(1.5f, 4.0f) == 0); // l'ordinaire (x de 0,33 à 3, z de 2,67 à 5,33)
                CHECK(scene.red(4.0f, -4.0f) == 255);
            }
            // La lumière dans la sphère de l'objet : pas d'ombre dédiée possible, l'ombre ordinaire revient.
            REQUIRE(scene.shadows->setCasterDedicated(*dedicatedId, 7, {-1.0f, 6.0f, 0.0f}, 2.5f).has_value());
            const rd::ShadowStats inside = scene.frame(&probe);
            CHECK(inside.dedicatedViews == 0);
            CHECK(inside.drawCalls == 2); // les deux carrés dans la face -Y
            CHECK(scene.red(-4.0f, 0.0f) == 0);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1453 a local light draws only the casters it can light: past its range, neither drawn, nor redrawn for, nor dedicated")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.pointResolution = 128;
            settings.spotResolution = 128;
            settings.dedicatedResolution = 128;
            settings.keepUnchangedViews = true;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            rd::Mesh probe = visibilityProbe(scene);
            scene.lights.setAmbientLight({1, 1, 1}, 0.0f);
            const rd::Aabb unit{glm::vec3(-0.5f), glm::vec3(0.5f)};
            rd::Mesh near = spheresMesh(*scene.gpu.device, {{0, 0, 0}}, 0.5f);
            rd::Mesh far = spheresMesh(*scene.gpu.device, {{0, 0, 0}}, 0.5f);
            const auto nearId = scene.shadows->addMeshCaster(near, unit, rd::CasterMobility::kMovable);
            const auto farId = scene.shadows->addMeshCaster(far, unit, rd::CasterMobility::kMovable);
            REQUIRE(nearId.has_value());
            REQUIRE(farId.has_value());
            const auto place = [&](rd::ShadowFeature::CasterId id, const glm::vec3 &at)
            { REQUIRE(scene.shadows->setCasterPlacement(id, glm::translate(glm::mat4(1.0f), at)).has_value()); };
            place(*nearId, {2.0f, 1.0f, 0.0f});
            place(*farId, {9.0f, 1.0f, 0.0f});
            for (const bool point : {true, false})
            {
                INFO("point light ", point);
                const auto light = [&](float range)
                {
                    rd::Light l = point ? rd::pointLight({.position = {0.0f, 2.0f, 0.0f}, .range = range})
                                        : rd::spotLight({.position = {0.0f, 2.0f, 0.0f},
                                                         .direction = {1.0f, -0.3f, 0.0f},
                                                         .range = range,
                                                         .outerAngleDegrees = 50.0f,
                                                         .innerAngleDegrees = 40.0f});
                    l.shadowMode = rd::ShadowMode::kDynamic;
                    if (scene.lights.lights().empty())
                    {
                        scene.lights.addLight(l);
                    }
                    else
                    {
                        REQUIRE(scene.lights.setLight(0, l).has_value());
                    }
                    REQUIRE(scene.lights.upload().has_value());
                };
                light(30.0f);
                const std::uint32_t both = scene.frame(&probe).drawCalls;
                CHECK(both == (point ? 3u : 2u));           // les deux boules ; la première touche deux faces du cube
                const int shadowed = scene.red(4.0f, 0.0f); // derrière la première boule
                CHECK(shadowed == 0);
                light(6.0f);
                scene.shadows->invalidate();
                CHECK(scene.frame(&probe).drawCalls == both - 1);
                CHECK(scene.red(4.0f, 0.0f) == shadowed);
                // La boule lointaine bouge hors de portée : rien à redessiner. Elle entre dans la portée : dessinée.
                place(*farId, {9.5f, 1.0f, 0.5f});
                CHECK(scene.frame(&probe).viewsUpdated == 0);
                place(*farId, {5.0f, 1.0f, 0.0f});
                CHECK(scene.frame(&probe).drawCalls >= 1);
                place(*farId, {9.0f, 1.0f, 0.0f});
                scene.frame(&probe);
                // Une ombre dédiée hors de portée n'est pas demandée : sa place reste aux autres.
                REQUIRE(scene.shadows->setCasterDedicated(*farId, 7, {9.0f, 1.0f, 0.0f}, 0.6f).has_value());
                CHECK(scene.frame(&probe).dedicatedViews == 0);
                light(30.0f);
                CHECK(scene.frame(&probe).dedicatedViews == 1);
                REQUIRE(scene.shadows->setCasterDedicated(*farId, 0, {}, 0.0f).has_value());
            }
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "Dedicated shadow under a local light: read outside the spot's ordinary tile, cut at the point light's shadow range (M10 L8, G620)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.spotResolution = 128;
            settings.pointResolution = 64;
            settings.dedicatedResolution = 256;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            rd::Mesh probe = visibilityProbe(scene);
            const auto dedicatedId = scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic);
            REQUIRE(dedicatedId.has_value());
            REQUIRE(scene.shadows->setCasterDedicated(*dedicatedId, 7, {-4.0f, 2.0f, 0.0f}, 2.9f).has_value());
            scene.lights.setAmbientLight({1, 1, 1}, 0.0f);

            // Projecteur étroit (15 degrés) en (-1, 8, 0) vers le bas : le cône touche le sol jusqu'à 2,1 m de son axe ; l'objet
            // déborde du cône. Hors de la tuile ordinaire (x = -4, à 3 m de l'axe), l'ombre dédiée est lue quand même.
            rd::Light spot = rd::spotLight({-1, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(15.0f)), 0.99f, 0.0f, 0.0f);
            spot.shadowMode = rd::ShadowMode::kDynamic;
            scene.lights.addLight(spot);
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(0, {.spotNear = 0.5f, .spotRange = 20.0f});
            rd::ShadowStats s = scene.frame(&probe);
            CHECK(s.dedicatedViews == 1);
            CHECK(scene.red(-3.0f, 0.0f) == 0); // dans le cône (pixel de 0,625 m centré en x = -2,8)
            CHECK(scene.red(-4.0f, 0.0f) == 0); // hors de la tuile ordinaire : ombre dédiée
            CHECK(scene.red(-5.5f, 1.5f) == 0);
            CHECK(scene.red(-4.0f, -3.6f) == 255);

            // Ponctuelle au même endroit, portée d'ombre 7,5 m : le sol est à 8 m le long de l'axe de sa face (-Y). L'image dédiée
            // va jusqu'à l'arrière de la sphère (9,6 m) mais la portée de l'ombre vaut pour elle aussi : pas d'ombre au sol.
            rd::Light point = rd::pointLight({.position = {-1.0f, 8.0f, 0.0f}, .range = 30.0f});
            point.shadowMode = rd::ShadowMode::kDynamic;
            REQUIRE(scene.lights.setLight(0, point).has_value());
            REQUIRE(scene.lights.upload().has_value());
            scene.shadows->setLightParams(0, {.spotNear = 0.5f, .spotRange = 7.5f});
            s = scene.frame(&probe);
            CHECK(s.dedicatedViews == 1);
            CHECK(scene.red(-4.0f, 0.0f) == 255);
            CHECK(scene.red(-3.0f, 0.0f) == 255);
            scene.shadows->setLightParams(0, {.spotNear = 0.5f, .spotRange = 20.0f}); // portée qui couvre le sol : l'ombre revient
            s = scene.frame(&probe);
            CHECK(s.dedicatedViews == 1);
            CHECK(scene.red(-4.0f, 0.0f) == 0);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Dedicated shadow of one object of an ObjectSet: drawn alone in its view, left out of the cascades; a reused slot is another "
              "object (M10 L8, G620)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.dedicatedResolution = 256; // l'atlas de 512 garde la place des deux cascades de 256
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            auto instances = rd::InstanceRenderer::create(*scene.gpu.device, *scene.library, *scene.pipelines, shaderDir());
            REQUIRE(instances.has_value());
            auto unit = rd::Mesh::create(*scene.gpu.device, quadData(-1, -1, 1, 1, 0.0f, 1.0f, "unit"));
            REQUIRE(unit.has_value());
            auto meshId = (*instances)->addMesh(*unit);
            REQUIRE(meshId.has_value());
            auto small = rd::Mesh::create(*scene.gpu.device, quadData(-1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, "small"));
            REQUIRE(small.has_value());
            auto smallId = (*instances)->addMesh(*small);
            REQUIRE(smallId.has_value());
            rd::ObjectSet objects;
            const auto add = [&](glm::vec3 at, std::uint32_t mesh = 0xFFFFFFFFu)
            {
                rd::ObjectDesc desc;
                desc.lodMeshes = {mesh != 0xFFFFFFFFu ? mesh : *meshId};
                desc.localBounds = {{-1, 0, -1}, {1, 0, 1}};
                desc.transform = glm::translate(glm::mat4(1.0f), at);
                auto id = objects.add(desc);
                REQUIRE(id.has_value());
                return *id;
            };
            const rd::ObjectId hero = add({-4, 2, 0});
            const rd::ObjectId other = add({-4, 2, 5});
            const auto casters = scene.shadows->addObjectCasters(objects, **instances, rd::CasterMobility::kMovable);
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            rd::ShadowStats s = scene.frame();
            CHECK(s.drawCalls == 2); // un lot par cascade
            CHECK(s.casterInstances == 4);

            CHECK((errorOf(scene.shadows->setCasterDedicated(casters, 3, {-4, 2, 0}, 1.5f)) == orosmo::core::ErrorCode::kUnsupported));
            const auto meshCaster = scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic);
            REQUIRE(meshCaster.has_value());
            CHECK((errorOf(scene.shadows->setObjectDedicated(*meshCaster, hero, 3, {-4, 2, 0}, 1.5f)) ==
                   orosmo::core::ErrorCode::kInvalidArgument));
            scene.shadows->removeCaster(*meshCaster);
            using orosmo::core::ErrorCode;
            CHECK((errorOf(scene.shadows->setObjectDedicated(casters, {99, 0}, 3, {-4, 2, 0}, 1.5f)) == ErrorCode::kNotFound));
            CHECK((errorOf(scene.shadows->setObjectDedicated(casters, hero, 3, {-4, 2, 0}, 0.0f)) == ErrorCode::kInvalidArgument));
            REQUIRE(scene.shadows->setObjectDedicated(casters, hero, 3, {-4, 2, 0}, 1.5f).has_value());
            s = scene.frame();
            CHECK(s.dedicatedViews == 1);
            CHECK(s.drawCalls == 3); // l'autre objet dans chaque cascade, le héros seul dans sa vue
            CHECK(s.casterInstances == 3);
            CHECK(scene.shadows->gpuData().atlas.w == 1.0f);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2)); // ombre dédiée
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 5.0f)), 26, 2)); // ombre ordinaire
            CHECK(scene.red(-4.0f, -5.0f) > kLit);

            REQUIRE(scene.shadows->setObjectDedicated(casters, hero, 0, {}, 0.0f).has_value()); // ordinaire de nouveau
            s = scene.frame();
            CHECK(s.dedicatedViews == 0);
            CHECK(s.drawCalls == 2);
            CHECK(s.casterInstances == 4);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));

            // Un autre objet reprend l'emplacement du héros (autre génération), inscrit dans le même groupe, même sphère, même matrice,
            // mais un autre maillage : l'image dédiée est refaite (génération et maillage dans son empreinte).
            REQUIRE(scene.shadows->setObjectDedicated(casters, hero, 3, {-4, 2, 0}, 1.5f).has_value());
            REQUIRE(scene.shadows->setObjectDedicated(casters, other, 3, {-4, 2, 5}, 1.5f).has_value());
            s = scene.frame();
            CHECK(s.dedicatedViews == 1);
            // Pixels de 0,625 m : (-3,4 ; 0,4) est sous le carré de 2 m seulement, (-4,6 ; -0,4) aussi sous le quart de carré.
            CHECK(near(static_cast<std::uint8_t>(scene.red(-3.4f, 0.4f)), 26, 2));
            REQUIRE(objects.remove(hero).has_value());
            const rd::ObjectId swapped = add({-4, 2, 0}, *smallId);
            CHECK(swapped.index == hero.index);
            REQUIRE(scene.shadows->setObjectDedicated(casters, swapped, 3, {-4, 2, 0}, 1.5f).has_value());
            s = scene.frame();
            CHECK(s.dedicatedUpdated == 1);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.6f, -0.4f)), 26, 2));
            CHECK(scene.red(-3.4f, 0.4f) > kLit); // le quart de carré : plus l'ombre de l'ancien

            // Puis un objet NON inscrit reprend cet emplacement ; le groupe reste servi (l'autre membre) : l'inscription périmée ne
            // l'écarte pas de la vue ordinaire (il projette dans les cascades).
            REQUIRE(objects.remove(swapped).has_value());
            const rd::ObjectId plain = add({-4, 2, 0});
            CHECK(plain.index == hero.index);
            s = scene.frame();
            CHECK(s.dedicatedViews == 1);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-3.4f, 0.4f)), 26, 2));
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 5.0f)), 26, 2));
            scene.gpu.expectNoValidationErrors();
            scene.renderer.reset(); // le plugin référence les objets et les maillages : détruit avant eux
        }
    }

    TEST_CASE("Dedicated shadow cache: a still object is not redrawn; moved, deformed or in another light, it is; its updates enter the "
              "budget (M10 L8, G622)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.dedicatedResolution = 128;
            settings.maxViewUpdatesPerFrame = 1;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            auto o = rd::Mesh::create(*scene.gpu.device, quadData(2, -6, 6, -2, 2.0f, 1.0f, "second"));
            REQUIRE(o.has_value());
            rd::Mesh second = std::move(*o);
            const auto a = scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kMovable);
            const auto b = scene.shadows->addMeshCaster(second, {{2, 2, -6}, {6, 2, -2}}, rd::CasterMobility::kMovable);
            REQUIRE(a.has_value());
            REQUIRE(b.has_value());
            REQUIRE(scene.shadows->setCasterDedicated(*a, 1, {-4, 2, 0}, 2.9f).has_value());
            REQUIRE(scene.shadows->setCasterDedicated(*b, 2, {4, 2, -4}, 2.9f).has_value());
            scene.sun(rd::LightMobility::kStationary, rd::ShadowMode::kCached);
            rd::ShadowStats s = scene.frame(); // les deux dédiées (jamais dessinées : hors budget) et une cascade
            CHECK(s.dedicatedUpdated == 2);
            CHECK(s.viewsUpdated == 3);
            s = scene.frame(); // la seconde cascade
            CHECK(s.viewsUpdated == 1);
            CHECK(s.dedicatedUpdated == 0);
            s = scene.frame(); // rien ne bouge : rien n'est redessiné
            CHECK(s.viewsUpdated == 0);
            CHECK(s.dedicatedUpdated == 0);
            CHECK(s.cacheHits == 4);
            CHECK(s.renderPasses == 0);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, -4.0f)), 26, 2));

            // L'objet bouge (son cadre aussi) : sa seule vue est redessinée, les cascades (qui ne le contiennent pas) gardées.
            REQUIRE(scene.shadows->setCasterPlacement(*a, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 0.5f})).has_value());
            REQUIRE(scene.shadows->setCasterDedicated(*a, 1, {-4, 2, 0.5f}, 2.9f).has_value());
            s = scene.frame();
            CHECK(s.viewsUpdated == 1);
            CHECK(s.dedicatedUpdated == 1);
            // Sommets déformés sans autre matrice (révision) : redessinée aussi.
            REQUIRE(scene.shadows->setCasterRevision(*a, 7).has_value());
            s = scene.frame();
            CHECK(s.dedicatedUpdated == 1);
            s = scene.frame();
            CHECK(s.viewsUpdated == 0);
            // Les deux changent : une seule par image (budget), l'autre attend en gardant son image.
            REQUIRE(scene.shadows->setCasterRevision(*a, 8).has_value());
            REQUIRE(scene.shadows->setCasterRevision(*b, 8).has_value());
            s = scene.frame();
            CHECK(s.dedicatedUpdated == 1);
            CHECK(s.deferred == 1);
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, -4.0f)), 26, 2));
            s = scene.frame();
            CHECK(s.dedicatedUpdated == 1);
            s = scene.frame();
            CHECK(s.viewsUpdated == 0);
            // La lumière tourne : les cadres changent, toutes les vues sont refaites (au rythme du budget).
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kCached, glm::normalize(glm::vec3(0.1f, 1.0f, 0.0f)));
            s = scene.frame();
            CHECK(s.viewsUpdated == 1);
            CHECK(s.deferred == 3);
            CHECK((errorOf(scene.shadows->setCasterRevision(12345, 1)) == orosmo::core::ErrorCode::kNotFound));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Caster that becomes dedicated: the ordinary views drop it the same frame, beyond the budget (M10 L8, G620)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.dedicatedResolution = 128;
            settings.maxViewUpdatesPerFrame = 1;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            const auto a = scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kMovable);
            REQUIRE(a.has_value());
            scene.sun(rd::LightMobility::kStationary, rd::ShadowMode::kCached);
            scene.frame();
            scene.frame(); // budget d'une vue : les deux cascades sont dessinées
            rd::ShadowStats s = scene.frame();
            CHECK(s.viewsUpdated == 0);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            // L'objet bouge de 5 m et devient dédié la même image : sa vue dédiée (première image) ET les deux cascades qui gardaient
            // son ancienne silhouette sont dessinées, malgré le budget d'une vue : pas d'ombre à l'ancienne place.
            REQUIRE(scene.shadows->setCasterPlacement(*a, glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, 5.0f})).has_value());
            REQUIRE(scene.shadows->setCasterDedicated(*a, 1, {-4, 2, 5}, 2.9f).has_value());
            s = scene.frame();
            CHECK(s.dedicatedViews == 1);
            CHECK(s.dedicatedUpdated == 1);
            CHECK(s.viewsUpdated == 3);
            CHECK(s.deferred == 0);
            CHECK(scene.red(-4.0f, 0.0f) > kLit);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 5.0f)), 26, 2));
            s = scene.frame();
            CHECK(s.viewsUpdated == 0);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Dedicated shadows beyond the atlas room: the nearest are served, the others keep the ordinary shadow (M10 L8, G620)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings(); // deux cascades de 256 : deux places de 256 de reste
            settings.dedicatedResolution = 256;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            // 300 groupes : deux tuiles, puis plus aucune place (la recherche s'arrête à la première dédiée sans place).
            constexpr std::uint64_t kGroups = 300;
            for (std::uint64_t g = 1; g <= kGroups; ++g)
            {
                auto id = scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic);
                REQUIRE(id.has_value());
                const float x = -4.0f + 0.01f * static_cast<float>(g); // de plus en plus près de la caméra (0, 10, 0)
                REQUIRE(scene.shadows->setCasterDedicated(*id, g, {x, 2.0f, 0.0f}, 2.9f).has_value());
            }
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            for (int i = 0; i < 2; ++i)
            {
                const rd::ShadowStats s = scene.frame();
                CHECK(s.dedicatedViews == 2);
                CHECK(s.dedicatedDropped == kGroups - 2);
                CHECK(s.dropped == 0); // les cascades gardent leurs tuiles
            }
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Shadow sizes reduced to fit the atlas: one warning in the log per change, not one per frame (M10 L8, G623)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend); // atlas de 512, deux cascades
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            const std::string warning = "is too small for the shadow sizes asked";
            const std::size_t start = logged(warning);
            for (int i = 0; i < 3; ++i)
            {
                CHECK(scene.frame().shrunkViews == 0);
            }
            CHECK(logged(warning) - start == 0);
            // Deux images de 512 par cascade : quatre fois la place de l'atlas.
            scene.shadows->setLightParams(0, {.maxResolution = 512, .splitMoving = true, .movingResolution = 512});
            for (int i = 0; i < 4; ++i)
            {
                CHECK(scene.frame().shrunkViews > 0);
            }
            CHECK(logged(warning) - start == 1);
            const std::size_t later = logged(warning);
            scene.shadows->setLightParams(0, {.maxResolution = 256, .splitMoving = true, .movingResolution = 256}); // tient juste
            for (int i = 0; i < 3; ++i)
            {
                CHECK(scene.frame().shrunkViews == 0);
            }
            CHECK(logged(warning) - later == 0);
            scene.shadows->setLightParams(0, {.maxResolution = 512, .splitMoving = true, .movingResolution = 256});
            for (int i = 0; i < 3; ++i)
            {
                CHECK(scene.frame().shrunkViews > 0);
            }
            CHECK(logged(warning) - later == 1); // de nouveau, une fois : les réductions ont changé
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Shadow sizes reduced to fit the atlas: the same reductions in another order (lights nearer or farther) are not a change "
              "(M10 L8, G623)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend); // atlas de 512
            REQUIRE(scene.gpu.device);
            REQUIRE(scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic).has_value());
            // Deux projecteurs à deux résolutions : quatre images de 512 demandées, toutes réduites à 256.
            for (const float x : {-5.0f, 5.0f})
            {
                rd::Light spot = rd::spotLight({x, 8, 0}, {0, -1, 0}, {1, 1, 1}, 1.0f, std::cos(glm::radians(40.0f)), 0.95f, 0.0f, 0.0f);
                spot.shadowMode = rd::ShadowMode::kDynamic;
                scene.lights.addLight(spot);
            }
            REQUIRE(scene.lights.upload().has_value());
            for (std::size_t i = 0; i < 2; ++i)
            {
                scene.shadows->setLightParams(i, {.maxResolution = 512, .splitMoving = true, .movingResolution = 512});
            }
            const std::string warning = "is too small for the shadow sizes asked";
            const std::size_t start = logged(warning);
            scene.camera.setPosition({-3.0f, 10.0f, 0.0f}); // la lumière 0 la plus proche
            CHECK(scene.frame().shrunkViews == 4);
            CHECK(scene.frame().shrunkViews == 4);
            CHECK(logged(warning) - start == 1);
            scene.camera.setPosition({3.0f, 10.0f, 0.0f}); // la lumière 1 la plus proche : autre ordre, mêmes réductions
            CHECK(scene.frame().shrunkViews == 4);
            CHECK(scene.frame().shrunkViews == 4);
            CHECK(logged(warning) - start == 1);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("Dedicated shadows GPU cost: eight views redrawn and the receivers reading them, at 1280x720, measured with the GPU timers "
              "(M10 L8, G622)")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend, rd::ShadowSettings{}); // réglages par défaut : atlas 4096, quatre cascades, dédiées de 1024
            REQUIRE(scene.gpu.device);
            if (!scene.gpu.device->capabilities().timestampQueries)
            {
                MESSAGE("no timestamp queries: cost not measured");
                continue;
            }
            constexpr std::uint32_t kWidth = 1280;
            constexpr std::uint32_t kHeight = 720;
            scene.renderer->setOutputResolution(kWidth, kHeight);
            scene.camera.setAspect(kWidth, kHeight);
            std::vector<rd::Mesh> balls;
            for (int i = 0; i < 8; ++i)
            {
                const glm::vec3 at(-7.0f + 2.0f * static_cast<float>(i), 1.5f, -3.0f + static_cast<float>(i % 3) * 3.0f);
                balls.push_back(spheresMesh(*scene.gpu.device, {at}, 0.6f));
            }
            std::vector<rd::ShadowFeature::CasterId> ids;
            for (std::size_t i = 0; i < balls.size(); ++i)
            {
                auto id = scene.shadows->addMeshCaster(balls[i], rd::Aabb::empty(), rd::CasterMobility::kMovable);
                REQUIRE(id.has_value());
                ids.push_back(*id);
            }
            scene.sun(rd::LightMobility::kStationary, rd::ShadowMode::kCached, glm::normalize(glm::vec3(-0.4f, 1.0f, 0.2f)));
            const TextureHandle out = scene.gpu.target(Format::kRGBA8Unorm, {kWidth, kHeight}, "shadow.cost");
            rd::ProfilerGpuTimerFactory timers(*scene.gpu.device);
            orosmo::core::Profiler::SetGpuTimerFactory(&timers);
            const GpuTimerReset timersReset;
            const std::string prefix = scene.renderer->renderGraph().profilePrefix();
            const auto ms = [&](const char *pass)
            { return std::chrono::duration<double, std::milli>(orosmo::core::Profiler::GetLastTime(prefix + pass)).count(); };
            // `bump` : une autre révision à chaque image, comme un modèle animé : ses vues sont redessinées à chaque image. Chaque
            // image est attendue (`waitIdle`) : sa mesure est lue tout de suite ; le GPU peut être partagé : 40 images par cas,
            // médiane des 10 dernières lectures.
            struct Cost
            {
                double atlas = 0.0;
                double scene = 0.0;
                std::uint32_t updated = 0;
            };
            const auto median = [](std::vector<double> v)
            {
                std::sort(v.begin(), v.end());
                return v.empty() ? 0.0 : v[v.size() / 2];
            };
            const auto measure = [&](bool dedicated, bool bump)
            {
                for (std::size_t i = 0; i < ids.size(); ++i)
                {
                    const glm::vec3 center(-7.0f + 2.0f * static_cast<float>(i), 1.5f, -3.0f + static_cast<float>(i % 3) * 3.0f);
                    REQUIRE(scene.shadows->setCasterDedicated(ids[i], dedicated ? i + 1 : 0, center, 0.7f).has_value());
                }
                Cost cost;
                std::vector<double> atlas;
                std::vector<double> sceneTimes;
                const int kFrames = tests::measuredFrames(40, 14); // les 10 dernières sont mesurées
                for (int frame = 0; frame < kFrames; ++frame)
                {
                    for (const auto id : ids)
                    {
                        REQUIRE(scene.shadows->setCasterRevision(id, bump ? static_cast<std::uint64_t>(frame + 1) : 0u).has_value());
                    }
                    scene.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            timers.setEncoder(&e);
                            REQUIRE(scene.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE(scene.renderer->setCamera(scene.camera).has_value());
                            REQUIRE(scene.renderer->drawMesh(scene.ground, scene.camera).has_value());
                            REQUIRE(scene.renderer->endFrame({out, Format::kRGBA8Unorm, {kWidth, kHeight}}).has_value());
                            timers.setEncoder(nullptr);
                        });
                    scene.gpu.device->waitIdle();
                    orosmo::core::Profiler::Process();
                    cost.updated = scene.shadows->stats().dedicatedUpdated; // celui de la dernière image
                    if (frame >= kFrames - 10)
                    {
                        atlas.push_back(ms("shadow.atlas"));
                        sceneTimes.push_back(ms("scene"));
                    }
                }
                cost.atlas = median(atlas);
                cost.scene = median(sceneTimes);
                return cost;
            };
            (void)measure(false, true);                 // pipelines et horloges du GPU chauds
            const Cost ordinary = measure(false, true); // les huit boules dans les quatre cascades, redessinées à chaque image
            const Cost moving = measure(true, true);
            const Cost still = measure(true, false);
            CHECK(ordinary.updated == 0);
            CHECK(moving.updated == 8);
            CHECK(still.updated == 0); // immobiles : plus rien à dessiner
            MESSAGE(std::string(tests::backendName(backend)), " 1280x720, 8 dedicated shadows of 1024 redrawn every frame: atlas pass ",
                    moving.atlas, " ms (the same balls in 4 cascades of 1024, no dedicated shadow: ", ordinary.atlas, " ms); scene pass ",
                    moving.scene, " ms reading them (still: ", still.scene, " ms; without dedicated shadows: ", ordinary.scene, " ms)");
            // Mesure seulement : le profileur peut ne rendre aucun échantillon (requête encore en attente) sans défaut des ombres ;
            // le verdict fonctionnel est `dedicatedUpdated` ci-dessus.
            if (!(moving.atlas > 0.0))
            {
                MESSAGE(std::string(tests::backendName(backend)), ": GPU time of the atlas pass unavailable (no sample from the profiler)");
            }
            scene.gpu.expectNoValidationErrors();
        }
    }
}

namespace
{
// M10 L8c : source de casters de test : chaque élément est le maillage `mesh` à sa place (`placements[index]`), dessiné un par un avec
// shadow_caster.vert (la foule, elle, dessine les siens en un appel instancié). Compte les appels du plugin.
struct PlacedSource final : rd::ShadowCasterSource
{
    rd::ShaderLibrary &library;
    rd::PipelineCache &pipelines;
    const rd::Mesh &mesh;
    std::vector<glm::mat4> placements;
    std::vector<std::uint32_t> prepared;
    int prepares = 0;
    std::uint32_t recorded = 0; // éléments dessinés

    PlacedSource(rd::ShaderLibrary &l, rd::PipelineCache &p, const rd::Mesh &m, std::vector<glm::mat4> places)
        : library(l), pipelines(p), mesh(m), placements(std::move(places))
    {
    }
    orosmo::core::Result<> prepareShadowDraws(std::span<const std::uint32_t> items) override
    {
        prepared.assign(items.begin(), items.end());
        ++prepares;
        return {};
    }
    orosmo::core::Result<std::uint32_t> recordShadowDraws(orosmo::rhi::CommandEncoder &e, const glm::mat4 &viewProjection,
                                                          std::uint32_t first, std::uint32_t count) override
    {
        auto program = library.loadGraphics(shaderDir() / "shadow_caster.vert", shaderDir() / "shadow_caster.frag", {});
        if (!program)
            return std::unexpected(program.error());
        rd::GraphicsState state = rd::shadowCasterState();
        for (const auto &layout : mesh.vertexBuffers())
            if (layout.stepRate == orosmo::rhi::VertexStepRate::kVertex)
                state.vertexBuffers.push_back(layout);
        for (const auto &attribute : mesh.vertexAttributes())
            if (attribute.location == 0)
                state.vertexAttributes.push_back(attribute);
        state.debugName = "test.source";
        auto pipeline = pipelines.graphics(**program, state);
        if (!pipeline)
            return std::unexpected(pipeline.error());
        e.setPipeline(*pipeline);
        for (std::uint32_t i = first; i < first + count; ++i)
        {
            const glm::mat4 matrix = viewProjection * placements.at(prepared.at(i));
            e.setPushConstants(std::as_bytes(std::span(&matrix, 1)));
            e.setVertexBuffer(0, mesh.vertexBuffer());
            e.setIndexBuffer(mesh.indexBuffer(), orosmo::rhi::IndexType::kUint32);
            e.drawIndexed(mesh.indexCount(), 1, 0, 0, 0);
        }
        recorded += count;
        return count;
    }
};
} // namespace

TEST_SUITE("renderer/shadows-gpu")
{
    // M10 L8c (G199, G940) : une source de casters (une foule, dans le moteur) : ses éléments projettent à leur place, sont rejetés par
    // vue, gardés par le cache tant que leur révision ne change pas, et l'un d'eux peut avoir son ombre dédiée (dans sa vue seulement).
    TEST_CASE("Shadow casters: a source's items cast where they are, are cached by revision and get their dedicated view (M10 L8c)")
    {
        FOR_EACH_BACKEND(backend)
        {
            rd::ShadowSettings settings = ShadowScene::smallSettings();
            settings.dedicatedResolution = 256;
            ShadowScene scene(backend, settings);
            REQUIRE(scene.gpu.device);
            // Le quad `caster` (x de -6 à -2, à 2 m) : élément 0 à sa place, élément 1 décalé de 8 m (x de 2 à 6).
            PlacedSource source(*scene.library, *scene.pipelines, scene.caster,
                                {glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), glm::vec3(8.0f, 0.0f, 0.0f))});
            const rd::ShadowFeature::CasterId id = scene.shadows->addSourceCaster(source, rd::CasterMobility::kMovable);
            rd::ShadowSourceItem left{.index = 0, .worldBounds = {{-6, 2, -2}, {-2, 2, 2}}, .revision = 1};
            rd::ShadowSourceItem right{.index = 1, .worldBounds = {{2, 2, -2}, {6, 2, 2}}, .revision = 1};
            const std::vector<rd::ShadowSourceItem> both{left, right};
            REQUIRE(scene.shadows->setSourceItems(id, both).has_value());
            scene.sun(rd::LightMobility::kStationary, rd::ShadowMode::kCached);
            rd::ShadowStats stats = scene.frame();
            CHECK(source.prepares == 1);
            CHECK(source.prepared.size() >= 2); // chaque élément dans au moins une cascade
            CHECK(stats.drawCalls >= 4);
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2)); // chacun à sa place
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, 0.0f)), 26, 2));
            CHECK(scene.red(0.0f, 0.0f) > kLit);
            stats = scene.frame();
            CHECK(stats.viewsUpdated == 0); // rien n'a bougé : gardé
            CHECK(source.prepares == 1);
            right.revision = 2; // une autre pose : les vues qui le contiennent sont redessinées
            REQUIRE(scene.shadows->setSourceItems(id, std::vector<rd::ShadowSourceItem>{left, right}).has_value());
            stats = scene.frame();
            CHECK(stats.viewsUpdated > 0);
            CHECK(source.prepares == 2);

            // Ombre dédiée de l'élément 1 : sa vue à lui, il quitte les cascades.
            right.group = 7;
            right.center = {4.0f, 2.0f, 0.0f};
            right.radius = 3.0f;
            REQUIRE(scene.shadows->setSourceItems(id, std::vector<rd::ShadowSourceItem>{left, right}).has_value());
            stats = scene.frame();
            CHECK(stats.dedicatedViews == 1);
            CHECK(std::count(source.prepared.begin(), source.prepared.end(), 1u) == 1);
            CHECK(near(static_cast<std::uint8_t>(scene.red(4.0f, 0.0f)), 26, 4));
            CHECK(near(static_cast<std::uint8_t>(scene.red(-4.0f, 0.0f)), 26, 2));

            // Plus d'élément : plus d'ombre.
            REQUIRE(scene.shadows->setSourceItems(id, {}).has_value());
            stats = scene.frame();
            CHECK(stats.dedicatedViews == 0);
            CHECK(scene.red(-4.0f, 0.0f) > kLit);
            CHECK(scene.red(4.0f, 0.0f) > kLit);

            // Refus : caster inconnu ou d'une autre sorte, sphère vide ; réglages propres aux maillages.
            auto mesh = scene.shadows->addMeshCaster(scene.caster, {{-6, 2, -2}, {-2, 2, 2}}, rd::CasterMobility::kStatic);
            REQUIRE(mesh.has_value());
            CHECK((scene.shadows->setSourceItems(*mesh, both).error().code == orosmo::core::ErrorCode::kNotFound));
            CHECK((scene.shadows->setSourceItems(9999, both).error().code == orosmo::core::ErrorCode::kNotFound));
            rd::ShadowSourceItem empty = left;
            empty.group = 3;
            CHECK((scene.shadows->setSourceItems(id, std::vector<rd::ShadowSourceItem>{empty}).error().code ==
                   orosmo::core::ErrorCode::kInvalidArgument));
            CHECK((scene.shadows->setCasterDedicated(id, 1, {0, 0, 0}, 1.0f).error().code == orosmo::core::ErrorCode::kUnsupported));
            CHECK((scene.shadows->setCasterRevision(id, 1).error().code == orosmo::core::ErrorCode::kNotFound));
            scene.shadows->removeCaster(id);
            scene.frame();
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1482 casters of one geometry are drawn together: one call per view for a repeated mesh, same shadows as one by one")
    {
        FOR_EACH_BACKEND(backend)
        {
            ShadowScene scene(backend);
            REQUIRE(scene.gpu.device);
            scene.sun(rd::LightMobility::kDynamic, rd::ShadowMode::kDynamic);
            auto tile = rd::Mesh::create(*scene.gpu.device, quadData(-0.7f, -0.7f, 0.7f, 0.7f, 2.0f, 1.0f, "tile"));
            REQUIRE(tile.has_value());
            rd::MeshPool pool;
            std::vector<rd::Mesh> sizes;
            sizes.reserve(5);
            std::vector<rd::ShadowFeature::CasterId> ids;
            const auto add = [&](const rd::Mesh &mesh, const glm::vec3 &at)
            {
                auto id = scene.shadows->addMeshCaster(mesh, rd::Aabb::empty(), rd::CasterMobility::kMovable);
                REQUIRE(id.has_value());
                REQUIRE(scene.shadows->setCasterPlacement(*id, glm::translate(glm::mat4(1.0f), at)).has_value());
                ids.push_back(*id);
            };
            for (int i = 0; i < 12; ++i)
            {
                add(*tile, {-6.0f + 4.0f * static_cast<float>(i % 4), 0.0f, -4.0f + 4.0f * static_cast<float>(i / 4)});
            }
            for (int i = 0; i < 5; ++i)
            {
                const float half = 0.3f + 0.1f * static_cast<float>(i);
                auto mesh = pool.create(*scene.gpu.device, quadData(-half, -half, half, half, 1.5f, 1.0f, "size"));
                REQUIRE(mesh.has_value());
                sizes.push_back(std::move(*mesh));
                add(sizes.back(), {-6.0f + 3.0f * static_cast<float>(i), 0.0f, 7.0f});
            }
            add(*tile, {400.0f, 0.0f, 0.0f}); // boîte tenue par le maillage (G1480) : hors de toutes les vues
            const auto all = [&](rd::TransparentShadowMode mode)
            {
                for (const auto id : ids)
                {
                    REQUIRE(scene.shadows->setCasterTransparency(id, {mode, 1.0f, 0.5f}).has_value());
                }
                return scene.frame();
            };
            const auto image = [&]
            {
                std::vector<int> pixels;
                for (int y = 0; y < static_cast<int>(kSize); ++y)
                {
                    for (int x = 0; x < static_cast<int>(kSize); ++x)
                    {
                        pixels.push_back(rgba(scene.gpu.pixel(scene.out, x, y))[0]);
                    }
                }
                return pixels;
            };
            // Masqué au-dessus du seuil : la même ombre, une matrice en push constants et un appel par objet.
            const rd::ShadowStats one = all(rd::TransparentShadowMode::kMasked);
            const auto expected = image();
            CHECK(one.drawCalls == one.casterInstances);
            const rd::ShadowStats merged = all(rd::TransparentShadowMode::kFull);
            CHECK(image() == expected);
            CHECK(merged.casterInstances == one.casterInstances);
            CHECK(merged.casterInstances <= 2u * 17u); // le dernier est écarté
            CHECK(merged.casterInstances >= 17u);
            CHECK(merged.drawCalls <= 2u * 6u); // le carreau répété, puis un appel par taille
            CHECK(scene.red(-6.0f, -4.0f) < scene.red(-4.0f, -4.0f));
            // Deux dispositions de sommets dans les mêmes tampons (`MeshPlacement`) : chacune garde son pas, avec ou sans regroupement.
            {
                rd::MeshData wide = quadData(-0.7f, -0.7f, 0.7f, 0.7f, 2.0f, 1.0f, "wide");
                rd::MeshData narrow = wide; // positions seules, rangées après le premier
                narrow.name = "narrow";
                narrow.attributeSizes = {3};
                narrow.vertices = {-0.7f, 2.0f, -0.7f, 0.7f, 2.0f, -0.7f, 0.7f, 2.0f, 0.7f, -0.7f, 2.0f, 0.7f};
                std::vector<float> both = wide.vertices;
                both.insert(both.end(), narrow.vertices.begin(), narrow.vertices.end());
                const auto buffer = [&](orosmo::rhi::BufferUsage usage, std::span<const std::byte> bytes)
                {
                    orosmo::rhi::BufferDesc desc;
                    desc.size = bytes.size();
                    desc.usage = usage | orosmo::rhi::BufferUsage::kCopyDst;
                    auto made = rd::GpuBuffer::create(*scene.gpu.device, desc, bytes);
                    REQUIRE(made.has_value());
                    return std::make_shared<rd::GpuBuffer>(std::move(*made));
                };
                rd::MeshPlacement place;
                place.vertices = buffer(orosmo::rhi::BufferUsage::kVertex, std::as_bytes(std::span(both)));
                place.indices = buffer(orosmo::rhi::BufferUsage::kIndex, std::as_bytes(std::span(wide.indices)));
                auto first = rd::Mesh::create(*scene.gpu.device, wide, &place);
                place.firstVertex = static_cast<std::uint32_t>(wide.vertices.size() / 3);
                auto second = rd::Mesh::create(*scene.gpu.device, narrow, &place);
                REQUIRE(first.has_value());
                REQUIRE(second.has_value());
                add(*first, {-4.0f, 0.0f, -7.0f});
                add(*second, {4.0f, 0.0f, -7.0f});
                scene.frame();
                CHECK(scene.red(-4.0f, -7.0f) < scene.red(0.0f, -7.0f));
                CHECK(scene.red(4.0f, -7.0f) == scene.red(-4.0f, -7.0f));
                scene.shadows->removeCaster(ids.back());
                ids.pop_back();
                scene.shadows->removeCaster(ids.back());
                ids.pop_back();
            }
            // Une ombre retirée au milieu de la suite ne déplace pas les autres.
            REQUIRE(scene.shadows->setCasterTransparency(ids[5], {rd::TransparentShadowMode::kNone, 1.0f, 0.5f}).has_value());
            scene.frame();
            CHECK(scene.red(-2.0f, 0.0f) > scene.red(-6.0f, 0.0f));
            scene.gpu.expectNoValidationErrors();
        }
    }
}
