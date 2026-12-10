// M10 L7c-3 (REN-16, A138) : traceur CPU des lightmaps et lumière directe (suite « lightmap/tracer », sans GPU : hors de
// `renderer/*`, elle tourne aussi dans `make demo-test-unit` et sous TSan). BVH identique à une recherche brute ; valeurs
// analytiques (ponctuelle en cos / r², soleil en N·L, lumières de surface = diffus LTC du temps réel, pénombre d'une boîte sous un
// rectangle, occlusion complète et partielle, ciel sous un toit) ; mêmes octets avec 1 ou N threads et somme de contrôle figée
// (la CI la vérifie sur 5 plateformes : un écart est un bug de déterminisme, pas une tolérance à ajouter) ; rayons par seconde.
#include <doctest/doctest.h>

#include <orosmo/core/hash.hpp>
#include <orosmo/core/random.hpp>
#include <orosmo/core/tasks.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/forward_plus.hpp>
#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/lightmap_tracer.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numbers>

namespace rd = orosmo::renderer;
namespace core = orosmo::core;

namespace
{

void addTriangle(rd::LightmapScene &scene, const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c, std::uint32_t object = 0)
{
    scene.triangles.push_back(rd::LightmapTriangle{.positions = {a, b, c}, .object = object, .material = 0});
}

// Quadrilatère (coin, deux arêtes) en deux triangles.
void addQuad(rd::LightmapScene &scene, const glm::vec3 &corner, const glm::vec3 &u, const glm::vec3 &v, std::uint32_t object = 0)
{
    addTriangle(scene, corner, corner + u, corner + u + v, object);
    addTriangle(scene, corner, corner + u + v, corner + v, object);
}

// Boîte alignée sur les axes, 12 triangles.
void addBox(rd::LightmapScene &scene, const glm::vec3 &lo, const glm::vec3 &hi, std::uint32_t object = 0)
{
    const glm::vec3 d = hi - lo;
    const glm::vec3 x(d.x, 0, 0);
    const glm::vec3 y(0, d.y, 0);
    const glm::vec3 z(0, 0, d.z);
    addQuad(scene, lo, x, z, object);
    addQuad(scene, lo + y, x, z, object);
    addQuad(scene, lo, x, y, object);
    addQuad(scene, lo + z, x, y, object);
    addQuad(scene, lo, z, y, object);
    addQuad(scene, lo + x, z, y, object);
}

void addFloor(rd::LightmapScene &scene, float half = 50.0f)
{
    addQuad(scene, {-half, 0, -half}, {2 * half, 0, 0}, {0, 0, 2 * half});
}

rd::TriangleBvh tracerFor(const rd::LightmapScene &scene)
{
    auto bvh = rd::TriangleBvh::build(rd::lightmapBvhTriangles(scene));
    REQUIRE(bvh.has_value());
    return std::move(*bvh);
}

glm::vec3 directAt(const rd::LightmapScene &scene, const rd::TriangleBvh &bvh, const glm::vec3 &position, const glm::vec3 &normal,
                   const rd::LightmapSettings &settings, std::uint32_t index = 0)
{
    return rd::lightmapDirect(scene, bvh, {position, normal}, index, settings);
}

rd::LightmapSettings samples(std::uint32_t direct, std::uint32_t environment)
{
    rd::LightmapSettings s;
    s.directSamples = direct;
    s.environmentSamples = environment;
    return s;
}

// Trois tirages dans l'ordre x, y, z. Jamais `glm::vec3(random.range(…), random.range(…), …)` : l'ordre d'évaluation des arguments
// d'un appel n'est pas fixé par le C++ (GCC les évalue de droite à gauche, Clang de gauche à droite) : la scène changerait d'un
// compilateur à l'autre (bug trouvé par la CI macOS arm64 sur la somme figée).
glm::vec3 draw3(core::Random &random, glm::vec2 x, glm::vec2 y, glm::vec2 z)
{
    const float a = random.range(x.x, x.y);
    const float b = random.range(y.x, y.y);
    const float c = random.range(z.x, z.y);
    return {a, b, c};
}

glm::vec3 randomUnit(core::Random &random)
{
    for (;;)
    {
        const glm::vec3 v = draw3(random, {-1.0f, 1.0f}, {-1.0f, 1.0f}, {-1.0f, 1.0f});
        const float l2 = glm::dot(v, v);
        if (l2 > 1e-4f && l2 <= 1.0f)
        {
            return v / std::sqrt(l2);
        }
    }
}

// Facteur de forme d'un rectangle parallèle (côtés a, b) au-dessus d'un coin, à la hauteur c (formule classique, test seulement).
double parallelRectangleCorner(double a, double b, double c)
{
    const double x = a / c;
    const double y = b / c;
    const double sx = std::sqrt(1.0 + x * x);
    const double sy = std::sqrt(1.0 + y * y);
    return (x / sx * std::atan(y / sx) + y / sy * std::atan(x / sy)) / (2.0 * std::numbers::pi);
}

// Scène de la somme de contrôle : sol, boîtes placées par une graine, une lumière de chaque type, ciel ambiant et environnement.
rd::LightmapScene checksumScene()
{
    rd::LightmapScene scene;
    addFloor(scene, 8.0f);
    core::Random random(7);
    for (std::uint32_t i = 0; i < 12; ++i)
    {
        const float x = random.range(-6.0f, 5.0f);
        const float z = random.range(-6.0f, 5.0f);
        const glm::vec3 lo(x, 0.0f, z);
        const glm::vec3 size = draw3(random, {0.3f, 1.2f}, {0.3f, 2.0f}, {0.3f, 1.2f});
        addBox(scene, lo, lo + size, i + 1);
    }
    scene.lights.push_back({.light = rd::pointLight({.position = {-2, 3, 1}, .color = {1, 0.9f, 0.8f}, .intensity = 4, .range = 12}),
                            .sourceRadius = 0.2f});
    scene.lights.push_back({.light = rd::spotLight({.position = {3, 4, -2},
                                                    .direction = {-0.3f, -1, 0.2f},
                                                    .color = {0.6f, 0.7f, 1},
                                                    .intensity = 6,
                                                    .range = 15,
                                                    .outerAngleDegrees = 40,
                                                    .innerAngleDegrees = 30}),
                            .sourceRadius = 0.0f});
    scene.lights.push_back({.light = rd::directionalLight({.direction = {0.4f, -1, 0.3f}, .color = {1, 0.95f, 0.9f}, .intensity = 1.5f}),
                            .sourceAngle = 2.0f});
    scene.lights.push_back({.light = rd::rectLight({.position = {0, 3.5f, 0},
                                                    .direction = {0, -1, 0},
                                                    .widthAxis = {1, 0, 0.3f},
                                                    .width = 1.5f,
                                                    .height = 0.8f,
                                                    .color = {1, 0.8f, 0.6f},
                                                    .intensity = 3,
                                                    .range = 20})});
    scene.lights.push_back({.light = rd::diskLight({.position = {-4, 2.5f, -3},
                                                    .direction = {0.2f, -1, 0},
                                                    .radius = 0.4f,
                                                    .color = {0.8f, 1, 0.8f},
                                                    .intensity = 2,
                                                    .range = 10,
                                                    .twoSided = true})});
    scene.sky.ambient = glm::vec3(0.05f, 0.07f, 0.1f);
    scene.sky.environment = rd::ShIrradiance::uniform({0.2f, 0.25f, 0.3f}).coefficients;
    scene.sky.environment[1] = glm::vec3(0.1f, 0.12f, 0.15f); // Y1-1 : ciel plus clair vers +y
    return scene;
}

std::vector<rd::LightmapSurfacePoint> checksumPoints()
{
    std::vector<rd::LightmapSurfacePoint> points;
    for (int z = 0; z < 24; ++z)
    {
        for (int x = 0; x < 24; ++x)
        {
            points.push_back({{-7.5f + 0.65f * static_cast<float>(x), 0.0f, -7.5f + 0.65f * static_cast<float>(z)}, {0, 1, 0}});
        }
    }
    core::Random random(11);
    for (int i = 0; i < 64; ++i) // points libres, normales quelconques
    {
        const glm::vec3 position = draw3(random, {-6.0f, 6.0f}, {0.2f, 3.0f}, {-6.0f, 6.0f});
        points.push_back({position, randomUnit(random)});
    }
    return points;
}

} // namespace

TEST_SUITE("lightmap/tracer")
{
    TEST_CASE("M10-L7c3 settings: Unity names, Preview / Medium / High presets, Medium by default, bounds checked")
    {
        const rd::LightmapSettings byDefault;
        const rd::LightmapSettings medium = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kMedium);
        CHECK(byDefault.texelsPerUnit == 10.0f);
        CHECK(byDefault.directSamples == 64);
        CHECK(byDefault.bounces == 2);
        CHECK(medium.texelsPerUnit == byDefault.texelsPerUnit);
        CHECK(medium.indirectSamples == byDefault.indirectSamples);
        const rd::LightmapSettings preview = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kPreview);
        CHECK(preview.texelsPerUnit == 5.0f);
        CHECK(preview.directSamples == 16);
        CHECK(preview.environmentSamples == 16);
        CHECK(preview.bounces == 1);
        const rd::LightmapSettings high = rd::LightmapSettings::fromQuality(rd::LightmapQuality::kHigh);
        CHECK(high.texelsPerUnit == 20.0f);
        CHECK(high.indirectSamples == 256);
        CHECK(high.bounces == 3);
        CHECK(byDefault.validate().has_value());
        CHECK(high.validate().has_value());

        rd::LightmapSettings bad;
        bad.directSamples = 0;
        CHECK((bad.validate().error().code == core::ErrorCode::kInvalidArgument));
        bad = {};
        bad.texelsPerUnit = std::numeric_limits<float>::quiet_NaN();
        CHECK_FALSE(bad.validate().has_value());
        bad = {};
        bad.bounces = 17;
        CHECK_FALSE(bad.validate().has_value());
        // Refusés aussi par la cuisson.
        const rd::LightmapScene scene;
        rd::CpuLightmapTracer tracer;
        const std::vector<rd::LightmapSurfacePoint> points(3);
        std::vector<glm::vec3> radiance(3);
        CHECK((tracer.bake(scene, points, bad, radiance).error().code == core::ErrorCode::kInvalidArgument));
        std::vector<glm::vec3> wrongSize(2);
        CHECK((tracer.bake(scene, points, {}, wrongSize).error().code == core::ErrorCode::kInvalidArgument));
        CHECK(tracer.bake(scene, points, {}, radiance).has_value());
    }

    TEST_CASE("M10-L7c3 BVH: same hits as a brute-force search on random scenes (fixed seed), masks, same tree twice, flat layout, bad input")
    {
        core::Random random(2026);
        for (const std::uint32_t count : {1u, 7u, 64u, 3000u})
        {
            CAPTURE(count);
            std::vector<rd::BvhTriangle> triangles;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const glm::vec3 c = draw3(random, {-10.0f, 10.0f}, {-10.0f, 10.0f}, {-10.0f, 10.0f});
                rd::BvhTriangle t;
                t.object = i * 3u;
                t.mask = i % 3 == 0 ? 1u : 2u;
                for (glm::vec3 &p : t.positions)
                {
                    p = c + draw3(random, {-1.5f, 1.5f}, {-1.5f, 1.5f}, {-1.5f, 1.5f});
                }
                if (i % 50 == 3) // dégénéré : trois points alignés
                {
                    t.positions[2] = t.positions[0] + (t.positions[1] - t.positions[0]) * 0.5f;
                }
                if (i % 40 == 5) // même centre qu'un autre : centres confondus dans une feuille
                {
                    t.positions = triangles.empty() ? t.positions : triangles.front().positions;
                }
                triangles.push_back(t);
            }
            auto tracer = rd::TriangleBvh::build(triangles);
            REQUIRE(tracer.has_value());
            CHECK(tracer->triangles().size() == count);
            CHECK(tracer->stats().depth <= rd::kBvhMaxDepth);
            CHECK(tracer->stats().leaves * 2 == tracer->stats().nodes + 1);
            CHECK(tracer->nodes().size() == tracer->stats().nodes);
            // Même arbre, octet pour octet (disposition plate lue telle quelle par un traceur GPU).
            auto again = rd::TriangleBvh::build(triangles);
            REQUIRE(again.has_value());
            REQUIRE(again->nodes().size() == tracer->nodes().size());
            CHECK(std::memcmp(again->nodes().data(), tracer->nodes().data(), tracer->nodes().size_bytes()) == 0);
            CHECK(std::memcmp(again->triangles().data(), tracer->triangles().data(), tracer->triangles().size_bytes()) == 0);
            // Chaque primitive une fois, avec son objet et son masque ; feuilles contiguës.
            std::vector<int> seen(count, 0);
            for (const rd::BvhPackedTriangle &t : tracer->triangles())
            {
                REQUIRE(t.primitive < count);
                ++seen[t.primitive];
                CHECK(t.object == t.primitive * 3u);
                CHECK(t.mask == triangles[t.primitive].mask);
            }
            CHECK(std::count(seen.begin(), seen.end(), 1) == static_cast<std::ptrdiff_t>(count));

            int hits = 0;
            int mismatches = 0;
            for (int r = 0; r < 4000; ++r)
            {
                rd::BvhRay ray;
                ray.mask = r % 4 == 0 ? 1u : (r % 4 == 1 ? 2u : rd::kBvhAllMask);
                ray.origin = draw3(random, {-14.0f, 14.0f}, {-14.0f, 14.0f}, {-14.0f, 14.0f});
                ray.direction = randomUnit(random) * random.range(0.5f, 2.0f);
                if (r % 7 == 0) // axe : composantes nulles de la direction
                {
                    ray.direction = glm::vec3(0.0f);
                    ray.direction[r % 3] = r % 2 == 0 ? 1.0f : -1.0f;
                }
                if (r % 5 == 0) // vers un sommet ou un milieu d'arête : rayons sur les bords des triangles
                {
                    const rd::BvhTriangle &t = triangles[random.nextBelow(count)];
                    ray.direction = (r % 10 == 0 ? t.positions[0] : (t.positions[1] + t.positions[2]) * 0.5f) - ray.origin;
                }
                if (r % 3 == 0)
                {
                    ray.tMax = random.range(1.0f, 20.0f);
                }
                const std::optional<rd::BvhHit> fast = tracer->closestHit(ray);
                const std::optional<rd::BvhHit> slow = rd::bvhClosestHitBruteForce(triangles, ray);
                hits += slow ? 1 : 0;
                mismatches += fast == slow ? 0 : 1;
                mismatches += tracer->anyHit(ray) == slow.has_value() ? 0 : 1;
                if (slow && ray.mask != rd::kBvhAllMask)
                {
                    mismatches += (triangles[slow->primitive].mask & ray.mask) != 0 ? 0 : 1;
                }
            }
            CHECK(mismatches == 0);
            if (count >= 64)
            {
                CHECK(hits > 200); // les rayons touchent vraiment quelque chose
            }
        }

        const rd::TriangleBvh empty = tracerFor({});
        CHECK(empty.nodes().empty());
        CHECK_FALSE(empty.closestHit({}).has_value());
        CHECK_FALSE(empty.anyHit({}));
        std::vector<rd::BvhTriangle> nan(1);
        nan[0].positions[1].y = std::numeric_limits<float>::quiet_NaN();
        CHECK((rd::TriangleBvh::build(nan).error().code == core::ErrorCode::kInvalidArgument));
    }

    TEST_CASE("M10-L7c3 point light over a plane: engine attenuation × cos, i.e. cos / r²; nothing behind the surface")
    {
        rd::LightmapScene scene;
        addFloor(scene);
        const rd::TriangleBvh tracer = tracerFor(scene);
        // a = 100 : 1 / (a d² + 1) ≈ 1 / (a d²) à 0,1 % près pour d ≥ 3 ; portée lointaine (fenêtre ≈ 1).
        const rd::Light light = rd::pointLight({0, 3, 0}, {1, 1, 1}, 400.0f, 100.0f, 0.0f);
        for (const float radius : {0.0f, -1.0f, 0.3f})
        {
            CAPTURE(radius);
            scene.lights = {{.light = light, .sourceRadius = radius}};
            for (const float x : {0.0f, 0.5f, 1.5f, 3.0f, 6.0f})
            {
                CAPTURE(x);
                const glm::vec3 p(x, 0.0f, 0.4f * x);
                const glm::vec3 toLight = light.position - p;
                const float d = glm::length(toLight);
                const float cosine = toLight.y / d;
                const float engine = light.strength * rd::lightAttenuation(d, light.a, light.b, rd::lightRange(light)) * cosine;
                const glm::vec3 value = directAt(scene, tracer, p, {0, 1, 0}, samples(16, 1));
                CHECK(value.x == doctest::Approx(engine).epsilon(1e-5));
                CHECK(value.y == value.x);
                CHECK(value.x == doctest::Approx(light.strength / light.a * cosine / (d * d)).epsilon(0.01));
                CHECK(directAt(scene, tracer, p, {0, -1, 0}, samples(16, 1)) == glm::vec3(0.0f));
            }
        }
        // Projecteur : même formule dans le cône, rien dehors.
        scene.lights = {{.light = rd::spotLight({0, 3, 0}, {0, -1, 0}, {1, 1, 1}, 400.0f, 0.9f, 0.95f, 100.0f, 0.0f), .sourceRadius = 0}};
        const float d0 = 3.0f;
        CHECK(directAt(scene, tracer, {0, 0, 0}, {0, 1, 0}, samples(4, 1)).x ==
              doctest::Approx(400.0f * rd::lightAttenuation(d0, 100.0f, 0.0f, rd::lightRange(scene.lights[0].light))).epsilon(1e-5));
        CHECK(directAt(scene, tracer, {3, 0, 0}, {0, 1, 0}, samples(4, 1)) == glm::vec3(0.0f));
    }

    TEST_CASE("M10-L7c3 sun over a plane: N·L, with or without a sun angle; free points with any normal")
    {
        rd::LightmapScene scene;
        addFloor(scene);
        const rd::TriangleBvh tracer = tracerFor(scene);
        const glm::vec3 propagation = glm::normalize(glm::vec3(0.3f, -1.0f, 0.2f));
        for (const float angle : {0.0f, -1.0f, 5.0f})
        {
            CAPTURE(angle);
            scene.lights = {{.light = rd::directionalLight({.direction = propagation, .color = {1, 0.5f, 0.25f}, .intensity = 2}),
                             .sourceAngle = angle}};
            for (const float x : {-3.0f, 0.0f, 7.0f})
            {
                const glm::vec3 value = directAt(scene, tracer, {x, 0, 1}, {0, 1, 0}, samples(16, 1));
                CHECK(value.x == doctest::Approx(2.0f * glm::dot(glm::vec3(0, 1, 0), -propagation)).epsilon(1e-6));
                CHECK(value.z == doctest::Approx(0.25f * value.x).epsilon(1e-6));
            }
            for (const glm::vec3 n : {glm::vec3(0.6f, 0.8f, 0.0f), glm::vec3(-0.8f, 0.0f, 0.6f), glm::vec3(0, 0, -1)})
            {
                const glm::vec3 value = directAt(scene, tracer, {0, 5, 0}, n, samples(16, 1));
                CHECK(value.x == doctest::Approx(2.0f * std::max(glm::dot(n, -propagation), 0.0f)).epsilon(1e-6));
            }
        }
    }

    TEST_CASE("M10-L7c3 rectangle and disk lights without occluder: the real-time LTC diffuse (form factor × window)")
    {
        rd::LightmapScene scene;
        addFloor(scene);
        const rd::TriangleBvh tracer = tracerFor(scene);
        const std::array<rd::Light, 3> lights = {
            rd::rectLight({.position = {0, 2, 0}, .direction = glm::normalize(glm::vec3(0.2f, -1, 0.1f)), .width = 2, .height = 1,
                           .intensity = 3, .range = 30}),
            rd::diskLight({.position = {1, 1.5f, -1}, .direction = {0, -1, 0}, .radius = 0.7f, .intensity = 2, .range = 30}),
            rd::rectLight({.position = {0.3f, 1, 0.2f}, .direction = {1, 0, 0}, .width = 1, .height = 1, .range = 30, .twoSided = true}),
        };
        for (std::size_t l = 0; l < lights.size(); ++l)
        {
            CAPTURE(l);
            scene.lights = {{.light = lights[l]}};
            for (const glm::vec3 p : {glm::vec3(0, 0, 0), glm::vec3(1.5f, 0, 0.5f), glm::vec3(-2, 0, 1), glm::vec3(4, 0, -3)})
            {
                CAPTURE(p.x);
                const float expected = lights[l].strength * rd::areaLightWindow(lights[l], p) * rd::areaLightFormFactor(lights[l], p, {0, 1, 0});
                const glm::vec3 value = directAt(scene, tracer, p, {0, 1, 0}, samples(16, 1));
                CHECK(value.x == doctest::Approx(expected).epsilon(2e-3));
            }
        }
        // Derrière une lumière à une face : rien.
        scene.lights = {{.light = lights[0]}};
        CHECK(directAt(scene, tracer, {0, 3, 0}, {0, -1, 0}, samples(16, 1)) == glm::vec3(0.0f));
    }

    TEST_CASE("M10-L7c3 penumbra of a box under a rectangle light: width from the geometry, monotonic, exact outside")
    {
        // Rectangle 1 × 1 à 4 m, face au sol. Boîte x ∈ [-1.5, 0], y ∈ [1.5, 2] : l'ombre commence (ombre totale) à x = -0,3
        // (arête basse) et finit (pleine lumière) à x = 0,5 (arête haute) : pénombre de 0,8 m.
        const rd::Light light = rd::rectLight({.position = {0, 4, 0}, .direction = {0, -1, 0}, .width = 1, .height = 1, .intensity = 5, .range = 40});
        rd::LightmapScene open;
        addFloor(open);
        open.lights = {{.light = light}};
        rd::LightmapScene shadowed = open;
        addBox(shadowed, {-1.5f, 1.5f, -3.0f}, {0.0f, 2.0f, 3.0f});
        const rd::TriangleBvh openTracer = tracerFor(open);
        const rd::TriangleBvh shadowTracer = tracerFor(shadowed);
        const rd::LightmapSettings settings = samples(1024, 1);

        std::vector<float> xs;
        std::vector<float> ratios;
        for (int i = 0; i <= 100; ++i)
        {
            const float x = -1.0f + 0.02f * static_cast<float>(i);
            const glm::vec3 p(x, 0, 0);
            const float full = directAt(open, openTracer, p, {0, 1, 0}, settings, static_cast<std::uint32_t>(i)).x;
            const float value = directAt(shadowed, shadowTracer, p, {0, 1, 0}, settings, static_cast<std::uint32_t>(i)).x;
            REQUIRE(full > 0.0f);
            xs.push_back(x);
            ratios.push_back(value / full);
        }
        float start = 2.0f;
        float end = 2.0f;
        int drops = 0;
        for (std::size_t i = 0; i < xs.size(); ++i)
        {
            if (start > 1.0f && ratios[i] > 1e-3f)
            {
                start = xs[i];
            }
            if (end > 1.0f && ratios[i] >= 0.999f)
            {
                end = xs[i];
            }
            if (i > 0 && ratios[i] < ratios[i - 1] - 0.02f)
            {
                ++drops;
            }
        }
        MESSAGE("penumbra from x = " << start << " to x = " << end << " (geometry: -0.3 to 0.5)");
        CHECK(std::abs(start + 0.3f) <= 0.07f);
        CHECK(std::abs(end - 0.5f) <= 0.07f);
        CHECK(std::abs((end - start) - 0.8f) <= 0.1f);
        CHECK(drops == 0);
        CHECK(ratios.front() == 0.0f); // ombre totale : exactement 0
        CHECK(ratios.back() == 1.0f);  // pleine lumière : exactement la valeur sans ombre
        // Part visible de la source (aire) : 0,5 + 5x/3 sous l'arête basse (x < 0), 0,5 + x sous l'arête haute ; les poids
        // cos θ cos θ' / r² l'écartent à peine de cette droite.
        int far = 0;
        for (std::size_t i = 0; i < xs.size(); ++i)
        {
            const float x = xs[i];
            const float area = std::clamp(x < 0.0f ? 0.5f + x * 5.0f / 3.0f : 0.5f + x, 0.0f, 1.0f);
            far += std::abs(ratios[i] - area) <= 0.06f ? 0 : 1;
        }
        CHECK(far == 0);
        CHECK(ratios[50] == doctest::Approx(0.5f).epsilon(0.1));
    }

    TEST_CASE("M10-L7c3 complete and partial occlusion: point, sun, rectangle, disk")
    {
        rd::LightmapScene scene;
        addFloor(scene);
        addBox(scene, {-20, -1, -20}, {20, 2, 20}); // pièce fermée autour du sol, lumières et ciel dehors
        const rd::TriangleBvh closed = tracerFor(scene);
        const rd::LightmapSettings settings = samples(64, 64);
        scene.lights = {
            {.light = rd::pointLight({.position = {0, 4, 0}, .intensity = 10, .range = 50}), .sourceRadius = 0.0f},
            {.light = rd::pointLight({.position = {1, 4, 0}, .intensity = 10, .range = 50}), .sourceRadius = 0.5f},
            {.light = rd::directionalLight({.direction = {0.2f, -1, 0}, .intensity = 3}), .sourceAngle = 10.0f},
            {.light = rd::rectLight({.position = {0, 4, 0}, .direction = {0, -1, 0}, .width = 2, .height = 2, .intensity = 4, .range = 50})},
            {.light = rd::diskLight({.position = {0, 4, 0}, .direction = {0, -1, 0}, .radius = 1, .intensity = 4, .range = 50})},
        };
        scene.sky.ambient = glm::vec3(1.0f);
        CHECK(directAt(scene, closed, {0, 0, 0}, {0, 1, 0}, settings) == glm::vec3(0.0f));
        CHECK(directAt(scene, closed, {3, 0, -2}, {0, 1, 0}, settings) == glm::vec3(0.0f));

        // Partielle : demi-plan x < 0 juste sous la lumière ; au point sous son centre, la moitié de la source est cachée.
        rd::LightmapScene half;
        addFloor(half);
        addQuad(half, {-20, 3.9f, -20}, {20, 0, 0}, {0, 0, 40});
        const rd::TriangleBvh halfTracer = tracerFor(half);
        rd::LightmapScene open;
        addFloor(open);
        const rd::TriangleBvh openTracer = tracerFor(open);
        const std::array<rd::LightmapLight, 3> partial = {{
            {.light = rd::diskLight({.position = {0, 4, 0}, .direction = {0, -1, 0}, .radius = 0.5f, .intensity = 4, .range = 50})},
            {.light = rd::rectLight({.position = {0, 4, 0}, .direction = {0, -1, 0}, .width = 1, .height = 1, .intensity = 4, .range = 50})},
            {.light = rd::pointLight({.position = {0, 4, 0}, .intensity = 10, .range = 50}), .sourceRadius = 0.5f},
        }};
        for (std::size_t l = 0; l < partial.size(); ++l)
        {
            CAPTURE(l);
            half.lights = {partial[l]};
            open.lights = {partial[l]};
            const float full = directAt(open, openTracer, {0, 0, 0}, {0, 1, 0}, samples(1024, 1)).x;
            const float value = directAt(half, halfTracer, {0, 0, 0}, {0, 1, 0}, samples(1024, 1)).x;
            REQUIRE(full > 0.0f);
            CHECK(value / full == doctest::Approx(0.5f).epsilon(0.06));
        }
    }

    TEST_CASE("M10-L7c3 sky occluded under a roof: 1 - form factor of the roof; open sky and environment exact")
    {
        rd::LightmapScene scene;
        scene.sky.ambient = glm::vec3(0.8f, 0.6f, 0.4f);
        const rd::LightmapSettings settings = samples(1, 4096);
        {
            const rd::TriangleBvh none = tracerFor(scene);
            CHECK(directAt(scene, none, {0, 0, 0}, {0, 1, 0}, settings) == scene.sky.ambient);
        }
        // Toit carré de demi-côté 1 à 1 m au-dessus du point : quatre rectangles 1 × 1 au-dessus d'un coin.
        addQuad(scene, {-1, 1, -1}, {2, 0, 0}, {0, 0, 2});
        const rd::TriangleBvh roof = tracerFor(scene);
        const double expected = 1.0 - 4.0 * parallelRectangleCorner(1.0, 1.0, 1.0);
        const glm::vec3 value = directAt(scene, roof, {0, 0, 0}, {0, 1, 0}, settings);
        MESSAGE("sky seen under the roof: " << value.x / 0.8f << " (analytic " << expected << ")");
        CHECK(value.x / 0.8f == doctest::Approx(expected).epsilon(0.04));
        CHECK(value.z / 0.4f == doctest::Approx(value.x / 0.8f).epsilon(1e-5));
        // Toit immense : plus de ciel.
        rd::LightmapScene closed;
        closed.sky = scene.sky;
        addQuad(closed, {-500, 1, -500}, {1000, 0, 0}, {0, 0, 1000});
        CHECK(directAt(closed, tracerFor(closed), {0, 0, 0}, {0, 1, 0}, settings) == glm::vec3(0.0f));

        // Environnement en SH sans rien autour : exactement l'irradiance / π de l'IBL à la normale (et une ambiante comptée au ciel).
        rd::LightmapScene sky;
        rd::ShIrradiance sh = rd::ShIrradiance::uniform({0.3f, 0.3f, 0.3f});
        sh.coefficients[1] = glm::vec3(0.2f, 0.1f, 0.05f);
        sky.sky.environment = sh.coefficients;
        sky.lights = {{.light = rd::ambientLight({0.1f, 0.1f, 0.1f}, 1.0f)}};
        const rd::TriangleBvh empty = tracerFor(sky);
        for (const glm::vec3 n : {glm::vec3(0, 1, 0), glm::vec3(0, 0, 1), glm::normalize(glm::vec3(1, -1, 0.5f))})
        {
            const glm::vec3 got = directAt(sky, empty, {0, 0, 0}, n, samples(1, 64));
            const glm::vec3 want = sh.evaluate(n) + glm::vec3(0.1f);
            CHECK(got.x == doctest::Approx(want.x).epsilon(1e-6));
            CHECK(got.z == doctest::Approx(want.z).epsilon(1e-6));
        }
    }

    TEST_CASE("M10-L7c3 determinism: same bytes with 1 or N threads, frozen checksum (cross-platform), stateless hashed random")
    {
        const rd::LightmapScene scene = checksumScene();
        const std::vector<rd::LightmapSurfacePoint> points = checksumPoints();
        rd::LightmapSettings settings = samples(16, 16);
        settings.seed = 0x5eed;
        const auto bake = [&](core::TaskSystem *tasks) {
            std::vector<glm::vec3> radiance(points.size(), glm::vec3(-1.0f));
            rd::CpuLightmapTracer tracer(tasks);
            REQUIRE(tracer.bake(scene, points, settings, radiance).has_value());
            return radiance;
        };

        const std::vector<glm::vec3> serial = bake(nullptr);
        core::TaskSystem one(1);
        core::TaskSystem many(8);
        const std::vector<glm::vec3> withOne = bake(&one);
        const std::vector<glm::vec3> withMany = bake(&many);
        CHECK(std::memcmp(serial.data(), withOne.data(), serial.size() * sizeof(glm::vec3)) == 0);
        CHECK(std::memcmp(serial.data(), withMany.data(), serial.size() * sizeof(glm::vec3)) == 0);

        // Entrées figées à part : si la somme des sorties diffère sur une plateforme, celle-ci dit si la scène elle-même diffère
        // (tirages du test, fabriques de lumières) ou le calcul.
        core::Fnv1a input;
        for (const rd::LightmapTriangle &t : scene.triangles)
        {
            for (const glm::vec3 &p : t.positions)
            {
                input.f32(p.x);
                input.f32(p.y);
                input.f32(p.z);
            }
        }
        for (const rd::LightmapSurfacePoint &p : points)
        {
            for (const float f : {p.position.x, p.position.y, p.position.z, p.normal.x, p.normal.y, p.normal.z})
            {
                input.f32(f);
            }
        }
        for (const rd::LightmapLight &l : scene.lights)
        {
            for (const float f : {l.light.position.x, l.light.position.y, l.light.position.z, l.light.direction.x, l.light.direction.y,
                                  l.light.direction.z, l.light.axis.x, l.light.axis.y, l.light.axis.z, l.light.strength, l.light.outerCone,
                                  l.light.innerCone, l.light.a, l.light.b, l.light.halfWidth, l.light.halfHeight})
            {
                input.f32(f);
            }
        }
        MESSAGE("lightmap direct input checksum: " << input.value());
        CHECK(input.value() == 0xe13fd738c85a3bceull);

        core::Fnv1a hash;
        int lit = 0;
        for (const glm::vec3 &v : serial)
        {
            hash.f32(v.x);
            hash.f32(v.y);
            hash.f32(v.z);
            lit += v.x > 0.0f ? 1 : 0;
        }
        MESSAGE("lightmap direct checksum: " << hash.value() << ", " << lit << " lit points of " << points.size());
        CHECK(lit > static_cast<int>(points.size()) / 2);
        // Somme figée : elle doit être la même sur Linux x64 et arm64, macOS et Windows (règle 9). Un écart sur une plateforme est
        // un bug à corriger (fonction de la libm, FMA, ordre des opérations), pas une valeur à changer.
        CHECK(hash.value() == 0x2b859f731707dca1ull);

        // Le point i seul, hors de la cuisson : même valeur (le hasard ne dépend que de (graine, point, échantillon, dimension)).
        const rd::TriangleBvh bvh = tracerFor(scene);
        CHECK(directAt(scene, bvh, points[300].position, points[300].normal, settings, 300) == serial[300]);
        // Une autre graine change le résultat.
        settings.seed = 1;
        const std::vector<glm::vec3> other = bake(nullptr);
        CHECK(std::memcmp(serial.data(), other.data(), serial.size() * sizeof(glm::vec3)) != 0);
        // Hachage sans état : même clé, même nombre ; une coordonnée de la clé de plus ou de moins le change ; dans [0, 1).
        const float x = rd::lightmapRandom(3, 10, 0, 5, 2);
        CHECK(x == rd::lightmapRandom(3, 10, 0, 5, 2));
        CHECK(x != rd::lightmapRandom(3, 11, 0, 5, 2));
        CHECK(x != rd::lightmapRandom(3, 10, 1, 5, 2));
        CHECK(x != rd::lightmapRandom(3, 10, 0, 6, 2));
        CHECK(x != rd::lightmapRandom(3, 10, 0, 5, 3));
        CHECK(x != rd::lightmapRandom(3ull << 32u, 10, 0, 5, 2));
        double mean = 0.0;
        for (std::uint32_t i = 0; i < 4096; ++i)
        {
            const float r = rd::lightmapRandom(0, i, 0, 0, 0);
            REQUIRE(r >= 0.0f);
            REQUIRE(r < 1.0f);
            mean += r;
        }
        CHECK(mean / 4096.0 == doctest::Approx(0.5).epsilon(0.03));
    }

    TEST_CASE("M10-L7c3 indicative speed: rays per second on a few thousand triangles (loaded machine, informative only)")
    {
        rd::LightmapScene scene;
        addFloor(scene, 30.0f);
        core::Random random(99);
        for (std::uint32_t i = 0; i < 400; ++i)
        {
            const float x = random.range(-28.0f, 27.0f);
            const float z = random.range(-28.0f, 27.0f);
            const glm::vec3 lo(x, 0.0f, z);
            addBox(scene, lo, lo + draw3(random, {0.2f, 1.5f}, {0.2f, 4.0f}, {0.2f, 1.5f}), i);
        }
        const auto start = std::chrono::steady_clock::now();
        const rd::TriangleBvh tracer = tracerFor(scene);
        const double buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

        constexpr int kRays = 200000;
        std::vector<rd::BvhRay> rays(kRays);
        for (rd::BvhRay &ray : rays)
        {
            ray.origin = draw3(random, {-25.0f, 25.0f}, {0.05f, 3.0f}, {-25.0f, 25.0f});
            ray.direction = randomUnit(random);
        }
        int hits = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (const rd::BvhRay &ray : rays)
        {
            hits += tracer.closestHit(ray) ? 1 : 0;
        }
        const auto t1 = std::chrono::steady_clock::now();
        int blocked = 0;
        for (const rd::BvhRay &ray : rays)
        {
            blocked += tracer.anyHit(ray) ? 1 : 0;
        }
        const auto t2 = std::chrono::steady_clock::now();
        const double closest = kRays / std::chrono::duration<double>(t1 - t0).count();
        const double occlusion = kRays / std::chrono::duration<double>(t2 - t1).count();
        MESSAGE(scene.triangles.size() << " triangles, BVH " << tracer.stats().nodes << " nodes, depth " << tracer.stats().depth << ", built in "
                                       << buildMs << " ms; one thread: " << closest / 1e6 << " M closest-hit rays/s, " << occlusion / 1e6
                                       << " M occlusion rays/s");
        CHECK(hits == blocked);
        CHECK(hits > kRays / 2);
    }
}
