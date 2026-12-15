// EXT-03 (M10 bis L7) : tracé de rayons logiciel sur GPU et `RayTracingScene`.
//   - suite « raytracing/bvh » (sans GPU) : choix de la voie selon des `Capabilities` simulées, BVH à deux niveaux (parcours CPU
//     = recherche brute en double sur les rayons de L1), mêmes octets deux fois et somme figée (CI : toutes les plateformes),
//     refus ;
//   - suite « renderer/raytracing » (GPU) : `ray_query.glsl` en compute, logiciel sur OpenGL et Vulkan == référence CPU (scène
//     et rayons du test de L1, `tests/rhi/raytracing_gpu_tests.cpp`), matériel == logiciel == référence quand les ray queries
//     existent (sautées sur lavapipe en 128 bits, G1095 : le logiciel y tourne), repli kDisable / kCustom, image d'ombres et
//     d'occlusion ambiante par rayons (avant / après ; `OROSMO_RT_IMAGE_DIR` pour écrire les PNG) et coût indicatif.
#include <doctest/doctest.h>

#include <orosmo/core/hash.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/ray_tracing_scene.hpp>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numbers>
#include <optional>

namespace rd = orosmo::renderer;

namespace
{

// ── Scène et rayons du test de L1 (raytracing_gpu_tests.cpp) ──────────────────────────────────────────────────────────
struct D3
{
    double x = 0, y = 0, z = 0;
};
D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
D3 operator*(D3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
D3 cross(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
D3 normalize(D3 a) { return a * (1.0 / std::sqrt(dot(a, a))); }

// Géométries des deux maillages de L1 : A = cube indexé + triangle non indexé, B = sphère UV indexée.
struct Meshes
{
    std::vector<glm::vec3> cubePos;
    std::vector<std::uint32_t> cubeIdx;
    std::vector<glm::vec3> finPos;
    std::vector<glm::vec3> spherePos;
    std::vector<std::uint32_t> sphereIdx;

    Meshes()
    {
        for (int i = 0; i < 8; ++i)
        {
            cubePos.push_back({(i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f});
        }
        cubeIdx = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
        finPos = {{-0.5f, 0.6f, 0.2f}, {0.5f, 0.6f, 0.2f}, {0.0f, 1.2f, 0.2f}};
        sphere(8, 12, 0.6);
    }

    void sphere(std::uint32_t stacks, std::uint32_t slices, double radius)
    {
        spherePos.clear();
        sphereIdx.clear();
        for (std::uint32_t i = 0; i <= stacks; ++i)
        {
            for (std::uint32_t j = 0; j <= slices; ++j)
            {
                const double theta = std::numbers::pi * i / stacks;
                const double phi = 2.0 * std::numbers::pi * j / slices;
                spherePos.push_back({static_cast<float>(radius * std::sin(theta) * std::cos(phi)),
                                     static_cast<float>(radius * std::cos(theta)),
                                     static_cast<float>(radius * std::sin(theta) * std::sin(phi))});
            }
        }
        for (std::uint32_t i = 0; i < stacks; ++i)
        {
            for (std::uint32_t j = 0; j < slices; ++j)
            {
                const std::uint32_t a = i * (slices + 1) + j;
                const std::uint32_t b = a + slices + 1;
                if (i != 0)
                    sphereIdx.insert(sphereIdx.end(), {a, b, a + 1});
                if (i != stacks - 1)
                    sphereIdx.insert(sphereIdx.end(), {a + 1, b, b + 1});
            }
        }
    }

    std::vector<rd::RayTracingGeometry> a() const { return {{cubePos, cubeIdx}, {finPos, {}}}; }
    std::vector<rd::RayTracingGeometry> b() const { return {{spherePos, sphereIdx}}; }
};

// Transformation de L1 : R = Rz * Ry, échelle uniforme, translation.
glm::mat4 makeTransform(double scale, double angleY, double angleZ, D3 t)
{
    const double cy = std::cos(angleY), sy = std::sin(angleY), cz = std::cos(angleZ), sz = std::sin(angleZ);
    const double r[3][3] = {{cz * cy, -sz, cz * sy}, {sz * cy, cz, sz * sy}, {-sy, 0, cy}};
    glm::mat4 m(1.0f);
    for (int row = 0; row < 3; ++row)
    {
        for (int col = 0; col < 3; ++col)
            m[col][row] = static_cast<float>(r[row][col] * scale);
    }
    m[3] = glm::vec4(static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.z), 1.0f);
    return m;
}

struct TestInstance
{
    int mesh = 0; // 0 : A, 1 : B
    glm::mat4 transform{1.0f};
    std::uint32_t id = 0;
    std::uint8_t mask = 0xFF;
};

std::vector<TestInstance> sceneInstances(const glm::mat4 &first)
{
    return {
        {0, first, 10, 0xFF},
        {1, makeTransform(1.0, 0.0, 0.0, {2.0, 0.0, 0.0}), 20, 0xFF},
        {0, makeTransform(0.8, 0.35, 0.52, {0.0, 2.0, -1.0}), 30, 0xFF},
        {1, makeTransform(1.5, 0.0, 0.0, {0.2, -2.0, 1.0}), rd::kRayTracingMaxInstanceId, 0xFF},
        {0, makeTransform(3.0, 0.0, 0.0, {0.0, 0.0, 4.0}), 50, 0x02}, // masquée pour cullMask = 0x01
    };
}

std::vector<TestInstance> movedInstances()
{
    std::vector<TestInstance> out = sceneInstances(makeTransform(1.2, 0.4, 0.1, {-1.5, -0.5, 0.5}));
    out[2].transform = makeTransform(0.8, -0.3, 0.9, {0.5, 2.2, -0.5});
    return out;
}

struct Ray
{
    float origin[4]; // w : tMin
    float dir[4];    // w : tMax
};

std::vector<Ray> makeRays()
{
    std::vector<Ray> rays;
    constexpr int kGrid = 40;
    for (int j = 0; j < kGrid; ++j)
    {
        for (int i = 0; i < kGrid; ++i)
        {
            const float x = -4.0f + 8.0f * (static_cast<float>(i) + 0.37f) / kGrid;
            const float y = -4.0f + 8.0f * (static_cast<float>(j) + 0.61f) / kGrid;
            rays.push_back({{x, y, 10.0f, 0.001f}, {0.0f, 0.0f, -1.0f, 100.0f}});
            const D3 dir = normalize(D3{x, y, -1.0} - D3{0.3, 0.2, 8.0});
            rays.push_back(
                {{0.3f, 0.2f, 8.0f, 0.001f}, {static_cast<float>(dir.x), static_cast<float>(dir.y), static_cast<float>(dir.z), 100.0f}});
        }
    }
    return rays;
}

// Référence en double, recherche brute (comme L1) : marque les rayons proches d'une arête ou d'un second hit (non comparés).
struct RefHit
{
    bool hit = false;
    double t = 0;
    std::uint32_t id = 0, geometry = 0, primitive = 0;
    double u = 0, v = 0;
    D3 normal{};
    bool robust = true;
};

constexpr double kEdgeMargin = 2e-3;

D3 apply(const glm::mat4 &m, const glm::vec3 &p)
{
    return {double(m[0][0]) * p.x + double(m[1][0]) * p.y + double(m[2][0]) * p.z + double(m[3][0]),
            double(m[0][1]) * p.x + double(m[1][1]) * p.y + double(m[2][1]) * p.z + double(m[3][1]),
            double(m[0][2]) * p.x + double(m[1][2]) * p.y + double(m[2][2]) * p.z + double(m[3][2])};
}

RefHit traceReference(const Ray &ray, const Meshes &meshes, const std::vector<TestInstance> &instances, std::uint32_t cullMask)
{
    const D3 o{ray.origin[0], ray.origin[1], ray.origin[2]};
    const D3 d{ray.dir[0], ray.dir[1], ray.dir[2]};
    RefHit best;
    double second = std::numeric_limits<double>::infinity();
    bool nearEdge = false;
    const std::vector<rd::RayTracingGeometry> a = meshes.a();
    const std::vector<rd::RayTracingGeometry> b = meshes.b();
    for (const TestInstance &inst : instances)
    {
        if ((inst.mask & cullMask) == 0)
            continue;
        const std::vector<rd::RayTracingGeometry> &geometries = inst.mesh == 0 ? a : b;
        for (std::uint32_t g = 0; g < geometries.size(); ++g)
        {
            for (std::uint32_t p = 0; p < rd::rayTracingTriangleCount(geometries[g]); ++p)
            {
                const auto tri = rd::rayTracingTriangle(geometries[g], p);
                const D3 w0 = apply(inst.transform, tri[0]), w1 = apply(inst.transform, tri[1]), w2 = apply(inst.transform, tri[2]);
                const D3 e1 = w1 - w0, e2 = w2 - w0;
                const D3 pv = cross(d, e2);
                const double det = dot(e1, pv);
                if (std::abs(det) < 1e-12)
                    continue;
                const D3 s = o - w0;
                const double u = dot(s, pv) / det;
                const D3 q = cross(s, e1);
                const double v = dot(d, q) / det;
                const double t = dot(e2, q) / det;
                if (t < ray.origin[3] || t > ray.dir[3])
                    continue;
                const double margin = std::min({u, v, 1.0 - u - v});
                if (std::abs(margin) < kEdgeMargin)
                    nearEdge = true;
                if (margin < 0.0)
                    continue;
                if (!best.hit || t < best.t)
                {
                    second = best.hit ? best.t : second;
                    best = {true, t, inst.id, g, p, u, v, normalize(cross(e1, e2)), true};
                }
                else
                {
                    second = std::min(second, t);
                }
            }
        }
    }
    best.robust = !nearEdge && (!best.hit || second - best.t > 1e-3);
    return best;
}

// Scène CPU à deux niveaux (même contenu que la RayTracingScene des tests GPU).
rd::RayTracingBvh buildCpuBvh(const Meshes &meshes, const std::vector<TestInstance> &instances)
{
    rd::RayTracingBvh bvh;
    const auto a = meshes.a();
    const auto b = meshes.b();
    REQUIRE(bvh.addMesh(a).value() == 0u);
    REQUIRE(bvh.addMesh(b).value() == 1u);
    std::vector<rd::RayTracingBvhInstance> list;
    for (const TestInstance &i : instances)
        list.push_back({static_cast<std::uint32_t>(i.mesh), i.transform, i.id, i.mask});
    REQUIRE(bvh.setInstances(list).has_value());
    return bvh;
}

std::uint64_t checksum(const rd::RayTracingBvh &bvh)
{
    orosmo::core::Fnv1a h;
    auto add = [&](std::span<const std::byte> bytes)
    {
        h.u64(bytes.size());
        for (std::byte b : bytes)
            h.byte(static_cast<std::uint8_t>(b));
    };
    add(std::as_bytes(bvh.nodes()));
    add(std::as_bytes(bvh.triangles()));
    add(std::as_bytes(bvh.instances()));
    const rd::RayTracingGpuHeader header = bvh.header();
    add(std::as_bytes(std::span(&header, 1)));
    return h.value();
}

// Scène du checksum : coordonnées exactes en flottant (pas de sin / cos de la bibliothèque C, dont l'arrondi dépend de la
// plateforme), rotations par le triplet pythagoricien (0,6 ; 0,8), générateur congruentiel entier.
rd::RayTracingBvh checksumBvh()
{
    std::uint32_t state = 12345u;
    auto next = [&]
    {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) * (1.0f / 16777216.0f); // [0, 1), exact
    };
    std::vector<glm::vec3> soup;
    for (int i = 0; i < 300 * 3; ++i)
    {
        const float x = next() * 8.0f - 4.0f;
        const float y = next() * 8.0f - 4.0f;
        const float z = next() * 8.0f - 4.0f;
        soup.push_back({x, y, z});
    }
    const Meshes meshes;
    rd::RayTracingBvh bvh;
    REQUIRE(bvh.addMesh(meshes.a()).has_value());
    const rd::RayTracingGeometry soupGeometry{soup, {}};
    REQUIRE(bvh.addMesh(std::span(&soupGeometry, 1)).has_value());
    std::vector<rd::RayTracingBvhInstance> instances;
    for (int k = 0; k < 40; ++k)
    {
        glm::mat4 m(1.0f);
        if (k % 2 == 1)
        {
            // Rotation autour de y : cos 0,6, sin 0,8 ; échelle 1,5.
            m[0] = glm::vec4(0.9f, 0.0f, -1.2f, 0.0f);
            m[1] = glm::vec4(0.0f, 1.5f, 0.0f, 0.0f);
            m[2] = glm::vec4(1.2f, 0.0f, 0.9f, 0.0f);
        }
        m[3] = glm::vec4(static_cast<float>(k % 8) * 3.0f - 10.0f, static_cast<float>(k / 8) * 2.5f, next() * 4.0f, 1.0f);
        instances.push_back({static_cast<std::uint32_t>(k % 3 == 0 ? 1 : 0), m, static_cast<std::uint32_t>(k * 7),
                             static_cast<std::uint8_t>(1u << (k % 8))});
    }
    REQUIRE(bvh.setInstances(instances).has_value());
    return bvh;
}

Capabilities caps(bool compute, std::uint32_t storage, bool rayQuery, bool as)
{
    Capabilities c;
    c.compute = compute;
    c.maxStorageBufferBindings = storage;
    c.rayQuery = rayQuery;
    c.accelerationStructure = as;
    return c;
}

} // namespace

TEST_SUITE("raytracing/bvh")
{
    TEST_CASE("EXT-03: RayTracingFallback picks hardware, software, disabled or custom from simulated Capabilities")
    {
        using rd::RayTracingFallback;
        using rd::RayTracingMode;
        const Capabilities vulkanRt = caps(true, 64, true, true);
        const Capabilities vulkan = caps(true, 64, false, false);
        const Capabilities gl43 = caps(true, 8, false, false);
        const Capabilities noCompute = caps(false, 8, false, false);
        const Capabilities fewSsbo = caps(true, 3, false, false);
        const Capabilities halfRt = caps(true, 64, true, false); // ray queries sans structures : pas de matériel

        for (RayTracingFallback f : {RayTracingFallback::kSoftware, RayTracingFallback::kDisable, RayTracingFallback::kCustom})
        {
            CHECK(rd::chooseRayTracingMode(vulkanRt, f) == RayTracingMode::kHardware);
        }
        CHECK(rd::chooseRayTracingMode(vulkanRt, RayTracingFallback::kSoftware, false) == RayTracingMode::kSoftware);
        CHECK(rd::chooseRayTracingMode(vulkanRt, RayTracingFallback::kDisable, false) == RayTracingMode::kDisabled);
        CHECK(rd::chooseRayTracingMode(vulkan, RayTracingFallback::kSoftware) == RayTracingMode::kSoftware);
        CHECK(rd::chooseRayTracingMode(gl43, RayTracingFallback::kSoftware) == RayTracingMode::kSoftware);
        CHECK(rd::chooseRayTracingMode(halfRt, RayTracingFallback::kSoftware) == RayTracingMode::kSoftware);
        CHECK(rd::chooseRayTracingMode(gl43, RayTracingFallback::kDisable) == RayTracingMode::kDisabled);
        CHECK(rd::chooseRayTracingMode(gl43, RayTracingFallback::kCustom) == RayTracingMode::kCustom);
        CHECK(rd::chooseRayTracingMode(noCompute, RayTracingFallback::kSoftware) == RayTracingMode::kDisabled);
        CHECK(rd::chooseRayTracingMode(fewSsbo, RayTracingFallback::kSoftware) == RayTracingMode::kDisabled);
        CHECK(rd::chooseRayTracingMode(noCompute, RayTracingFallback::kCustom) == RayTracingMode::kCustom);
        CHECK(std::string(rd::rayTracingModeName(RayTracingMode::kSoftware)) == "software");
    }

    TEST_CASE("EXT-03: the two-level BVH traversal matches a brute-force double reference on the rays of L1 (closest and any hit)")
    {
        const Meshes meshes;
        const std::vector<Ray> rays = makeRays();
        for (const std::vector<TestInstance> &instances :
             {sceneInstances(makeTransform(1.0, 0.0, 0.0, {-2.0, 0.3, 0.0})), movedInstances()})
        {
            const rd::RayTracingBvh bvh = buildCpuBvh(meshes, instances);
            CHECK(bvh.header().instanceCount == 5u);
            CHECK(bvh.meshes().size() == 2u);
            CHECK(bvh.meshes()[0].geometryCount == 2u);
            CHECK(bvh.meshes()[1].geometryBase == 2u);
            std::size_t compared = 0, hits = 0;
            for (std::size_t i = 0; i < rays.size(); ++i)
            {
                const Ray &r = rays[i];
                const glm::vec3 o(r.origin[0], r.origin[1], r.origin[2]);
                const glm::vec3 d(r.dir[0], r.dir[1], r.dir[2]);
                const RefHit ref = traceReference(r, meshes, instances, 0x01);
                const auto got = bvh.closestHit(o, r.origin[3], d, r.dir[3], 0x01);
                // Occlusion : toujours cohérente avec le closest hit du même parcours.
                CHECK(bvh.anyHit(o, r.origin[3], d, r.dir[3], 0x01) == got.has_value());
                if (!ref.robust)
                    continue;
                ++compared;
                INFO("ray ", i);
                REQUIRE(got.has_value() == ref.hit);
                if (!ref.hit)
                    continue;
                ++hits;
                CHECK(std::abs(got->t - ref.t) <= 1e-4 * std::max(1.0, ref.t));
                CHECK(got->instanceId == ref.id);
                CHECK(got->geometry == ref.geometry);
                CHECK(got->primitive == ref.primitive);
                CHECK(std::abs(got->u - ref.u) <= 1e-4);
                CHECK(std::abs(got->v - ref.v) <= 1e-4);
                CHECK(bvh.triangles()[got->triangle].primitive == got->primitive);
                CHECK(bvh.instances()[got->instanceIndex].instanceId == got->instanceId);
            }
            MESSAGE("CPU two-level BVH: ", compared, " of ", rays.size(), " rays compared, ", hits, " hits");
            CHECK(compared >= rays.size() * 9 / 10);
            CHECK(hits >= 200);
        }
    }

    TEST_CASE("EXT-03: the two-level BVH is deterministic (same bytes twice, frozen checksum) and adding a mesh keeps the top level")
    {
        const rd::RayTracingBvh first = checksumBvh();
        const rd::RayTracingBvh second = checksumBvh();
        REQUIRE(first.nodes().size() == second.nodes().size());
        CHECK(std::memcmp(first.nodes().data(), second.nodes().data(), first.nodes().size_bytes()) == 0);
        CHECK(std::memcmp(first.triangles().data(), second.triangles().data(), first.triangles().size_bytes()) == 0);
        CHECK(std::memcmp(first.instances().data(), second.instances().data(), first.instances().size_bytes()) == 0);
        const std::uint64_t sum = checksum(first);
        MESSAGE("two-level BVH checksum ", sum, " (", first.nodes().size(), " nodes, ", first.triangles().size(), " triangles, ",
                first.instances().size(), " instances, TLAS depth ", first.tlasStats().depth, ")");
        // Somme figée : la CI la vérifie sur toutes les plateformes ; un écart est un bug de déterminisme (règle 9).
        CHECK(sum == 0x8d105cd1a12f780full);
        CHECK(checksum(second) == sum);

        // Ajouter un maillage après les instances : la TLAS reste valide (nœuds décalés), mêmes réponses qu'une construction neuve.
        const Meshes meshes;
        const std::vector<TestInstance> instances = sceneInstances(makeTransform(1.0, 0.0, 0.0, {-2.0, 0.3, 0.0}));
        rd::RayTracingBvh late = buildCpuBvh(meshes, instances);
        const rd::RayTracingGeometry extra{meshes.finPos, {}};
        REQUIRE(late.addMesh(std::span(&extra, 1)).value() == 2u);
        const rd::RayTracingBvh fresh = buildCpuBvh(meshes, instances);
        CHECK(late.tlasRoot() == fresh.tlasRoot() + late.meshes()[2].nodeCount);
        for (const Ray &r : makeRays())
        {
            const glm::vec3 o(r.origin[0], r.origin[1], r.origin[2]);
            const glm::vec3 d(r.dir[0], r.dir[1], r.dir[2]);
            const auto a = late.closestHit(o, r.origin[3], d, r.dir[3], 0x01);
            const auto b = fresh.closestHit(o, r.origin[3], d, r.dir[3], 0x01);
            REQUIRE(a.has_value() == b.has_value());
            if (a)
            {
                CHECK(a->t == b->t);
                CHECK(a->instanceId == b->instanceId);
                CHECK(a->primitive == b->primitive);
            }
        }
    }

    TEST_CASE("EXT-03: RayTracingBvh refuses bad geometry and bad instances")
    {
        const std::vector<glm::vec3> tri = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
        const std::vector<glm::vec3> two = {{0, 0, 0}, {1, 0, 0}};
        const std::vector<glm::vec3> nan = {{0, 0, 0}, {1, 0, 0}, {0, std::numeric_limits<float>::quiet_NaN(), 0}};
        const std::vector<std::uint32_t> badIndex = {0, 1, 3};
        rd::RayTracingBvh bvh;
        auto refused = [&](std::vector<rd::RayTracingGeometry> g)
        {
            auto r = bvh.addMesh(g);
            return !r && r.error().code == ErrorCode::kInvalidArgument;
        };
        CHECK(refused({}));
        CHECK(refused({{two, {}}}));
        CHECK(refused({{nan, {}}}));
        CHECK(refused({{tri, badIndex}}));
        CHECK(refused({{tri, {}}, {{}, {}}}));
        REQUIRE(bvh.addMesh(std::vector<rd::RayTracingGeometry>{{tri, {}}}).value() == 0u);

        auto instanceRefused = [&](rd::RayTracingBvhInstance i)
        {
            auto r = bvh.setInstances(std::span(&i, 1));
            return !r && r.error().code == ErrorCode::kInvalidArgument;
        };
        CHECK(instanceRefused({.mesh = 1}));
        CHECK(instanceRefused({.mesh = 0, .instanceId = rd::kRayTracingMaxInstanceId + 1}));
        glm::mat4 flat(1.0f);
        flat[1][1] = 0.0f;
        CHECK(instanceRefused({.mesh = 0, .transform = flat}));
        glm::mat4 projective(1.0f);
        projective[2][3] = 1.0f;
        CHECK(instanceRefused({.mesh = 0, .transform = projective}));
        glm::mat4 inf(1.0f);
        inf[3][0] = std::numeric_limits<float>::infinity();
        CHECK(instanceRefused({.mesh = 0, .transform = inf}));
        CHECK(bvh.header().instanceCount == 0u);
        // Inverse des lignes : objet -> monde -> objet redonne le point.
        std::array<glm::vec4, 3> to{};
        std::array<glm::vec4, 3> from{};
        const glm::mat4 m = makeTransform(1.7, 0.3, -1.1, {1.0, -2.0, 3.0});
        rd::rayTracingRows(m, to, from);
        const glm::vec3 p(0.3f, -0.7f, 1.1f);
        const glm::vec3 w(glm::dot(to[0], glm::vec4(p, 1.0f)), glm::dot(to[1], glm::vec4(p, 1.0f)), glm::dot(to[2], glm::vec4(p, 1.0f)));
        const glm::vec3 back(glm::dot(from[0], glm::vec4(w, 1.0f)), glm::dot(from[1], glm::vec4(w, 1.0f)),
                             glm::dot(from[2], glm::vec4(w, 1.0f)));
        CHECK(glm::length(back - p) < 1e-5f);
    }
}

// ── GPU ────────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{

std::filesystem::path includeRoot() { return tests::repoRoot(__FILE__) / "shaders" / "include"; }

struct GpuHit // std430, 48 octets
{
    float t;
    std::uint32_t instanceId;
    std::uint32_t primitive;
    std::uint32_t geometry;
    float bary[2];
    std::uint32_t hit;
    std::uint32_t any;
    float normal[4];
};
static_assert(sizeof(GpuHit) == 48);

constexpr const char *kTraceCompute = R"(#version 460
#include "orosmo/ray_query.glsl"
layout(local_size_x = 64) in;
struct Ray { vec4 origin; vec4 dir; };
struct Hit { float t; uint instanceId; uint primitive; uint geometry; vec2 bary; uint hit; uint any; vec4 normal; };
layout(std430, set = 0, binding = 4) readonly buffer Rays { Ray rays[]; };
layout(std430, set = 0, binding = 5) writeonly buffer Hits { Hit hits[]; };
layout(push_constant) uniform Push { uint count; uint cullMask; } pc;
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.count)
        return;
    Ray r = rays[i];
    RtHit h;
    bool found = rtTraceClosest(r.origin.xyz, r.origin.w, r.dir.xyz, r.dir.w, pc.cullMask, h);
    Hit o;
    o.t = found ? h.t : -1.0;
    o.instanceId = h.instanceId;
    o.primitive = h.primitive;
    o.geometry = h.geometry;
    o.bary = h.barycentrics;
    o.hit = found ? 1u : 0u;
    o.any = rtTraceAny(r.origin.xyz, r.origin.w, r.dir.xyz, r.dir.w, pc.cullMask) ? 1u : 0u;
    o.normal = found ? vec4(rtHitNormal(h), 0.0) : vec4(0.0);
    hits[i] = o;
})";

// Instances de la scène GPU (dans l'ordre de `instances`).
std::vector<rd::RayTracingInstanceId> addTestInstances(rd::RayTracingScene &scene, rd::RayTracingMeshId a, rd::RayTracingMeshId b,
                                                       const std::vector<TestInstance> &instances)
{
    std::vector<rd::RayTracingInstanceId> ids;
    for (const TestInstance &i : instances)
    {
        auto id = scene.addInstance({.mesh = i.mesh == 0 ? a : b, .transform = i.transform, .instanceId = i.id, .mask = i.mask});
        REQUIRE(id.has_value());
        ids.push_back(*id);
    }
    return ids;
}

// Trace `rays` dans `scene` en compute (ray_query.glsl) ; renvoie les hits du GPU et la durée GPU (ms, -1 sans minuterie).
struct Tracer
{
    Gpu &gpu;
    rd::RayTracingScene &scene;
    ShaderHandle shader;
    PipelineHandle pipeline;
    BufferHandle rays, hits;
    QueryPoolHandle timer;
    std::uint32_t count = 0;

    Tracer(Gpu &g, rd::RayTracingScene &s, const std::vector<Ray> &list) : gpu(g), scene(s), count(static_cast<std::uint32_t>(list.size()))
    {
        CompileOptions options;
        options.name = "ray_tracing_tests.comp";
        options.defines = scene.shaderDefines();
        options.includeResolver = fileIncludeResolver({includeRoot()});
        auto made = createShaderFromGlsl(*gpu, ShaderStage::kCompute, kTraceCompute, options);
        INFO("shader: ", made ? "" : made.error().message);
        REQUIRE(made.has_value());
        shader = *made;
        auto p = gpu->createComputePipeline({.compute = shader, .debugName = "rt.trace"});
        INFO("pipeline: ", p ? "" : p.error().message);
        REQUIRE(p.has_value());
        pipeline = *p;
        rays = gpu.buffer(BufferUsage::kStorage, bytesOf(list), 0, "rays");
        hits = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, list.size() * sizeof(GpuHit), "hits");
        if (gpu->capabilities().timestampQueries)
        {
            auto pool = gpu->createQueryPool(2, "rt.timer");
            REQUIRE(pool.has_value());
            timer = *pool;
        }
    }

    BindGroupHandle group() const
    {
        BindGroupDesc g;
        scene.appendBindings(g.entries, 0);
        g.entries.push_back({.binding = 4, .type = BindingType::kStorageBuffer, .buffer = rays});
        g.entries.push_back({.binding = 5, .type = BindingType::kStorageBuffer, .buffer = hits});
        g.debugName = "rt.trace";
        auto made = gpu->createBindGroup(g);
        INFO("bind group: ", made ? "" : made.error().message);
        REQUIRE(made.has_value());
        return *made;
    }

    // Commit + tracé dans un même encodeur, puis lecture.
    std::vector<GpuHit> trace(double *gpuMs = nullptr)
    {
        auto encoder = gpu->createCommandEncoder();
        auto committed = scene.commit(*encoder);
        INFO("commit: ", committed ? "" : committed.error().message);
        REQUIRE(committed.has_value());
        const BindGroupHandle bindings = group();
        const std::uint32_t push[2] = {count, 0x01};
        if (!timer.isNull())
            encoder->writeTimestamp(timer, 0);
        encoder->bindComputePipeline(pipeline);
        encoder->setBindGroup(0, bindings);
        encoder->setPushConstants(std::as_bytes(std::span(push)));
        encoder->dispatch((count + 63) / 64, 1, 1);
        if (!timer.isNull())
            encoder->writeTimestamp(timer, 1);
        auto submitted = gpu->submit(std::move(encoder));
        INFO("submit: ", submitted ? "" : submitted.error().message);
        REQUIRE(submitted.has_value());
        auto bytes = gpu->readBuffer(hits, 0, count * sizeof(GpuHit));
        REQUIRE(bytes.has_value());
        std::vector<GpuHit> out(count);
        std::memcpy(out.data(), bytes->data(), bytes->size());
        if (gpuMs != nullptr)
        {
            *gpuMs = -1.0;
            if (!timer.isNull())
            {
                gpu->waitIdle();
                auto ts = gpu->readTimestamps(timer, 0, 2);
                if (ts && ts->size() == 2 && (*ts)[1] >= (*ts)[0])
                    *gpuMs = static_cast<double>((*ts)[1] - (*ts)[0]) * 1e-6;
            }
        }
        gpu->destroy(bindings);
        return out;
    }
};

// Compare les hits du GPU à la référence en double et au parcours CPU de la BVH (logiciel seulement) ; renvoie les rayons
// comparés.
std::size_t compareHits(const std::vector<Ray> &rays, const std::vector<GpuHit> &gpu, const Meshes &meshes,
                        const std::vector<TestInstance> &instances, std::size_t &hitCount)
{
    std::size_t compared = 0;
    hitCount = 0;
    for (std::size_t i = 0; i < rays.size(); ++i)
    {
        const RefHit ref = traceReference(rays[i], meshes, instances, 0x01);
        const GpuHit &h = gpu[i];
        // Occlusion et closest hit du même parcours : toujours d'accord.
        CHECK(h.any == h.hit);
        if (!ref.robust)
            continue;
        ++compared;
        INFO("ray ", i, " origin (", rays[i].origin[0], ", ", rays[i].origin[1], ", ", rays[i].origin[2], ") dir (", rays[i].dir[0], ", ",
             rays[i].dir[1], ", ", rays[i].dir[2], ")");
        REQUIRE(h.hit == (ref.hit ? 1u : 0u));
        if (!ref.hit)
            continue;
        ++hitCount;
        CHECK(std::abs(h.t - ref.t) <= 1e-3 * std::max(1.0, ref.t));
        CHECK(h.instanceId == ref.id);
        CHECK(h.geometry == ref.geometry);
        CHECK(h.primitive == ref.primitive);
        CHECK(std::abs(h.bary[0] - ref.u) <= 2e-3);
        CHECK(std::abs(h.bary[1] - ref.v) <= 2e-3);
        CHECK(std::abs(h.normal[0] * ref.normal.x + h.normal[1] * ref.normal.y + h.normal[2] * ref.normal.z) > 0.999);
    }
    return compared;
}

// Périphérique Vulkan avec ray queries matérielles ; nul (avec un message) sans le support, ou sur lavapipe en 128 bits (G1095).
std::unique_ptr<Device> makeRayQueryDevice(bool &skipped)
{
    REQUIRE_GPU_ALLOWED();
    skipped = false;
    if (!isBackendCompiled(Backend::kVulkan))
        return nullptr;
    DeviceDesc desc;
    desc.backend = Backend::kVulkan;
    desc.surface.size = {32, 32};
    desc.enableRayQuery = true;
    auto created = createDevice(desc);
    if (!created)
    {
        MESSAGE("no Vulkan 1.3 device: ", created.error().message);
        return nullptr;
    }
    const std::string &name = (*created)->capabilities().deviceName;
    if (!(*created)->capabilities().rayQuery)
    {
        WARN_MESSAGE(false, "Skipped (no hardware ray query on ", name, "): Capabilities::rayQuery is false");
        skipped = true;
        return nullptr;
    }
    if (name.starts_with("llvmpipe") && name.find(", 128 bits)") != std::string::npos)
    {
        WARN_MESSAGE(false, "Skipped (G1095, lavapipe bug: acceleration structure builds crash with 4-wide subgroups) on ", name);
        skipped = true;
        return nullptr;
    }
    return std::move(*created);
}

// ── Image d'ombres et d'occlusion ambiante par rayons ────────────────────────────────────────────────────────────────
constexpr std::uint32_t kImageWidth = 320;
constexpr std::uint32_t kImageHeight = 200;

struct Camera
{
    glm::vec4 origin{0.0f, 2.6f, 5.2f, 0.0f};
    glm::vec4 forward{};
    glm::vec4 right{};
    glm::vec4 up{};
    Camera()
    {
        const glm::vec3 f = glm::normalize(glm::vec3(0.0f, 0.4f, 0.0f) - glm::vec3(origin));
        const glm::vec3 r = glm::normalize(glm::cross(f, glm::vec3(0, 1, 0)));
        const glm::vec3 u = glm::cross(r, f);
        const float tanHalf = 0.45f;
        forward = glm::vec4(f, 0.0f);
        right = glm::vec4(r * tanHalf * (static_cast<float>(kImageWidth) / kImageHeight), 0.0f);
        up = glm::vec4(u * tanHalf, 0.0f);
    }
    glm::vec3 direction(std::uint32_t x, std::uint32_t y) const
    {
        const float nx = (static_cast<float>(x) + 0.5f) / kImageWidth * 2.0f - 1.0f;
        const float ny = 1.0f - (static_cast<float>(y) + 0.5f) / kImageHeight * 2.0f;
        return glm::vec3(forward) + nx * glm::vec3(right) + ny * glm::vec3(up);
    }
};

const glm::vec3 kSun = glm::normalize(glm::vec3(-0.75f, 0.6f, 0.45f)); // bas, à gauche : ombres longues vers la droite

constexpr const char *kShadeCompute = R"(#version 460
#include "orosmo/ray_query.glsl"
layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, set = 0, binding = 4) writeonly buffer Pixels { uint pixels[]; };
layout(push_constant) uniform Push { vec4 origin; vec4 forward; vec4 right; vec4 up; vec4 sun; uvec4 info; } pc; // info : w, h, rayons, échantillons AO
uint pcg(uint v) { uint s = v * 747796405u + 2891336453u; uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u; return (w >> 22u) ^ w; }
float rnd(inout uint seed) { seed = pcg(seed); return float(seed >> 8u) * (1.0 / 16777216.0); }
vec3 albedoOf(uint id) { return id == 1u ? vec3(0.75) : id == 2u ? vec3(0.9, 0.45, 0.2) : id == 3u ? vec3(0.25, 0.45, 0.9) : vec3(0.3, 0.8, 0.4); }
void main()
{
    uvec2 p = gl_GlobalInvocationID.xy;
    if (p.x >= pc.info.x || p.y >= pc.info.y)
        return;
    vec2 ndc = vec2((float(p.x) + 0.5) / float(pc.info.x) * 2.0 - 1.0, 1.0 - (float(p.y) + 0.5) / float(pc.info.y) * 2.0);
    vec3 dir = pc.forward.xyz + ndc.x * pc.right.xyz + ndc.y * pc.up.xyz;
    vec3 color = mix(vec3(0.75, 0.85, 1.0), vec3(0.35, 0.55, 0.9), clamp(ndc.y * 0.5 + 0.5, 0.0, 1.0));
    RtHit h;
    if (rtTraceClosest(pc.origin.xyz, 0.0, dir, 1000.0, 0xFFu, h))
    {
        vec3 n = rtHitNormal(h);
        if (dot(n, dir) > 0.0)
            n = -n;
        vec3 x = rtHitPosition(pc.origin.xyz, dir, h) + n * 1e-3;
        float direct = max(dot(n, pc.sun.xyz), 0.0);
        float ambient = 1.0;
        if (pc.info.z != 0u)
        {
            if (direct > 0.0 && rtTraceAny(x, 0.0, pc.sun.xyz, 1000.0, 0xFFu))
                direct = 0.0;
            // Occlusion ambiante : rayons en cosinus sur l'hémisphère, longueur 1,5.
            vec3 t = normalize(abs(n.y) < 0.9 ? cross(n, vec3(0, 1, 0)) : cross(n, vec3(1, 0, 0)));
            vec3 b = cross(n, t);
            uint seed = p.y * 7919u + p.x * 104729u + 17u;
            uint open = 0u;
            for (uint s = 0u; s < pc.info.w; ++s)
            {
                float r1 = rnd(seed);
                float r2 = rnd(seed);
                float r = sqrt(r1);
                float phi = 6.2831853 * r2;
                vec3 d = t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(0.0, 1.0 - r1));
                if (!rtTraceAny(x, 0.0, d, 1.5, 0xFFu))
                    ++open;
            }
            ambient = float(open) / float(max(pc.info.w, 1u));
        }
        color = albedoOf(h.instanceId) * (0.85 * direct + 0.4 * ambient);
    }
    pixels[p.y * pc.info.x + p.x] = packUnorm4x8(vec4(pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0));
})";

struct ShadePush
{
    glm::vec4 origin, forward, right, up, sun;
    std::uint32_t info[4];
};
static_assert(sizeof(ShadePush) == 96);

// Scène de l'image : sol, deux boîtes, une sphère fine (16 384 triangles) ; identifiants = matériaux.
struct ImageScene
{
    std::vector<glm::vec3> ground = {{-6, 0, -6}, {6, 0, -6}, {6, 0, 6}, {-6, 0, -6}, {6, 0, 6}, {-6, 0, 6}};
    Meshes meshes;
    ImageScene() { meshes.sphere(64, 128, 1.0); }

    void fill(rd::RayTracingScene &scene, rd::RayTracingBvh *cpu) const
    {
        const rd::RayTracingGeometry g{ground, {}};
        const rd::RayTracingGeometry box{meshes.cubePos, meshes.cubeIdx};
        const auto sphere = meshes.b();
        const auto groundId = scene.addMesh(std::span(&g, 1), "ground").value();
        const auto boxId = scene.addMesh(std::span(&box, 1), "box").value();
        const auto sphereId = scene.addMesh(sphere, "sphere").value();
        const std::vector<std::pair<rd::RayTracingInstanceDesc, std::uint32_t>> list = {
            {{.mesh = groundId, .instanceId = 1}, 0},
            {{.mesh = boxId, .transform = makeTransform(1.0, 0.5, 0.0, {-0.9, 0.5, 0.0}), .instanceId = 2}, 1},
            {{.mesh = boxId, .transform = makeTransform(0.6, -0.3, 0.0, {0.5, 0.3, 1.3}), .instanceId = 4}, 1},
            {{.mesh = sphereId, .transform = makeTransform(0.6, 0.0, 0.0, {1.0, 0.6, -0.2}), .instanceId = 3}, 2},
        };
        std::vector<rd::RayTracingBvhInstance> cpuList;
        for (const auto &[desc, mesh] : list)
        {
            REQUIRE(scene.addInstance(desc).has_value());
            cpuList.push_back({mesh, desc.transform, desc.instanceId, desc.mask});
        }
        if (cpu != nullptr)
        {
            REQUIRE(cpu->addMesh(std::span(&g, 1)).has_value());
            REQUIRE(cpu->addMesh(std::span(&box, 1)).has_value());
            REQUIRE(cpu->addMesh(sphere).has_value());
            REQUIRE(cpu->setInstances(cpuList).has_value());
        }
    }
};

// Rend l'image (avec ou sans rayons d'ombre et d'occlusion) ; durée GPU en ms (-1 sans minuterie).
rd::Image shade(Gpu &gpu, rd::RayTracingScene &scene, bool rays, std::uint32_t aoSamples, double &gpuMs, double &wallMs)
{
    CompileOptions options;
    options.name = "ray_tracing_shade.comp";
    options.defines = scene.shaderDefines();
    options.includeResolver = fileIncludeResolver({includeRoot()});
    auto shader = createShaderFromGlsl(*gpu, ShaderStage::kCompute, kShadeCompute, options);
    INFO("shader: ", shader ? "" : shader.error().message);
    REQUIRE(shader.has_value());
    auto pipeline = gpu->createComputePipeline({.compute = *shader, .debugName = "rt.shade"});
    REQUIRE(pipeline.has_value());
    const BufferHandle pixels =
        gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, std::uint64_t{kImageWidth} * kImageHeight * 4, "rt.pixels");
    QueryPoolHandle timer;
    if (gpu->capabilities().timestampQueries)
        timer = gpu->createQueryPool(2, "rt.shade.timer").value();

    auto encoder = gpu->createCommandEncoder();
    REQUIRE(scene.commit(*encoder).has_value());
    BindGroupDesc g;
    scene.appendBindings(g.entries, 0);
    g.entries.push_back({.binding = 4, .type = BindingType::kStorageBuffer, .buffer = pixels});
    const BindGroupHandle group = gpu->createBindGroup(g).value();
    const Camera camera;
    ShadePush push{camera.origin, camera.forward,        camera.right,
                   camera.up,     glm::vec4(kSun, 0.0f), {kImageWidth, kImageHeight, rays ? 1u : 0u, aoSamples}};
    if (!timer.isNull())
        encoder->writeTimestamp(timer, 0);
    encoder->bindComputePipeline(*pipeline);
    encoder->setBindGroup(0, group);
    encoder->setPushConstants(std::as_bytes(std::span(&push, 1)));
    encoder->dispatch((kImageWidth + 7) / 8, (kImageHeight + 7) / 8, 1);
    if (!timer.isNull())
        encoder->writeTimestamp(timer, 1);
    gpu->waitIdle();
    const auto start = std::chrono::steady_clock::now();
    auto submitted = gpu->submit(std::move(encoder));
    INFO("submit: ", submitted ? "" : submitted.error().message);
    REQUIRE(submitted.has_value());
    gpu->waitIdle();
    // Lecture comprise : OpenGL peut n'exécuter les commandes qu'à la lecture (ses horodatages sont alors inutilisables).
    auto bytes = gpu->readBuffer(pixels, 0, std::uint64_t{kImageWidth} * kImageHeight * 4);
    wallMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    REQUIRE(bytes.has_value());
    gpuMs = -1.0;
    if (!timer.isNull())
    {
        gpu->waitIdle();
        auto ts = gpu->readTimestamps(timer, 0, 2);
        if (ts && (*ts)[1] >= (*ts)[0])
            gpuMs = static_cast<double>((*ts)[1] - (*ts)[0]) * 1e-6;
        gpu->destroy(timer);
    }
    gpu->destroy(group);
    gpu->destroy(*pipeline);
    gpu->destroy(*shader);
    gpu->destroy(pixels);
    rd::Image image;
    image.width = kImageWidth;
    image.height = kImageHeight;
    image.rgba.resize(bytes->size());
    std::memcpy(image.rgba.data(), bytes->data(), bytes->size());
    return image;
}

int luminance(const rd::Image &image, std::uint32_t x, std::uint32_t y)
{
    const std::size_t i = (std::size_t{y} * image.width + x) * 4;
    return (image.rgba[i] + image.rgba[i + 1] + image.rgba[i + 2]) / 3;
}

void saveImage(const rd::Image &image, const std::string &name)
{
    const char *dir = std::getenv("OROSMO_RT_IMAGE_DIR");
    if (dir == nullptr || *dir == '\0')
        return;
    std::filesystem::create_directories(dir);
    const auto path = std::filesystem::path(dir) / (name + ".png");
    CHECK(rd::savePng(image, path).has_value());
    MESSAGE("wrote ", path.string());
}

// Vérifie l'image « après » contre le parcours CPU : pixels du sol à l'ombre du soleil (rayon CPU), plus sombres qu'« avant ».
void checkShadows(const rd::Image &before, const rd::Image &after, const rd::RayTracingBvh &cpu)
{
    const Camera camera;
    std::size_t shadowed = 0, darker = 0, lit = 0, same = 0;
    for (std::uint32_t y = 0; y < kImageHeight; y += 2)
    {
        for (std::uint32_t x = 0; x < kImageWidth; x += 2)
        {
            const glm::vec3 o(camera.origin);
            const glm::vec3 d = camera.direction(x, y);
            const auto hit = cpu.closestHit(o, 0.0f, d, 1000.0f, 0xFF);
            if (!hit || hit->instanceId != 1u)
                continue; // seulement le sol
            const glm::vec3 p = o + hit->t * d + glm::vec3(0.0f, 1e-3f, 0.0f);
            const bool occluded = cpu.anyHit(p, 0.0f, kSun, 1000.0f, 0xFF);
            // Marge : ignorer les pixels au bord d'une ombre (le GPU arrondit autrement).
            const glm::vec3 side = glm::normalize(glm::cross(kSun, glm::vec3(0, 1, 0))) * 0.03f;
            if (cpu.anyHit(p + side, 0.0f, kSun, 1000.0f, 0xFF) != occluded || cpu.anyHit(p - side, 0.0f, kSun, 1000.0f, 0xFF) != occluded)
                continue;
            if (occluded)
            {
                ++shadowed;
                darker += luminance(after, x, y) + 25 < luminance(before, x, y) ? 1 : 0;
            }
            else
            {
                ++lit;
                same += luminance(after, x, y) <= luminance(before, x, y) ? 1 : 0;
            }
        }
    }
    MESSAGE("shadow check: ", darker, " of ", shadowed, " shadowed ground pixels darker with rays; ", same, " of ", lit,
            " lit ones not brighter");
    CHECK(shadowed >= 100);
    CHECK(darker >= shadowed * 98 / 100);
    CHECK(same == lit); // l'occlusion ambiante n'éclaircit jamais
}

} // namespace

TEST_SUITE("renderer/raytracing")
{
    TEST_CASE("EXT-03: software ray tracing in compute (ray_query.glsl) matches the CPU reference on OpenGL and Vulkan")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            auto created = rd::RayTracingScene::create(*gpu, {.debugName = "rt.test"});
            REQUIRE(created.has_value());
            rd::RayTracingScene &scene = **created;
            // Périphérique sans enableRayQuery : jamais de matériel ; le logiciel marche partout (OpenGL 4.3 compris).
            REQUIRE(scene.mode() == rd::RayTracingMode::kSoftware);
            CHECK(scene.supported());
            REQUIRE(scene.shaderDefines().size() == 1u);
            CHECK(scene.shaderDefines()[0].first == "OROSMO_RT_SOFTWARE");
            MESSAGE("software ray tracing on ", gpu->capabilities().deviceName);

            const Meshes meshes;
            const auto a = scene.addMesh(meshes.a(), "a").value();
            const auto b = scene.addMesh(meshes.b(), "b").value();
            const std::vector<TestInstance> instances = sceneInstances(makeTransform(1.0, 0.0, 0.0, {-2.0, 0.3, 0.0}));
            const std::vector<rd::RayTracingInstanceId> ids = addTestInstances(scene, a, b, instances);
            const std::vector<Ray> rays = makeRays();
            Tracer tracer(gpu, scene, rays);
            double ms = 0.0;
            std::vector<GpuHit> result = tracer.trace(&ms);
            std::size_t hits = 0;
            std::size_t compared = compareHits(rays, result, meshes, instances, hits);
            MESSAGE("software build: ", compared, " of ", rays.size(), " rays compared, ", hits, " hits; GPU ", ms, " ms (closest + any)");
            CHECK(compared >= rays.size() * 9 / 10);
            CHECK(hits >= 200);
            CHECK(scene.stats().commits == 1u);
            CHECK(scene.stats().instances == 5u);
            CHECK(scene.stats().triangles == 12u + 1u + 168u);

            // Même parcours que le CPU (RayTracingBvh::closestHit) : mêmes instances, géométries, primitives sur les rayons robustes.
            const rd::RayTracingBvh &cpu = scene.softwareBvh();
            std::size_t twins = 0;
            for (std::size_t i = 0; i < rays.size(); ++i)
            {
                if (!traceReference(rays[i], meshes, instances, 0x01).robust)
                    continue;
                const glm::vec3 o(rays[i].origin[0], rays[i].origin[1], rays[i].origin[2]);
                const glm::vec3 d(rays[i].dir[0], rays[i].dir[1], rays[i].dir[2]);
                const auto c = cpu.closestHit(o, rays[i].origin[3], d, rays[i].dir[3], 0x01);
                REQUIRE(c.has_value() == (result[i].hit == 1u));
                if (c)
                {
                    ++twins;
                    CHECK(std::abs(c->t - result[i].t) <= 1e-4f * std::max(1.0f, c->t));
                    CHECK(c->instanceId == result[i].instanceId);
                    CHECK(c->primitive == result[i].primitive);
                }
            }
            CHECK(twins == hits);

            // Transformations changées : seule la TLAS est reconstruite (mêmes liaisons), mêmes vérifications.
            const std::uint64_t revision = scene.bindingsRevision();
            const std::vector<TestInstance> moved = movedInstances();
            REQUIRE(scene.setTransform(ids[0], moved[0].transform).has_value());
            REQUIRE(scene.setTransform(ids[2], moved[2].transform).has_value());
            result = tracer.trace();
            compared = compareHits(rays, result, meshes, moved, hits);
            MESSAGE("software update: ", compared, " of ", rays.size(), " rays compared, ", hits, " hits");
            CHECK(compared >= rays.size() * 9 / 10);
            CHECK(hits >= 200);
            CHECK(scene.bindingsRevision() == revision);

            // Retirer une instance (la sphère d'id 20) : mêmes réponses que la scène sans elle.
            REQUIRE(scene.removeInstance(ids[1]).has_value());
            CHECK((scene.removeInstance(ids[1]).error().code == ErrorCode::kNotFound));
            std::vector<TestInstance> fewer = moved;
            fewer.erase(fewer.begin() + 1);
            result = tracer.trace();
            compared = compareHits(rays, result, meshes, fewer, hits);
            CHECK(compared >= rays.size() * 9 / 10);
            CHECK(scene.stats().instances == 4u);

            // Refus.
            CHECK((scene.addInstance({.mesh = rd::RayTracingMeshId{7}}).error().code == ErrorCode::kInvalidArgument));
            CHECK((scene.setTransform(rd::RayTracingInstanceId{99}, glm::mat4(1.0f)).error().code == ErrorCode::kNotFound));
            gpu->waitIdle();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("EXT-03: hardware ray queries through RayTracingScene match the software path and the CPU reference")
    {
        bool skipped = false;
        std::unique_ptr<Device> owned = makeRayQueryDevice(skipped);
        if (skipped)
            return;
        SKIP_TEST_IF_NULL(owned.get(), "Vulkan 1.3 device");
        Gpu gpu(std::move(owned));
        MESSAGE("hardware and software ray tracing on ", gpu->capabilities().deviceName);

        auto hardware = rd::RayTracingScene::create(*gpu, {.instanceCapacity = 2, .debugName = "rt.hw"}).value();
        auto software = rd::RayTracingScene::create(*gpu, {.allowHardware = false, .debugName = "rt.sw"}).value();
        REQUIRE(hardware->mode() == rd::RayTracingMode::kHardware);
        REQUIRE(software->mode() == rd::RayTracingMode::kSoftware);
        CHECK(hardware->shaderDefines()[0].first == "OROSMO_RT_HARDWARE");

        const Meshes meshes;
        const std::vector<TestInstance> instances = sceneInstances(makeTransform(1.0, 0.0, 0.0, {-2.0, 0.3, 0.0}));
        std::vector<rd::RayTracingInstanceId> hwIds;
        for (rd::RayTracingScene *scene : {hardware.get(), software.get()})
        {
            const auto a = scene->addMesh(meshes.a()).value();
            const auto b = scene->addMesh(meshes.b()).value();
            auto ids = addTestInstances(*scene, a, b, instances);
            if (scene == hardware.get())
                hwIds = ids;
        }
        const std::vector<Ray> rays = makeRays();
        Tracer hwTracer(gpu, *hardware, rays);
        Tracer swTracer(gpu, *software, rays);
        double hwMs = 0.0, swMs = 0.0;
        const std::vector<GpuHit> hw = hwTracer.trace(&hwMs);
        const std::vector<GpuHit> sw = swTracer.trace(&swMs);
        // 5 instances pour une capacité de 2 : la TLAS a été recréée plus grande.
        CHECK(hardware->bindingsRevision() >= 1u);
        std::size_t hits = 0;
        std::size_t compared = compareHits(rays, hw, meshes, instances, hits);
        MESSAGE("hardware: ", compared, " of ", rays.size(), " rays compared, ", hits, " hits; GPU ", hwMs, " ms; software ", swMs, " ms");
        CHECK(compared >= rays.size() * 9 / 10);
        CHECK(hits >= 200);
        std::size_t agree = 0;
        for (std::size_t i = 0; i < rays.size(); ++i)
        {
            if (!traceReference(rays[i], meshes, instances, 0x01).robust)
                continue;
            REQUIRE(hw[i].hit == sw[i].hit);
            if (hw[i].hit == 0u)
                continue;
            ++agree;
            CHECK(hw[i].instanceId == sw[i].instanceId);
            CHECK(hw[i].geometry == sw[i].geometry);
            CHECK(hw[i].primitive == sw[i].primitive);
            CHECK(std::abs(hw[i].t - sw[i].t) <= 1e-3f * std::max(1.0f, hw[i].t));
            CHECK(std::abs(hw[i].bary[0] - sw[i].bary[0]) <= 2e-3f);
            CHECK(std::abs(hw[i].bary[1] - sw[i].bary[1]) <= 2e-3f);
        }
        CHECK(agree == hits);

        // Mise à jour des transformations (TLAS mise à jour en place) : toujours conforme.
        const std::vector<TestInstance> moved = movedInstances();
        REQUIRE(hardware->setTransform(hwIds[0], moved[0].transform).has_value());
        REQUIRE(hardware->setTransform(hwIds[2], moved[2].transform).has_value());
        compared = compareHits(rays, hwTracer.trace(), meshes, moved, hits);
        MESSAGE("hardware update: ", compared, " of ", rays.size(), " rays compared, ", hits, " hits");
        CHECK(compared >= rays.size() * 9 / 10);
        gpu->waitIdle();
        gpu.expectNoValidationErrors();
    }

    TEST_CASE("EXT-03: the fallback is read from Capabilities; kDisable and kCustom build nothing")
    {
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            const auto before = gpu->stats();
            for (rd::RayTracingFallback fallback : {rd::RayTracingFallback::kDisable, rd::RayTracingFallback::kCustom})
            {
                auto scene = rd::RayTracingScene::create(*gpu, {.fallback = fallback}).value();
                const rd::RayTracingMode expected =
                    fallback == rd::RayTracingFallback::kDisable ? rd::RayTracingMode::kDisabled : rd::RayTracingMode::kCustom;
                CHECK(scene->mode() == expected);
                CHECK_FALSE(scene->supported());
                CHECK(scene->shaderDefines().empty());
                const Meshes meshes;
                CHECK((scene->addMesh(meshes.a()).error().code == ErrorCode::kUnsupported));
                auto encoder = gpu->createCommandEncoder();
                CHECK((scene->commit(*encoder).error().code == ErrorCode::kUnsupported));
                std::vector<BindGroupEntry> entries;
                scene->appendBindings(entries, 0);
                CHECK(entries.empty());
            }
            CHECK(gpu->stats().buffers == before.buffers); // rien de créé
            CHECK((rd::RayTracingScene::create(*gpu, {.instanceCapacity = 0}).error().code == ErrorCode::kInvalidArgument));

            // Scène vide : un commit sans instance donne une scène où aucun rayon ne touche.
            auto empty = rd::RayTracingScene::create(*gpu).value();
            const std::vector<Ray> rays = makeRays();
            Tracer tracer(gpu, *empty, rays);
            for (const GpuHit &h : tracer.trace())
            {
                CHECK(h.hit == 0u);
                CHECK(h.any == 0u);
            }
            gpu->waitIdle();
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("EXT-03: ray-traced sun shadows and ambient occlusion in compute (image before/after, indicative cost)")
    {
        // Voies : logiciel sur chaque backend, puis matériel si disponible.
        std::vector<std::pair<std::string, rd::Image>> afters;
        auto run = [&](Gpu &gpu, bool allowHardware, const std::string &label)
        {
            auto scene = rd::RayTracingScene::create(*gpu, {.allowHardware = allowHardware, .debugName = "rt.image"}).value();
            REQUIRE(scene->supported());
            const ImageScene content;
            rd::RayTracingBvh cpu;
            content.fill(*scene, &cpu);
            constexpr std::uint32_t kAo = 16;
            double beforeMs = 0.0, afterMs = 0.0, beforeWall = 0.0, afterWall = 0.0;
            // Premier passage : chauffe (compilation paresseuse du pilote) ; mesures au second.
            (void)shade(gpu, *scene, true, kAo, afterMs, afterWall);
            const rd::Image before = shade(gpu, *scene, false, kAo, beforeMs, beforeWall);
            const rd::Image after = shade(gpu, *scene, true, kAo, afterMs, afterWall);
            const std::string name = label + "-" + rd::rayTracingModeName(scene->mode());
            saveImage(before, name + "-avant");
            saveImage(after, name + "-apres");
            checkShadows(before, after, cpu);
            const double rays = static_cast<double>(kImageWidth) * kImageHeight * (2.0 + kAo);
            const double timed = afterMs > 0.01 ? afterMs : afterWall; // horodatages absents ou incohérents : temps mur
            MESSAGE(name, " on ", gpu->capabilities().deviceName, ": ", scene->stats().triangles, " triangles, CPU build ",
                    scene->stats().lastMeshBuildMs, " ms (meshes) + ", scene->stats().lastInstanceBuildMs,
                    " ms (instances); GPU timestamps ", beforeMs, " ms primary only, ", afterMs, " ms with shadows + AO x", kAo,
                    "; submit to read-back ", beforeWall, " / ", afterWall, " ms; at most ", rays / (timed * 1e3), " Mrays/s");
            afters.emplace_back(name, after);
            gpu->waitIdle();
            gpu.expectNoValidationErrors();
        };
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            SKIP_TEST_IF_NULL(gpu.device.get(), "GPU device");
            run(gpu, true, tests::backendName(backend));
        }
        bool skipped = false;
        std::unique_ptr<Device> owned = makeRayQueryDevice(skipped);
        if (owned)
        {
            Gpu gpu(std::move(owned));
            run(gpu, true, "vulkan-rq");
            run(gpu, false, "vulkan-rq");
        }
        // Mêmes images d'une voie à l'autre, aux bords près (arrondis des intersections).
        for (std::size_t i = 1; i < afters.size(); ++i)
        {
            auto diff = rd::compareImages(afters[0].second, afters[i].second, 24);
            REQUIRE(diff.has_value());
            MESSAGE(afters[0].first, " vs ", afters[i].first, ": ", diff->outOfTolerance, " of ", diff->pixels,
                    " pixels beyond 24/255, mean ", diff->meanDelta);
            CHECK(diff->outOfTolerance * 100 <= diff->pixels);
        }
    }
}
