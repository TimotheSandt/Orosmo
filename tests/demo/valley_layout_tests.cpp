// --scene valley | valley-dusk (M15) : génération déterministe du paysage (règle 9). L'empreinte de la graine par défaut est FIGÉE
// ici : ce test tourne dans chaque job de CI (`make demo-test-unit` : Linux x64 et arm64, Windows, macOS), donc la même valeur
// partout prouve que la géométrie est la même sur toutes les plateformes (seulement + - * / sqrt, -ffp-contract=off).
#include <doctest/doctest.h>

#include "Scene/valley_layout.hpp"
#include "launch_options.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace
{
// Empreinte de buildValley(kDay, kValleySeed), mesurée sur Linux x64 (GCC 13, -O3) : à mettre à jour (et à justifier) si le
// paysage change volontairement.
constexpr std::uint64_t kDayFingerprint = 0x27a6043382589cd7u;

bool unitNormals(const orosmo::renderer::MeshBuilder &builder)
{
    for (const orosmo::renderer::MeshVertex &v : builder.vertices())
    {
        if (std::abs(glm::dot(v.normal, v.normal) - 1.0f) > 1.0e-3f)
        {
            return false;
        }
    }
    return true;
}
} // namespace

TEST_SUITE("demo/valley")
{
    TEST_CASE("the valley is the same for the same seed, and another seed gives another valley")
    {
        const demo::ValleyGeometry a = demo::buildValley(demo::ValleyMood::kDay);
        const demo::ValleyGeometry b = demo::buildValley(demo::ValleyMood::kDay);
        CHECK(demo::valleyFingerprint(a) == demo::valleyFingerprint(b));
        const demo::ValleyGeometry other = demo::buildValley(demo::ValleyMood::kDay, demo::kValleySeed + 1);
        CHECK(demo::valleyFingerprint(other) != demo::valleyFingerprint(a));
        CHECK(demo::valleyHeight(10.0f, -20.0f) == demo::valleyHeight(10.0f, -20.0f, demo::kValleySeed));
    }

    TEST_CASE("the fingerprint of the default valley is frozen on every platform")
    {
        const std::uint64_t value = demo::valleyFingerprint(demo::buildValley(demo::ValleyMood::kDay));
        if (value != kDayFingerprint)
        {
            std::printf("valley fingerprint: 0x%016llx\n", static_cast<unsigned long long>(value));
        }
        CHECK(value == kDayFingerprint);
    }

    TEST_CASE("the valley has its parts: relief, river, village, trees, lanterns, sky")
    {
        const demo::ValleyGeometry day = demo::buildValley(demo::ValleyMood::kDay);
        CHECK(day.ground.indexCount() > 10000u);
        CHECK(day.water.indexCount() > 0u);
        CHECK(day.props.indexCount() > 0u);
        CHECK(day.glow.indexCount() > 0u);
        CHECK(day.backdrop.indexCount() > 0u);
        CHECK(day.houses == 9u);
        CHECK(day.trees > 100u);
        CHECK(day.lanterns.size() >= 4u);
        for (const auto *b : {&day.ground, &day.props, &day.water, &day.glow})
        {
            CHECK(b->indexCount() % 3u == 0u);
            CHECK(b->vertexCount() == b->indexCount()); // facettes planes : trois sommets par triangle
            CHECK(unitNormals(*b));
        }
        CHECK(day.ground.build().has_value());
    }

    TEST_CASE("dusk keeps the same land and only changes the light")
    {
        const demo::ValleyGeometry day = demo::buildValley(demo::ValleyMood::kDay);
        const demo::ValleyGeometry dusk = demo::buildValley(demo::ValleyMood::kDusk);
        CHECK(day.ground.vertexCount() == dusk.ground.vertexCount());
        CHECK(day.props.vertexCount() == dusk.props.vertexCount());
        CHECK(day.lanterns.size() == dusk.lanterns.size());
        for (std::size_t i = 0; i < day.ground.vertexCount(); i += 997)
        {
            CHECK(day.ground.vertices()[i].position == dusk.ground.vertices()[i].position);
        }
        const demo::ValleyLighting dayLight = demo::valleyLighting(demo::ValleyMood::kDay);
        const demo::ValleyLighting duskLight = demo::valleyLighting(demo::ValleyMood::kDusk);
        CHECK(dayLight.lanternIntensity == 0.0f);
        CHECK(duskLight.lanternIntensity > 0.0f);
        CHECK(duskLight.glow.r > 1.0f); // émission HDR : fait fleurir le bloom
        CHECK(dayLight.toSun.y > duskLight.toSun.y);
        CHECK(std::abs(glm::length(dayLight.toSun) - 1.0f) < 1.0e-5f);
    }

    TEST_CASE("launch options parse --scene valley and valley-dusk (M15)")
    {
        const char *none[] = {"Orosmo"};
        CHECK(demo::parseLaunchOptions(1, none)->landscape == demo::SceneLandscape::kNone);
        const char *day[] = {"Orosmo", "--scene", "valley"};
        const auto parsedDay = demo::parseLaunchOptions(3, day);
        REQUIRE(parsedDay.has_value());
        CHECK(parsedDay->landscape == demo::SceneLandscape::kValley);
        CHECK(!parsedDay->mixedScene);
        CHECK(!parsedDay->animScene);
        const char *dusk[] = {"Orosmo", "--scene", "valley-dusk", "--post", "full"};
        const auto parsedDusk = demo::parseLaunchOptions(5, dusk);
        REQUIRE(parsedDusk.has_value());
        CHECK(parsedDusk->landscape == demo::SceneLandscape::kValleyDusk);
        const char *mixed[] = {"Orosmo", "--scene", "mixed"};
        CHECK(demo::parseLaunchOptions(3, mixed)->landscape == demo::SceneLandscape::kNone);
    }
}
