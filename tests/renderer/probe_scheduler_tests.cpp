// M10 L6b (REN-15) : ordonnanceur des captures des sondes (suite « renderer/gi/scheduler », sans GPU). Ordre tour à tour de L6,
// priorité aux sondes proches de la caméra, garantie d'âge maximum sur un trajet de caméra, reproductibilité, mode hybride
// (kOnChange : phase, convergence, sommeil, réveil), passages de convergence déduits de l'hystérésis.
#include <doctest/doctest.h>

#include <orosmo/renderer/probe_scheduler.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

namespace rd = orosmo::renderer;

namespace
{

// Grille régulière de sondes espacées de 1 m, indice = x + nx × (y + ny × z) (comme IrradianceVolumeLayout).
std::vector<glm::vec3> grid(int nx, int ny, int nz)
{
    std::vector<glm::vec3> positions;
    for (int z = 0; z < nz; ++z)
    {
        for (int y = 0; y < ny; ++y)
        {
            for (int x = 0; x < nx; ++x)
            {
                positions.emplace_back(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
            }
        }
    }
    return positions;
}

bool unique(const std::vector<std::uint32_t> &batch)
{
    return std::set<std::uint32_t>(batch.begin(), batch.end()).size() == batch.size();
}

// Trajet de caméra reproductible (aucune horloge) : un cercle au-dessus de la grille, regard vers le centre.
rd::ProbeScheduleView pathView(int frame)
{
    const float angle = 0.013f * static_cast<float>(frame);
    const glm::vec3 center(9.5f, 1.5f, 9.5f);
    const glm::vec3 position = center + glm::vec3(std::cos(angle) * 8.0f, 0.5f, std::sin(angle) * 8.0f);
    return {.position = position, .forward = glm::normalize(center - position), .unit = 1.0f};
}

} // namespace

TEST_SUITE("renderer/gi/scheduler")
{
    TEST_CASE("Probe scheduler, sequential and continuous: the order of L6 (indices in turn, wrapping), each probe once per batch, "
              "never asleep")
    {
        const auto positions = grid(5, 1, 1);
        rd::ProbeScheduler scheduler;
        scheduler.reset(positions);
        const rd::ProbeScheduleSettings settings{.budget = 3, .mode = rd::GiUpdateMode::kContinuous, .prioritizeCamera = false};
        std::vector<std::uint32_t> batch;
        scheduler.select(settings, {}, batch);
        CHECK(batch == std::vector<std::uint32_t>{0, 1, 2});
        scheduler.select(settings, {}, batch);
        CHECK(batch == std::vector<std::uint32_t>{3, 4, 0});
        for (int i = 0; i < 100; ++i)
        {
            scheduler.select(settings, {}, batch);
            CHECK(batch.size() == 3);
            CHECK(unique(batch));
        }
        CHECK(scheduler.active());
        // Budget plus grand que la grille : chaque sonde une fois (invariant de gi_project.comp).
        scheduler.select({.budget = 64, .mode = rd::GiUpdateMode::kContinuous, .prioritizeCamera = false}, {}, batch);
        CHECK(batch.size() == 5);
        CHECK(unique(batch));
        // `restart` (invalidate, cuisson) : de nouveau depuis la sonde 0.
        scheduler.restart();
        scheduler.select(settings, {}, batch);
        CHECK(batch == std::vector<std::uint32_t>{0, 1, 2});
    }

    TEST_CASE("Probe scheduler, camera priority: the first batch holds the probes nearest the camera, those in front before those "
              "behind")
    {
        const auto positions = grid(20, 1, 1); // x = 0 .. 19
        rd::ProbeScheduler scheduler;
        scheduler.reset(positions);
        const rd::ProbeScheduleSettings settings{.budget = 4, .mode = rd::GiUpdateMode::kContinuous, .prioritizeCamera = true};
        std::vector<std::uint32_t> batch;
        // Caméra en x = 10,5, regard vers +x : 11, 12, 13 devant et 10 juste derrière (distance doublée : 1) ; 9 derrière (3) passe
        // après 13 (2,5).
        scheduler.select(settings, {.position = {10.5f, 0.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f}, batch);
        std::vector<std::uint32_t> sorted = batch;
        std::ranges::sort(sorted);
        CHECK(sorted == std::vector<std::uint32_t>{10, 11, 12, 13});
        // Vers -x : 10, 9, 8 devant, 11 juste derrière.
        rd::ProbeScheduler other;
        other.reset(positions);
        other.select(settings, {.position = {10.5f, 0.0f, 0.0f}, .forward = {-1.0f, 0.0f, 0.0f}, .unit = 1.0f}, batch);
        sorted = batch;
        std::ranges::sort(sorted);
        CHECK(sorted == std::vector<std::uint32_t>{8, 9, 10, 11});
        // Les sondes proches reviennent plus souvent que les lointaines, sans les affamer : sur 200 images, la plus proche est
        // reprise bien plus souvent que la plus lointaine, qui l'est quand même.
        std::vector<int> captures(positions.size(), 0);
        for (int frame = 0; frame < 200; ++frame)
        {
            scheduler.select(settings, {.position = {0.0f, 0.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f}, batch);
            for (const std::uint32_t i : batch)
            {
                ++captures[i];
            }
        }
        INFO("captures of probe 0: ", captures[0], ", of probe 19: ", captures[19]);
        CHECK(captures[0] > 3 * captures[19]);
        CHECK(captures[19] > 0);
    }

    TEST_CASE("Probe scheduler, maximum age: along a camera path no probe goes more than maxProbeAge frames without a capture, "
              "batches stay full and without duplicates; a maxProbeAge below one sweep is raised to the sweep")
    {
        const auto positions = grid(20, 2, 20); // 800 sondes
        for (const std::uint32_t maxAge : {120u, 100u, 20u})
        {
            CAPTURE(maxAge);
            const rd::ProbeScheduleSettings settings{
                .budget = 8, .mode = rd::GiUpdateMode::kContinuous, .prioritizeCamera = true, .maxProbeAge = maxAge};
            const std::uint32_t effective = rd::ProbeScheduler::effectiveMaxAge(settings, 800);
            CHECK(effective == std::max(maxAge, 100u)); // 800 / 8 = 100 images par tour
            rd::ProbeScheduler scheduler;
            scheduler.reset(positions);
            std::vector<int> last(positions.size(), -1); // image de la dernière capture (-1 : ouverture de la phase)
            int largestGap = 0;
            std::vector<std::uint32_t> batch;
            for (int frame = 0; frame < 3000; ++frame)
            {
                scheduler.select(settings, pathView(frame), batch);
                REQUIRE(batch.size() == 8);
                REQUIRE(unique(batch));
                CHECK(scheduler.lastLargestGap() <= effective);
                for (const std::uint32_t i : batch)
                {
                    largestGap = std::max(largestGap, frame - last[i]);
                    last[i] = frame;
                }
            }
            for (std::size_t i = 0; i < positions.size(); ++i)
            {
                largestGap = std::max(largestGap, 3000 - last[i]);
            }
            INFO("largest gap ", largestGap, " frames, guaranteed ", effective);
            CHECK(largestGap <= static_cast<int>(effective));
        }
    }

    TEST_CASE("Probe scheduler, reproducible: the same camera path gives the same batches (no clock, no randomness)")
    {
        const auto positions = grid(10, 3, 10);
        const rd::ProbeScheduleSettings settings{.budget = 16, .mode = rd::GiUpdateMode::kOnChange, .convergencePasses = 4};
        rd::ProbeScheduler a;
        rd::ProbeScheduler b;
        a.reset(positions);
        b.reset(positions);
        std::vector<std::uint32_t> batchA;
        std::vector<std::uint32_t> batchB;
        for (int frame = 0; frame < 400; ++frame)
        {
            if (frame % 37 == 0)
            {
                a.wake();
                b.wake();
            }
            a.select(settings, pathView(frame), batchA);
            b.select(settings, pathView(frame), batchB);
            REQUIRE(batchA == batchB);
        }
    }

    TEST_CASE("Probe scheduler, on change: a phase captures every probe convergencePasses times then sleeps (nothing captured); "
              "a change wakes it; changes every frame keep it updating with the age guarantee")
    {
        const auto positions = grid(6, 2, 5); // 60 sondes
        const rd::ProbeScheduleSettings settings{.budget = 8, .mode = rd::GiUpdateMode::kOnChange, .convergencePasses = 3,
                                                 .prioritizeCamera = true, .maxProbeAge = 10};
        const rd::ProbeScheduleView view{.position = {0.0f, 0.0f, 0.0f}, .forward = {1.0f, 0.0f, 0.0f}, .unit = 1.0f};
        rd::ProbeScheduler scheduler;
        scheduler.reset(positions);
        std::vector<std::uint32_t> batch;
        int frames = 0;
        std::uint64_t captures = 0;
        while (scheduler.active() && frames < 1000)
        {
            scheduler.select(settings, view, batch);
            REQUIRE(batch.size() == 8); // lot complet pendant toute la phase (même graphe de passes)
            REQUIRE(unique(batch));
            captures += batch.size();
            ++frames;
        }
        REQUIRE_FALSE(scheduler.active());
        for (std::uint32_t i = 0; i < 60; ++i)
        {
            CHECK(scheduler.passes(i) >= 3);
        }
        CHECK(scheduler.pendingCount() == 0);
        INFO("phase of ", frames, " frames, ", captures, " captures for 60 x 3 needed");
        CHECK(frames <= 60 * 3 / 8 + 6); // à peine plus que le minimum (lots complétés par des sondes déjà convergées)
        // Endormi : rien.
        for (int i = 0; i < 50; ++i)
        {
            scheduler.select(settings, view, batch);
            CHECK(batch.empty());
        }
        // Un changement : de nouveau des captures, d'abord les sondes proches de la caméra (en x = 0, devant : x croissant).
        scheduler.wake();
        CHECK(scheduler.active());
        scheduler.select(settings, view, batch);
        REQUIRE(batch.size() == 8);
        for (const std::uint32_t i : batch)
        {
            CHECK(positions[i].x <= 2.0f);
        }
        // Un changement à chaque image (lumière qui bouge) : la phase ne finit pas et l'âge maximum (10) tient.
        std::vector<int> last(60, 0);
        int largestGap = 0;
        for (int frame = 1; frame < 500; ++frame)
        {
            scheduler.wake();
            scheduler.select(settings, view, batch);
            REQUIRE(batch.size() == 8);
            for (const std::uint32_t i : batch)
            {
                largestGap = std::max(largestGap, frame - last[i]);
                last[i] = frame;
            }
        }
        CHECK(scheduler.active());
        CHECK(largestGap <= 10);
    }

    TEST_CASE("Probe scheduler, huge maxProbeAge (revue de la PR #94): brought back to kMaxProbeAgeLimit, the deadline buffer stays "
              "bounded by the probe count, batches stay full, without duplicates, and every probe is still captured")
    {
        const auto positions = grid(10, 2, 10); // 200 sondes
        for (const std::uint32_t maxAge : {rd::kMaxProbeAgeLimit, rd::kMaxProbeAgeLimit + 1, 4'000'000'000u})
        {
            CAPTURE(maxAge);
            const rd::ProbeScheduleSettings settings{
                .budget = 8, .mode = rd::GiUpdateMode::kContinuous, .prioritizeCamera = true, .maxProbeAge = maxAge};
            CHECK(rd::ProbeScheduler::effectiveMaxAge(settings, 200) == rd::kMaxProbeAgeLimit);
            rd::ProbeScheduler scheduler;
            scheduler.reset(positions);
            std::vector<std::uint32_t> batch;
            std::set<std::uint32_t> seen;
            for (int frame = 0; frame < 400; ++frame)
            {
                scheduler.select(settings, pathView(frame), batch);
                REQUIRE(batch.size() == 8);
                REQUIRE(unique(batch));
                seen.insert(batch.begin(), batch.end());
            }
            CHECK(scheduler.active());
            CHECK(seen.size() > 8); // le score (âge + 1) fait tourner les sondes, même sans échéance proche
        }
        // Sondes plus nombreuses que budget × limite : la garantie redevient le tour complet.
        const rd::ProbeScheduleSettings tight{.budget = 1, .mode = rd::GiUpdateMode::kContinuous, .maxProbeAge = 4'000'000'000u};
        CHECK(rd::ProbeScheduler::effectiveMaxAge(tight, 70000) == 70000);
    }

    TEST_CASE("Probe scheduler: convergence passes deduced from the hysteresis (residual below 1/256 of the change), or given")
    {
        CHECK(rd::ProbeScheduler::convergencePassesFor(0, 0.85f) == 72);
        CHECK(rd::ProbeScheduler::convergencePassesFor(0, 0.5f) == 20);
        CHECK(rd::ProbeScheduler::convergencePassesFor(0, 0.0f) == 8);
        CHECK(rd::ProbeScheduler::convergencePassesFor(5, 0.85f) == 5);
    }
}
