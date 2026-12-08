// --scene valley | valley-dusk (M15) : génération déterministe du paysage (règle 9). L'empreinte de la graine par défaut est FIGÉE
// ici : ce test tourne dans chaque job de CI (`make demo-test-unit` : Linux x64 et arm64, Windows, macOS), donc la même valeur
// partout prouve que la géométrie est la même sur toutes les plateformes (seulement + - * / sqrt, -ffp-contract=off).
#include <doctest/doctest.h>

#include "Scene/valley_layout.hpp"
#include "launch_options.hpp"

#include <orosmo/core/hash.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>

namespace
{
// Empreinte de buildValley(kDay, kValleySeed), mesurée sur Linux x64 (GCC 13, -O3) : à mettre à jour (et à justifier) si le
// paysage change volontairement.
constexpr std::uint64_t kDayFingerprint = 0x27a6043382589cd7u;

// Empreinte d'une partie seulement : affichée quand l'empreinte totale diffère, pour savoir sur une autre plateforme quelle
// partie a changé (relief seul, puis chaque maillage). Valeurs de Linux x64 (GCC 13.3, -O3, 2026-12-08) : relief
// 0x7a41afec5ad98783, 609 arbres, 9 maisons, 4 lanternes ; ground 0xab7721808224716e, props 0xdfd51b729f3901c3,
// water 0x5cbb2ea75dbb73dd, glow 0x0e920495fa58039b, backdrop 0x62866d3c62b32a92.
std::uint64_t partFingerprint(const orosmo::renderer::MeshBuilder &builder)
{
    orosmo::core::Fnv1a h;
    for (const orosmo::renderer::MeshVertex &v : builder.vertices())
    {
        for (int k = 0; k < 3; ++k)
        {
            h.f32(v.position[k]);
            h.f32(v.normal[k]);
        }
        for (int k = 0; k < 4; ++k)
        {
            h.f32(v.color[k]);
        }
    }
    for (const std::uint32_t i : builder.indices())
    {
        h.u64(i);
    }
    return h.value();
}

void printParts(const demo::ValleyGeometry &g)
{
    orosmo::core::Fnv1a relief;
    for (int z = -200; z <= 200; z += 5)
    {
        for (int x = -200; x <= 200; x += 5)
        {
            relief.f32(demo::valleyHeight(static_cast<float>(x), static_cast<float>(z)));
        }
    }
    std::printf("valley parts: relief 0x%016llx, trees %u, houses %u, lanterns %zu\n", static_cast<unsigned long long>(relief.value()),
                g.trees, g.houses, g.lanterns.size());
    const std::pair<const char *, const orosmo::renderer::MeshBuilder *> parts[] = {
        {"ground", &g.ground}, {"props", &g.props}, {"water", &g.water}, {"glow", &g.glow}, {"backdrop", &g.backdrop}};
    for (const auto &[name, builder] : parts)
    {
        std::printf("valley part %s: %u vertices, %u indices, 0x%016llx\n", name, static_cast<unsigned>(builder->vertexCount()),
                    static_cast<unsigned>(builder->indexCount()), static_cast<unsigned long long>(partFingerprint(*builder)));
    }
}

// Sommet par sommet (empreinte de chaque sommet du fond, valeurs exactes en hexadécimal) : le premier qui diffère de Linux x64.
std::uint64_t vertexHash(const orosmo::renderer::MeshVertex &v)
{
    orosmo::core::Fnv1a h;
    for (int k = 0; k < 3; ++k)
    {
        h.f32(v.position[k]);
        h.f32(v.normal[k]);
    }
    for (int k = 0; k < 4; ++k)
    {
        h.f32(v.color[k]);
    }
    return h.value();
}

void printVertex(const char *what, std::size_t i, const orosmo::renderer::MeshVertex &v)
{
    std::printf("valley %s vertex %zu: position %a %a %a, normal %a %a %a, color %a %a %a\n", what, i, static_cast<double>(v.position.x),
                static_cast<double>(v.position.y), static_cast<double>(v.position.z), static_cast<double>(v.normal.x),
                static_cast<double>(v.normal.y), static_cast<double>(v.normal.z), static_cast<double>(v.color.x),
                static_cast<double>(v.color.y), static_cast<double>(v.color.z));
}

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
        const demo::ValleyGeometry day = demo::buildValley(demo::ValleyMood::kDay);
        const std::uint64_t value = demo::valleyFingerprint(day);
        if (value != kDayFingerprint)
        {
            std::printf("valley fingerprint: 0x%016llx\n", static_cast<unsigned long long>(value));
            printParts(day);
            // Empreintes des sommets du fond par blocs de 1024 (pour trouver le premier sommet différent d'une plateforme à l'autre).
            const auto &verts = day.backdrop.vertices();
            for (std::size_t start = 0; start < verts.size(); start += 1024)
            {
                orosmo::core::Fnv1a block;
                for (std::size_t i = start; i < std::min(verts.size(), start + 1024); ++i)
                {
                    block.u64(vertexHash(verts[i]));
                }
                std::printf("valley backdrop block %zu: 0x%016llx\n", start / 1024, static_cast<unsigned long long>(block.value()));
            }
            for (const std::size_t i : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{13776}, std::size_t{13793},
                                        std::size_t{13794}, std::size_t{16000}})
            {
                if (i < verts.size())
                {
                    printVertex("backdrop", i, verts[i]);
                }
            }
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
