// M10 bis L12 (REN-15, REN-16) : éclairage global à plusieurs grilles, références CPU (suite « renderer/gi/grids », sans GPU).
// Ordre de lecture (la plus fine d'abord, puis l'ordre d'ajout), mélange (fondu d'une demi-cellule, une seule grille telle
// quelle), défilement d'une cascade (sondes gardées, seules les tranches entrées), ordonnanceur partagé (budget, `rebuild`,
// `relocate`), fichier « OGBL » v2 à plusieurs « OGIV ». Les cas GPU (OpenGL, Vulkan) sont à la fin de gi_tests.cpp.
#include <doctest/doctest.h>

#include <orosmo/core/container.hpp>
#include <orosmo/renderer/baked_lighting.hpp>
#include <orosmo/renderer/gi_cascade.hpp>
#include <orosmo/renderer/probe_scheduler.hpp>
#include <orosmo/renderer/probe_volume.hpp>

#include "renderer/repo_paths.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <iterator>
#include <span>
#include <set>
#include <string>
#include <vector>

namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

// Grille dont toutes les sondes sont valides, d'irradiance uniforme `color`, rien ne cache rien (moments très loin).
rd::IrradianceVolumeData constantVolume(const rd::IrradianceVolumeDesc &desc, const glm::vec3 &color)
{
    auto layout = rd::IrradianceVolumeLayout::create(desc);
    REQUIRE(layout.has_value());
    rd::IrradianceVolumeData data = rd::IrradianceVolumeData::empty(*layout);
    for (std::uint32_t p = 0; p < layout->probeCount(); ++p)
    {
        data.irradiance[p] = rd::ShIrradiance::uniform(color);
        data.state[p] = rd::kProbeValid;
    }
    for (glm::vec2 &m : data.visibility)
    {
        m = glm::vec2(1000.0f, 1000.0f * 1000.0f);
    }
    return data;
}

core::ContainerReadOptions ogblOptions()
{
    core::ContainerReadOptions options;
    const char magic[8] = {'O', 'G', 'B', 'L', 2, 0, 0, 0};
    std::copy(std::begin(magic), std::end(magic), std::begin(options.magic));
    options.readerVersion = 2;
    return options;
}

bool sameBits(const glm::vec3 &a, const glm::vec3 &b) { return std::memcmp(&a, &b, sizeof a) == 0; }

const glm::vec3 kUp(0.0f, 1.0f, 0.0f);
const glm::vec3 kRed(0.8f, 0.1f, 0.1f);
const glm::vec3 kGreen(0.1f, 0.7f, 0.2f);
const glm::vec3 kBlue(0.1f, 0.2f, 0.9f);

} // namespace

TEST_SUITE("renderer/gi/grids")
{
    TEST_CASE("M10bis-L12 grid priority: the finest grid first, then the order of addition (stable, the same on every machine)")
    {
        const std::vector<float> cells = {1.0f, 0.5f, 2.0f, 0.5f, 1.0f};
        CHECK(rd::giGridPriority(cells) == std::vector<std::uint32_t>{1, 3, 0, 4, 2});
        CHECK(rd::giGridPriority(std::vector<float>{}).empty());
        CHECK(rd::giGridPriority(std::vector<float>{0.3f}) == std::vector<std::uint32_t>{0});
        CHECK(rd::kMaxGiVolumes == 8);
        CHECK(rd::kMaxGiCascades == 4);
        CHECK(rd::kMaxGiGrids == 12);
        // Revue de la PR #148 : la borne des shaders (gi_common.glsl) est celle du C++.
        std::ifstream glsl(tests::repoRoot(__FILE__) / "shaders" / "rhi" / "gi_common.glsl");
        REQUIRE(glsl.good());
        std::stringstream text;
        text << glsl.rdbuf();
        const std::string source = text.str();
        // Recherche simple (std::regex : faux avertissement maybe-uninitialized de GCC 13 avec ASan et -O3).
        const std::string name = "#define OROSMO_GI_MAX_GRIDS";
        const std::size_t at = source.find(name);
        REQUIRE(at != std::string::npos);
        const std::size_t digits = source.find_first_of("0123456789", at + name.size());
        REQUIRE(digits != std::string::npos);
        std::uint32_t value = 0;
        const auto parsed = std::from_chars(source.data() + digits, source.data() + source.size(), value);
        REQUIRE((parsed.ec == std::errc{}));
        CHECK(value == rd::kMaxGiGrids);
    }

    TEST_CASE("M10bis-L12 grid blend (CPU reference of giIrradiance): one grid gives exactly the L6 sample; inside the finer volume "
              "its value alone; half a cell outside it the coarser one; between, the blend over half a cell; equal spacings: the first "
              "added wins")
    {
        const rd::IrradianceVolumeData coarse = constantVolume({.boxMin = glm::vec3(-4.0f), .boxMax = glm::vec3(4.0f), .spacing = 1.0f}, kGreen);
        const rd::IrradianceVolumeData fine = constantVolume({.boxMin = glm::vec3(-1.0f), .boxMax = glm::vec3(1.0f), .spacing = 0.5f}, kRed);
        constexpr float kNormalBias = 0.2f;
        constexpr float kViewBias = 0.3f;
        const glm::vec3 toEye(0.0f, 0.0f, 1.0f);

        // Une seule grille : le même résultat que sampleIrradianceVolume (bit pour bit), décalages en part de la cellule.
        for (const glm::vec3 p : {glm::vec3(0.1f, 0.2f, 0.3f), glm::vec3(3.9f, -2.0f, 1.0f), glm::vec3(4.3f, 0.0f, 0.0f)})
        {
            const rd::VolumeSample one = rd::sampleIrradianceVolume(coarse, p, kUp, toEye, kNormalBias * 1.0f, kViewBias * 1.0f);
            const rd::VolumeSample many = rd::sampleIrradianceVolumes(std::span(&coarse, 1), p, kUp, toEye, kNormalBias, kViewBias);
            CHECK(sameBits(one.irradiance, many.irradiance));
            CHECK(one.weight == many.weight);
        }

        // Ordre d'ajout grossier puis fin : le fin l'emporte quand même (plus petite cellule).
        const std::vector<rd::IrradianceVolumeData> both = {coarse, fine};
        const rd::VolumeSample inside = rd::sampleIrradianceVolumes(both, {0.2f, 0.3f, -0.1f}, kUp, toEye, kNormalBias, kViewBias);
        CHECK(inside.weight == 1.0f);
        CHECK(sameBits(inside.irradiance, rd::sampleIrradianceVolume(fine, {0.2f, 0.3f, -0.1f}, kUp, toEye, 0.1f, 0.15f).irradiance));
        CHECK(inside.irradiance.r == doctest::Approx(kRed.r).epsilon(1e-4));

        // Hors du fin d'au moins une demi-cellule (0,25 m) : le grossier seul.
        const rd::VolumeSample outside = rd::sampleIrradianceVolumes(both, {1.3f, 0.0f, 0.0f}, kUp, toEye, kNormalBias, kViewBias);
        CHECK(outside.weight == 1.0f);
        CHECK(outside.irradiance.g == doctest::Approx(kGreen.g).epsilon(1e-4));
        CHECK(outside.irradiance.r == doctest::Approx(kGreen.r).epsilon(1e-4));

        // À un huitième de cellule du bord (fin : 0,0625 m) : poids du fin 0,75, le grossier prend le quart laissé.
        const glm::vec3 border(1.0625f, 0.0f, 0.0f);
        const rd::VolumeSample blended = rd::sampleIrradianceVolumes(both, border, kUp, toEye, kNormalBias, kViewBias);
        CHECK(blended.weight == doctest::Approx(1.0f));
        const glm::vec3 expected = kRed * 0.75f + kGreen * 0.25f;
        CHECK(blended.irradiance.r == doctest::Approx(expected.r).epsilon(1e-3));
        CHECK(blended.irradiance.g == doctest::Approx(expected.g).epsilon(1e-3));
        // Continu à travers la bande : de rouge (bord) à vert (demi-cellule), sans saut.
        float previous = 1.0f;
        for (int i = 0; i <= 10; ++i)
        {
            const float x = 1.0f + 0.025f * static_cast<float>(i);
            const rd::VolumeSample s = rd::sampleIrradianceVolumes(both, {x, 0.0f, 0.0f}, kUp, toEye, kNormalBias, kViewBias);
            const float redShare = (s.irradiance.r - kGreen.r) / (kRed.r - kGreen.r);
            CHECK(redShare <= previous + 1e-4f);
            CHECK(std::abs(redShare - std::max(0.0f, 1.0f - (x - 1.0f) / 0.25f)) < 2e-3f);
            previous = redShare;
        }

        // Hors de tout : poids 0 (repli sur l'ambiante).
        CHECK(rd::sampleIrradianceVolumes(both, {9.0f, 0.0f, 0.0f}, kUp, toEye, kNormalBias, kViewBias).weight == 0.0f);

        // Même espacement : le premier ajouté l'emporte là où ils se chevauchent.
        const rd::IrradianceVolumeData blue = constantVolume({.boxMin = glm::vec3(-1.0f), .boxMax = glm::vec3(1.0f), .spacing = 0.5f}, kBlue);
        const std::vector<rd::IrradianceVolumeData> redFirst = {fine, blue};
        const std::vector<rd::IrradianceVolumeData> blueFirst = {blue, fine};
        CHECK(rd::sampleIrradianceVolumes(redFirst, {0.1f, 0.1f, 0.1f}, kUp, toEye, kNormalBias, kViewBias).irradiance.r ==
              doctest::Approx(kRed.r).epsilon(1e-4));
        CHECK(rd::sampleIrradianceVolumes(blueFirst, {0.1f, 0.1f, 0.1f}, kUp, toEye, kNormalBias, kViewBias).irradiance.b ==
              doctest::Approx(kBlue.b).epsilon(1e-4));

        // Une grille sans sonde utilisable (vide) laisse la place à la suivante.
        auto emptyLayout = rd::IrradianceVolumeLayout::create({.boxMin = glm::vec3(-1.0f), .boxMax = glm::vec3(1.0f), .spacing = 0.25f});
        REQUIRE(emptyLayout.has_value());
        const std::vector<rd::IrradianceVolumeData> withEmpty = {rd::IrradianceVolumeData::empty(*emptyLayout), coarse};
        const rd::VolumeSample skipped = rd::sampleIrradianceVolumes(withEmpty, {0.1f, 0.1f, 0.1f}, kUp, toEye, kNormalBias, kViewBias);
        CHECK(skipped.weight == 1.0f);
        CHECK(skipped.irradiance.g == doctest::Approx(kGreen.g).epsilon(1e-4));

        // accumulateGridSample : la première grille telle quelle, la suivante sur la part laissée.
        rd::VolumeSample acc;
        rd::accumulateGridSample(acc, {.irradiance = kRed, .weight = 0.5f});
        CHECK(sameBits(acc.irradiance, kRed));
        rd::accumulateGridSample(acc, {.irradiance = kGreen, .weight = 0.5f});
        CHECK(acc.weight == doctest::Approx(0.75f));
        CHECK(acc.irradiance.g == doctest::Approx((kRed.g * 0.5f + kGreen.g * 0.25f) / 0.75f));
        rd::accumulateGridSample(acc, {.irradiance = kBlue, .weight = 0.0f});
        CHECK(acc.weight == doctest::Approx(0.75f));
    }

    TEST_CASE("M10bis-L12 cascade scrolling: the box follows the camera a cell at a time; the probes that stay keep their storage "
              "and their world position, only the slices that come in are new; a jump of a whole box renews everything")
    {
        rd::GiCascadeGrid cascade(0.5f, 8);
        CHECK(cascade.probeCount() == 512);
        CHECK_FALSE(cascade.placed());
        std::vector<std::uint32_t> entered;
        REQUIRE(cascade.recenter({0.1, 1.2, -0.3}, entered));
        CHECK(entered.size() == 512); // premier placement : toutes
        CHECK(cascade.placed());
        // La caméra au milieu de la boîte, à une cellule près.
        const glm::dvec3 center = cascade.boxMin() + glm::dvec3(3.5 * 0.5);
        CHECK(std::abs(center.x - 0.1) <= 0.5);
        CHECK(std::abs(center.y - 1.2) <= 0.5);
        CHECK(std::abs(center.z + 0.3) <= 0.5);
        // Même cellule : rien ne bouge.
        CHECK_FALSE(cascade.recenter({0.2, 1.3, -0.4}, entered));
        CHECK(entered.empty());

        // Positions de toutes les sondes avant le pas, par rangement.
        std::vector<glm::dvec3> before(512);
        for (std::uint32_t s = 0; s < 512; ++s)
        {
            before[s] = cascade.probePosition(s);
        }
        // Un pas d'une cellule en x : une tranche de 8 × 8 sondes entre (x logique 7), les autres gardent rangement et position.
        REQUIRE(cascade.recenter({0.6, 1.2, -0.3}, entered));
        CHECK(entered.size() == 64);
        CHECK(std::ranges::is_sorted(entered));
        const std::set<std::uint32_t> fresh(entered.begin(), entered.end());
        for (std::uint32_t s = 0; s < 512; ++s)
        {
            const glm::ivec3 logical = cascade.logicalCoords(s);
            CHECK(cascade.storageIndex(logical) == s); // aller-retour du rangement torique
            if (fresh.contains(s))
            {
                CHECK(logical.x == 7);
                CHECK(cascade.probePosition(s).x == doctest::Approx(before[s].x + 4.0)); // la tranche quittée revient de l'autre côté
            }
            else
            {
                CHECK(cascade.probePosition(s) == before[s]);
            }
        }
        // Un pas en diagonale (x et z) : deux tranches, 64 + 64 − 8 sondes.
        REQUIRE(cascade.recenter({1.1, 1.2, 0.2}, entered));
        CHECK(entered.size() == 120);
        // Un pas en arrière en y : une tranche (y logique 0).
        REQUIRE(cascade.recenter({1.1, 0.7, 0.2}, entered));
        CHECK(entered.size() == 64);
        for (const std::uint32_t s : entered)
        {
            CHECK(cascade.logicalCoords(s).y == 0);
        }
        // Saut d'au moins une boîte : tout est nouveau.
        REQUIRE(cascade.recenter({100.0, 0.7, 0.2}, entered));
        CHECK(entered.size() == 512);
        // Coordonnées négatives et loin de l'origine : le rangement reste dans [0, 512).
        REQUIRE(cascade.recenter({-12345.25, -3.0, 777.5}, entered));
        for (std::uint32_t s = 0; s < 512; ++s)
        {
            const glm::ivec3 logical = cascade.logicalCoords(s);
            CHECK(glm::all(glm::greaterThanEqual(logical, glm::ivec3(0))));
            CHECK(glm::all(glm::lessThan(logical, glm::ivec3(8))));
        }
        // Réglages : 4 cascades au plus, désactivées par défaut.
        CHECK(rd::GiCascadeSettings{}.count == 0);
        CHECK(rd::validateCascades({}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 5}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 2, .scale = 1.0f}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 2, .spacing = 0.0f}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 2, .probesPerAxis = 3}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 2, .probesPerAxis = 17}).has_value());
        CHECK(rd::validateCascades({.count = 4, .spacing = 0.25f, .scale = 3.0f, .probesPerAxis = 16}).has_value());
    }

    TEST_CASE("M10bis-L12 cascade limits (review of PR #148): an empty grid has no scroll; the scroll stays in [0, n) with negative "
              "origins; a move of 2^31 cells is a jump (no int overflow); spacings that overflow at a coarser level are refused; the "
              "visibility atlas of UINT32_MAX probes")
    {
        // Grille vide (GiCascadeGrid{}) : pas de modulo par zéro.
        const rd::GiCascadeGrid none;
        CHECK(none.scroll() == glm::ivec3(0));
        std::vector<std::uint32_t> entered;
        rd::GiCascadeGrid empty;
        CHECK_FALSE(empty.recenter({1.0, 2.0, 3.0}, entered));
        CHECK(empty.scroll() == glm::ivec3(0));

        // Origines négatives : décalage torique dans [0, n) sur chaque axe (le modulo GLSL ne voit jamais d'indice négatif).
        rd::GiCascadeGrid cascade(0.5f, 6);
        for (const glm::dvec3 camera : {glm::dvec3(-0.1, -7.3, -1000.2), glm::dvec3(-3.0, 4.0, -0.01), glm::dvec3(-1e6, -2.5e5, 3.3)})
        {
            (void)cascade.recenter(camera, entered);
            REQUIRE(cascade.origin().x < 0);
            const glm::ivec3 scroll = cascade.scroll();
            CHECK(glm::all(glm::greaterThanEqual(scroll, glm::ivec3(0))));
            CHECK(glm::all(glm::lessThan(scroll, glm::ivec3(6))));
        }

        // De −2^30 à +2^30 cellules (bornes de originFor) : écart de 2^31, un saut (toute la cascade), sans débordement d'int.
        rd::GiCascadeGrid wide(1.0f, 8);
        REQUIRE(wide.recenter({-1e12, 0.0, 0.0}, entered));
        const int low = wide.origin().x;
        REQUIRE(wide.recenter({1e12, 0.0, 0.0}, entered));
        CHECK(std::int64_t{wide.origin().x} - std::int64_t{low} == std::int64_t{1} << 31);
        CHECK(entered.size() == 512);
        // Et le retour : un saut aussi.
        REQUIRE(wide.recenter({-1e12, 0.0, 0.0}, entered));
        CHECK(entered.size() == 512);

        // Espacement du niveau k = spacing × scale^k : fini pour chaque niveau, boîte comprise.
        CHECK_FALSE(rd::validateCascades({.count = 2, .spacing = 1e20f, .scale = 1e20f}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 1, .spacing = 1e38f, .probesPerAxis = 16}).has_value());
        CHECK(rd::validateCascades({.count = 1, .spacing = 1e20f, .scale = 1e20f}).has_value()); // un seul niveau : fini
        // `scale` NaN ou infini refusé d'emblée, même pour une seule cascade (revue de la PR #148).
        CHECK_FALSE(rd::validateCascades({.count = 1, .scale = std::numeric_limits<float>::quiet_NaN()}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 1, .scale = std::numeric_limits<float>::infinity()}).has_value());
        CHECK_FALSE(rd::validateCascades({.count = 1, .spacing = std::numeric_limits<float>::quiet_NaN()}).has_value());

        // Atlas de visibilité : quotient et reste (pas de débordement près de UINT32_MAX).
        CHECK(rd::giVisibilityAtlasSize(0) == glm::uvec2(rd::kGiVisibilityTile));
        CHECK(rd::giVisibilityAtlasSize(64) == glm::uvec2(64 * rd::kGiVisibilityTile, rd::kGiVisibilityTile));
        CHECK(rd::giVisibilityAtlasSize(65) == glm::uvec2(64 * rd::kGiVisibilityTile, 2 * rd::kGiVisibilityTile));
        CHECK(rd::giVisibilityAtlasSize(UINT32_MAX) == glm::uvec2(64 * rd::kGiVisibilityTile, 67108864u * rd::kGiVisibilityTile));
    }

    TEST_CASE("M10bis-L12 shared scheduler: one budget for all the grids; distance counted in cells of each grid; rebuild keeps the "
              "state of the grids that stay; relocate asks captures only for the moved probes")
    {
        // Deux grilles bout à bout : 8 sondes à 1 m (unité 1) puis 8 sondes à 4 m (unité 4).
        std::vector<glm::vec3> positions;
        std::vector<float> units;
        for (int i = 0; i < 8; ++i)
        {
            positions.emplace_back(static_cast<float>(i), 0.0f, 0.0f);
            units.push_back(1.0f);
        }
        for (int i = 0; i < 8; ++i)
        {
            positions.emplace_back(4.0f * static_cast<float>(i), 10.0f, 0.0f);
            units.push_back(4.0f);
        }
        rd::ProbeScheduler scheduler;
        scheduler.reset(positions, units);
        const rd::ProbeScheduleSettings settings{.budget = 4, .mode = rd::GiUpdateMode::kOnChange, .convergencePasses = 2};
        std::vector<std::uint32_t> batch;
        std::uint32_t frames = 0;
        std::uint32_t captures = 0;
        bool sawBoth = false;
        while (scheduler.active() && frames < 100)
        {
            scheduler.select(settings, {.position = {0.0f, 5.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f}, batch);
            CHECK(batch.size() <= 4); // un seul budget pour les deux grilles
            CHECK(std::set<std::uint32_t>(batch.begin(), batch.end()).size() == batch.size());
            const bool first = std::ranges::any_of(batch, [](std::uint32_t i) { return i < 8; });
            const bool second = std::ranges::any_of(batch, [](std::uint32_t i) { return i >= 8; });
            sawBoth = sawBoth || (first && second);
            captures += static_cast<std::uint32_t>(batch.size());
            ++frames;
        }
        CHECK_FALSE(scheduler.active());
        CHECK(frames == 8); // 16 sondes × 2 passages / 4 par image
        CHECK(captures == 32);
        CHECK(sawBoth); // la grille lâche (unité 4) n'attend pas que la fine soit finie

        // Une grille de plus : les deux premières gardent leur état (convergées), seule la nouvelle attend des captures.
        std::vector<glm::vec3> more = positions;
        std::vector<float> moreUnits = units;
        std::vector<std::int64_t> from;
        for (std::int64_t i = 0; i < 16; ++i)
        {
            from.push_back(i);
        }
        for (int i = 0; i < 4; ++i)
        {
            more.emplace_back(static_cast<float>(i), -5.0f, 0.0f);
            moreUnits.push_back(0.5f);
            from.push_back(-1);
        }
        scheduler.rebuild(more, moreUnits, from);
        CHECK(scheduler.active());
        std::set<std::uint32_t> taken;
        frames = 0;
        while (scheduler.active() && frames < 100)
        {
            scheduler.select(settings, {.position = {0.0f, 0.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f}, batch);
            for (const std::uint32_t i : batch)
            {
                taken.insert(i);
            }
            CHECK(scheduler.pendingCount() <= 4);
            ++frames;
        }
        CHECK(frames == 2); // 4 sondes × 2 passages / 4 par image
        for (std::uint32_t i = 16; i < 20; ++i)
        {
            CHECK(taken.contains(i));
        }

        // Endormi, trois sondes déplacées (cascade qui défile) : seules elles sont demandées, 1 capture chacune (passesDone = 1).
        const std::vector<std::uint32_t> moved = {2, 9, 17};
        const std::vector<glm::vec3> where = {{2.0f, 0.0f, 8.0f}, {4.0f, 10.0f, 8.0f}, {1.0f, -5.0f, 8.0f}};
        scheduler.relocate(moved, where, 1);
        CHECK(scheduler.active());
        scheduler.select(settings, {.position = {0.0f, 0.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f}, batch);
        CHECK(scheduler.pendingCount() == 0);
        for (const std::uint32_t i : moved)
        {
            CHECK(std::ranges::find(batch, i) != batch.end()); // les trois d'abord (les autres ne sont pas en attente)
            CHECK(scheduler.passes(i) == 2);
        }
        CHECK_FALSE(scheduler.active()); // tout de suite rendormi : les autres sondes n'ont rien demandé

        // Revue de la PR #148 : reconstruit endormi (sondes gardées, toutes convergées) : aucune sonde en attente.
        std::vector<std::int64_t> same(from.size());
        for (std::size_t i = 0; i < same.size(); ++i)
        {
            same[i] = static_cast<std::int64_t>(i);
        }
        scheduler.rebuild(more, moreUnits, same);
        CHECK_FALSE(scheduler.active());
        CHECK(scheduler.pendingCount() == 0);
    }

    TEST_CASE("M10bis-L12 sequential selection (prioritizeCamera false, review of PR #148): kOnChange takes the waiting probes first "
              "(moved probes do not wait for a full round of converged ones), then completes the batch; a plain convergence keeps the "
              "round order; kContinuous keeps the full round")
    {
        std::vector<glm::vec3> positions;
        for (int i = 0; i < 64; ++i)
        {
            positions.emplace_back(static_cast<float>(i), 0.0f, 0.0f);
        }
        const rd::ProbeScheduleView view{.position = {0.0f, 0.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f};
        rd::ProbeScheduleSettings settings{.budget = 3, .mode = rd::GiUpdateMode::kOnChange, .convergencePasses = 2,
                                           .prioritizeCamera = false};
        rd::ProbeScheduler scheduler;
        scheduler.reset(positions, {});
        std::vector<std::uint32_t> batch;
        // Convergence ordinaire : le tour 0, 1, 2… dans l'ordre, lot complet jusqu'au bout (64 × 2 / 3 : 43 images, la dernière
        // complétée par des sondes déjà convergées, comme le tour complet d'avant).
        std::uint32_t expected = 0;
        int frames = 0;
        while (scheduler.active() && frames < 100)
        {
            scheduler.select(settings, view, batch);
            REQUIRE(batch.size() == 3);
            for (const std::uint32_t i : batch)
            {
                CHECK(i == expected);
                expected = (expected + 1) % 64;
            }
            ++frames;
        }
        CHECK(frames == 43);
        // Deux sondes déplacées loin du curseur : prises à l'image suivante, pas après un tour des 62 convergées.
        const std::vector<std::uint32_t> moved = {10, 50};
        const std::vector<glm::vec3> where = {{10.0f, 0.0f, 8.0f}, {50.0f, 0.0f, 8.0f}};
        scheduler.relocate(moved, where, 0);
        scheduler.select(settings, view, batch);
        REQUIRE(batch.size() == 3);
        CHECK(batch[0] == 10);
        CHECK(batch[1] == 50);
        CHECK(scheduler.passes(10) == 1);
        CHECK(scheduler.passes(50) == 1);
        scheduler.select(settings, view, batch);
        CHECK(std::ranges::find(batch, 10u) != batch.end());
        CHECK(std::ranges::find(batch, 50u) != batch.end());
        CHECK_FALSE(scheduler.active());
        CHECK(scheduler.pendingCount() == 0);

        // Exemple de la revue de la PR #148 : 8 sondes, budget 7, 2 passages : le 3e lot était [6, 7, 0, 2, 5, 1, 0].
        {
            rd::ProbeScheduler eight;
            eight.reset(std::span(positions).first(8), {});
            const rd::ProbeScheduleSettings seven{.budget = 7, .mode = rd::GiUpdateMode::kOnChange, .convergencePasses = 2,
                                                  .prioritizeCamera = false};
            for (int f = 0; f < 3 && eight.active(); ++f)
            {
                eight.select(seven, view, batch);
                CHECK(std::set<std::uint32_t>(batch.begin(), batch.end()).size() == batch.size());
            }
        }

        // kContinuous (cuisson) : le tour complet, sans regarder les passages.
        settings.mode = rd::GiUpdateMode::kContinuous;
        rd::ProbeScheduler continuous;
        continuous.reset(positions, {});
        expected = 0;
        for (int f = 0; f < 50; ++f)
        {
            continuous.select(settings, view, batch);
            REQUIRE(batch.size() == 3);
            for (const std::uint32_t i : batch)
            {
                CHECK(i == expected);
                expected = (expected + 1) % 64;
            }
        }
    }

    TEST_CASE("M10bis-L12 no probe twice in a batch (review of PR #148): every mode, priority, probe count, budget and number of "
              "passes, with probes moved during the phase (gi_project.comp writes each probe of a batch without any barrier)")
    {
        const rd::ProbeScheduleView view{.position = {0.0f, 0.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f};
        std::vector<std::uint32_t> batch;
        std::uint64_t batches = 0;
        for (std::uint32_t count = 1; count <= 24; ++count)
        {
            std::vector<glm::vec3> positions;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                positions.emplace_back(static_cast<float>(i), 0.0f, static_cast<float>(i % 3));
            }
            for (std::uint32_t budget = 1; budget <= count + 2; ++budget)
            {
                for (std::uint32_t passes = 1; passes <= 4; ++passes)
                {
                    for (const rd::GiUpdateMode mode : {rd::GiUpdateMode::kOnChange, rd::GiUpdateMode::kContinuous})
                    {
                        for (const bool camera : {false, true})
                        {
                            CAPTURE(count);
                            CAPTURE(budget);
                            CAPTURE(passes);
                            CAPTURE(camera);
                            const rd::ProbeScheduleSettings settings{.budget = budget, .mode = mode, .convergencePasses = passes,
                                                                     .prioritizeCamera = camera};
                            rd::ProbeScheduler scheduler;
                            scheduler.reset(positions, {});
                            for (int frame = 0; frame < 40; ++frame)
                            {
                                if (frame == 7 || frame == 19) // sondes déplacées (défilement) au milieu de la phase ou endormi
                                {
                                    const std::vector<std::uint32_t> moved = {count / 2, count - 1};
                                    const std::vector<glm::vec3> where = {positions[count / 2], positions[count - 1]};
                                    scheduler.relocate(moved, where, frame == 7 ? 0u : passes / 2);
                                }
                                scheduler.select(settings, view, batch);
                                REQUIRE(std::set<std::uint32_t>(batch.begin(), batch.end()).size() == batch.size());
                                REQUIRE(batch.size() <= std::min(budget, count));
                                for (const std::uint32_t i : batch)
                                {
                                    REQUIRE(i < count);
                                }
                                ++batches;
                            }
                        }
                    }
                }
            }
        }
        MESSAGE(batches, " batches checked");
    }

    TEST_CASE("M10bis-L12 OGBL v2 with several OGIV: round trip in the order of addition, the same bytes at each write; a file with "
              "one volume has the bytes of before; limits (8 volumes, 32768 probes, extra volumes only after the first)")
    {
        rd::BakedLighting data;
        data.volume = constantVolume({.boxMin = glm::vec3(-2.0f), .boxMax = glm::vec3(2.0f), .spacing = 1.0f}, kGreen);
        const std::vector<std::byte> single = rd::encodeBakedLighting(data);
        // Un seul volume : sections OGIV seule (comme avant L12), relu sans grille suivante.
        {
            auto reader = core::ContainerReader::open(single, ogblOptions(), "test");
            REQUIRE(reader.has_value());
            REQUIRE(reader->sections().size() == 1);
            CHECK(reader->sections()[0].tag == core::fourcc("OGIV"));
            auto back = rd::decodeBakedLighting(single);
            REQUIRE(back.has_value());
            CHECK(back->volumeCount() == 1);
            CHECK(back->additionalVolumes.empty());
        }
        data.additionalVolumes.push_back(constantVolume({.boxMin = glm::vec3(-1.0f), .boxMax = glm::vec3(1.0f), .spacing = 0.5f}, kRed));
        data.additionalVolumes.push_back(constantVolume({.boxMin = glm::vec3(3.0f), .boxMax = glm::vec3(5.0f), .spacing = 1.0f}, kBlue));
        REQUIRE(data.consistent());
        const std::vector<std::byte> bytes = rd::encodeBakedLighting(data);
        CHECK(bytes == rd::encodeBakedLighting(data)); // mêmes octets à chaque écriture
        // Le début du fichier n'a pas changé de nature : trois sections OGIV, dans l'ordre d'ajout.
        auto reader = core::ContainerReader::open(bytes, ogblOptions(), "test");
        REQUIRE(reader.has_value());
        REQUIRE(reader->sections().size() == 3);
        for (const core::SectionView &section : reader->sections())
        {
            CHECK(section.tag == core::fourcc("OGIV"));
        }
        auto decoded = rd::decodeBakedLighting(bytes);
        REQUIRE(decoded.has_value());
        REQUIRE(decoded->volumeCount() == 3);
        CHECK(decoded->volume->layout == data.volume->layout);
        CHECK(decoded->additionalVolumes[0].layout == data.additionalVolumes[0].layout);
        CHECK(decoded->additionalVolumes[1].layout == data.additionalVolumes[1].layout);
        CHECK(decoded->additionalVolumes[0].irradiance == data.additionalVolumes[0].irradiance);
        CHECK(decoded->additionalVolumes[1].visibility == data.additionalVolumes[1].visibility);
        CHECK(rd::encodeBakedLighting(*decoded) == bytes); // relu puis réécrit : les mêmes octets
        const std::vector<rd::IrradianceVolumeData> all = decoded->volumes();
        REQUIRE(all.size() == 3);
        CHECK(all[2].layout == data.additionalVolumes[1].layout);

        // Fichier sur disque : même contenu.
        const std::filesystem::path file = std::filesystem::temp_directory_path() / "orosmo_m10bis_l12_volumes.oglight";
        REQUIRE(rd::saveBakedLighting(file, data).has_value());
        auto loaded = rd::loadBakedLighting(file);
        REQUIRE(loaded.has_value());
        CHECK(rd::encodeBakedLighting(*loaded) == bytes);
        std::error_code ec;
        std::filesystem::remove(file, ec);

        // L'ancien format (v1) ne garde que le premier volume ; toujours lu.
        auto v1 = rd::decodeBakedLighting(rd::encodeBakedLightingV1(data));
        REQUIRE(v1.has_value());
        CHECK(v1->volumeCount() == 1);
        CHECK(v1->volume->layout == data.volume->layout);

        // Limites : grilles suivantes sans la première, plus de 8 volumes, plus de 32768 sondes.
        rd::BakedLighting orphan;
        orphan.additionalVolumes.push_back(*data.volume);
        CHECK_FALSE(orphan.consistent());
        rd::BakedLighting nine = data;
        while (nine.volumeCount() < 9)
        {
            nine.additionalVolumes.push_back(*data.volume);
        }
        CHECK_FALSE(nine.consistent());
        CHECK_FALSE(rd::saveBakedLighting(file, nine).has_value());
        rd::BakedLighting huge;
        huge.volume = constantVolume({.boxMin = glm::vec3(0.0f), .boxMax = glm::vec3(30.0f, 30.0f, 19.0f), .spacing = 1.0f}, kRed); // 31×31×20
        huge.additionalVolumes.push_back(*huge.volume);
        CHECK(huge.volume->layout.probeCount() == 19220);
        CHECK_FALSE(huge.consistent());

        // Mélange de keyframes (L7d) : chaque grille suivante mélangée, compatibles seulement avec les mêmes grilles.
        rd::BakedLighting other = data;
        for (rd::ShIrradiance &sh : other.additionalVolumes[0].irradiance)
        {
            sh = rd::ShIrradiance::uniform(kBlue);
        }
        CHECK(rd::compatibleBakedLighting(data, other));
        rd::BakedLighting mid;
        REQUIRE(rd::blendBakedLighting(data, other, 0.5f, mid).has_value());
        REQUIRE(mid.additionalVolumes.size() == 2);
        CHECK(mid.additionalVolumes[0].irradiance[0].evaluate(kUp).b == doctest::Approx((kRed.b + kBlue.b) * 0.5f).epsilon(1e-4));
        rd::BakedLighting fewer = data;
        fewer.additionalVolumes.pop_back();
        CHECK_FALSE(rd::compatibleBakedLighting(data, fewer));
    }
}
