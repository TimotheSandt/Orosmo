// EXT-03 (M10 bis L1) : ray queries matérielles sur Vulkan. Un compute construit BLAS et TLAS (cube, triangle non opaque,
// sphère, copies instanciées, une instance masquée), tire une grille de rayons et compare chaque hit (t, instance, géométrie,
// primitive, barycentriques) à une référence CPU en force brute ; même chose après une mise à jour (kUpdate) de la TLAS ; un
// fragment trace un rayon d'ombre. OpenGL et Vulkan sans `enableRayQuery` refusent proprement. Sans le support (pilote trop
// ancien : CI), les cas Vulkan sont sautés avec un message, d'après `Capabilities` ; de même sur lavapipe en 128 bits (G1095).
#include <doctest/doctest.h>

#include "rhi/gpu_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>

namespace
{

struct V3
{
    double x = 0, y = 0, z = 0;
};
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 normalize(V3 a) { return a * (1.0 / std::sqrt(dot(a, a))); }

// Géométrie CPU d'une géométrie de BLAS : triangles dans l'ordre des primitives.
struct Mesh
{
    std::vector<std::array<V3, 3>> triangles;
    bool opaque = true;
};

Mesh cubeMesh(std::vector<float> &positions, std::vector<std::uint16_t> &indices)
{
    positions.clear();
    for (int i = 0; i < 8; ++i)
    {
        positions.push_back((i & 1) ? 0.5f : -0.5f);
        positions.push_back((i & 2) ? 0.5f : -0.5f);
        positions.push_back((i & 4) ? 0.5f : -0.5f);
    }
    indices = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    Mesh m;
    for (std::size_t t = 0; t < indices.size(); t += 3)
    {
        std::array<V3, 3> tri;
        for (int k = 0; k < 3; ++k)
        {
            const std::size_t v = indices[t + static_cast<std::size_t>(k)] * 3u;
            tri[static_cast<std::size_t>(k)] = {positions[v], positions[v + 1], positions[v + 2]};
        }
        m.triangles.push_back(tri);
    }
    return m;
}

// Sphère UV, sommets au pas de 16 octets (vec4 : le stride n'est pas 12), indices 32 bits.
Mesh sphereMesh(std::vector<float> &positions, std::vector<std::uint32_t> &indices)
{
    constexpr std::uint32_t kStacks = 8;
    constexpr std::uint32_t kSlices = 12;
    constexpr double kRadius = 0.6;
    positions.clear();
    indices.clear();
    std::vector<V3> v;
    for (std::uint32_t i = 0; i <= kStacks; ++i)
    {
        for (std::uint32_t j = 0; j <= kSlices; ++j)
        {
            const double theta = std::numbers::pi * i / kStacks;
            const double phi = 2.0 * std::numbers::pi * j / kSlices;
            const V3 p{kRadius * std::sin(theta) * std::cos(phi), kRadius * std::cos(theta), kRadius * std::sin(theta) * std::sin(phi)};
            v.push_back(p);
            positions.insert(positions.end(), {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z), 1.0f});
        }
    }
    Mesh m;
    auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c)
    {
        indices.insert(indices.end(), {a, b, c});
        // Positions telles que le GPU les lit (flottants 32 bits).
        auto f = [&](std::uint32_t k) { return V3{positions[k * 4], positions[k * 4 + 1], positions[k * 4 + 2]}; };
        m.triangles.push_back({f(a), f(b), f(c)});
    };
    for (std::uint32_t i = 0; i < kStacks; ++i)
    {
        for (std::uint32_t j = 0; j < kSlices; ++j)
        {
            const std::uint32_t a = i * (kSlices + 1) + j;
            const std::uint32_t b = a + kSlices + 1;
            if (i != 0)
                add(a, b, a + 1);
            if (i != kStacks - 1)
                add(a + 1, b, b + 1);
        }
    }
    return m;
}

// Triangle non indexé et NON opaque (le shader confirme chaque candidat).
Mesh finMesh(std::vector<float> &positions)
{
    positions = {-0.5f, 0.6f, 0.2f, 0.5f, 0.6f, 0.2f, 0.0f, 1.2f, 0.2f};
    Mesh m;
    m.triangles.push_back({V3{positions[0], positions[1], positions[2]}, V3{positions[3], positions[4], positions[5]},
                           V3{positions[6], positions[7], positions[8]}});
    m.opaque = false;
    return m;
}

using Transform = std::array<float, 12>;

Transform makeTransform(double scale, double angleY, double angleZ, V3 t)
{
    // R = Rz * Ry, puis échelle uniforme ; matrice 3 × 4 rangée par lignes.
    const double cy = std::cos(angleY), sy = std::sin(angleY), cz = std::cos(angleZ), sz = std::sin(angleZ);
    const double r[3][3] = {{cz * cy, -sz, cz * sy}, {sz * cy, cz, sz * sy}, {-sy, 0, cy}};
    Transform m{};
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
            m[static_cast<std::size_t>(i * 4 + j)] = static_cast<float>(r[i][j] * scale);
    }
    m[3] = static_cast<float>(t.x);
    m[7] = static_cast<float>(t.y);
    m[11] = static_cast<float>(t.z);
    return m;
}

V3 apply(const Transform &m, V3 p)
{
    return {m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
            m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]};
}

struct CpuInstance
{
    Transform transform;
    std::uint32_t id = 0;
    std::uint8_t mask = 0xFF;
    const std::vector<Mesh> *blas = nullptr;
};

struct Ray
{
    float origin[4]; // w : tmin
    float dir[4];    // w : tmax
};

struct GpuHit // std430, 32 octets
{
    float t;
    std::uint32_t instanceId;
    std::uint32_t primitive;
    std::uint32_t geometry;
    float bary[2];
    std::uint32_t hit;
    std::uint32_t pad;
};
static_assert(sizeof(GpuHit) == 32);

struct CpuHit
{
    bool hit = false;
    double t = 0;
    std::uint32_t id = 0, geometry = 0, primitive = 0;
    double u = 0, v = 0;
    bool robust = true; // loin d'une arête et sans second hit à la même distance : comparaison stricte
};

constexpr double kEdgeMargin = 2e-3;

// Möller-Trumbore en double : t, u (poids de v1), v (poids de v2) ; même convention que les barycentriques de Vulkan.
bool intersect(V3 o, V3 d, const std::array<V3, 3> &tri, double &t, double &u, double &v)
{
    const V3 e1 = tri[1] - tri[0], e2 = tri[2] - tri[0];
    const V3 p = cross(d, e2);
    const double det = dot(e1, p);
    if (std::abs(det) < 1e-12)
        return false;
    const V3 s = o - tri[0];
    u = dot(s, p) / det;
    const V3 q = cross(s, e1);
    v = dot(d, q) / det;
    t = dot(e2, q) / det;
    return true;
}

CpuHit traceCpu(const Ray &ray, const std::vector<CpuInstance> &instances, std::uint8_t cullMask)
{
    const V3 o{ray.origin[0], ray.origin[1], ray.origin[2]};
    const V3 d{ray.dir[0], ray.dir[1], ray.dir[2]};
    CpuHit best;
    double second = std::numeric_limits<double>::infinity();
    bool nearEdge = false;
    for (const CpuInstance &inst : instances)
    {
        if ((inst.mask & cullMask) == 0)
            continue;
        for (std::uint32_t g = 0; g < inst.blas->size(); ++g)
        {
            const Mesh &mesh = (*inst.blas)[g];
            for (std::uint32_t p = 0; p < mesh.triangles.size(); ++p)
            {
                const std::array<V3, 3> world{apply(inst.transform, mesh.triangles[p][0]), apply(inst.transform, mesh.triangles[p][1]),
                                              apply(inst.transform, mesh.triangles[p][2])};
                double t = 0, u = 0, v = 0;
                if (!intersect(o, d, world, t, u, v) || t < ray.origin[3] || t > ray.dir[3])
                    continue;
                const double margin = std::min({u, v, 1.0 - u - v});
                if (std::abs(margin) < kEdgeMargin)
                    nearEdge = true; // sur une arête, à l'intérieur ou juste dehors : le GPU peut trancher autrement
                if (margin < 0.0)
                    continue;
                if (!best.hit || t < best.t)
                {
                    second = best.hit ? best.t : second;
                    best = {true, t, inst.id, g, p, u, v, true};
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

std::vector<Ray> makeRays()
{
    std::vector<Ray> rays;
    constexpr int kGrid = 40;
    for (int j = 0; j < kGrid; ++j)
    {
        for (int i = 0; i < kGrid; ++i)
        {
            // Orthographique vers -z, décalage irrationnel pour éviter les arêtes alignées sur la grille.
            const float x = -4.0f + 8.0f * (static_cast<float>(i) + 0.37f) / kGrid;
            const float y = -4.0f + 8.0f * (static_cast<float>(j) + 0.61f) / kGrid;
            rays.push_back({{x, y, 10.0f, 0.001f}, {0.0f, 0.0f, -1.0f, 100.0f}});
            // Perspective depuis un point au-dessus, directions normalisées.
            const V3 dir = normalize(V3{x, y, -1.0} - V3{0.3, 0.2, 8.0});
            rays.push_back(
                {{0.3f, 0.2f, 8.0f, 0.001f}, {static_cast<float>(dir.x), static_cast<float>(dir.y), static_cast<float>(dir.z), 100.0f}});
        }
    }
    return rays;
}

constexpr const char *kTraceCompute = R"(#version 460
#extension GL_EXT_ray_query : require
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) uniform accelerationStructureEXT scene;
struct Ray { vec4 origin; vec4 dir; };
struct Hit { float t; uint instanceId; uint primitive; uint geometry; vec2 bary; uint hit; uint pad; };
layout(std430, set = 0, binding = 1) readonly buffer Rays { Ray rays[]; };
layout(std430, set = 0, binding = 2) writeonly buffer Hits { Hit hits[]; };
layout(push_constant) uniform Push { uint count; uint cullMask; } pc;
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.count)
        return;
    Ray r = rays[i];
    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, pc.cullMask, r.origin.xyz, r.origin.w, r.dir.xyz, r.dir.w);
    while (rayQueryProceedEXT(q))
    {
        // Géométrie non opaque : chaque candidat triangle est accepté (pas de test alpha ici).
        if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionTriangleEXT)
            rayQueryConfirmIntersectionEXT(q);
    }
    Hit h;
    h.pad = 0u;
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionTriangleEXT)
    {
        h.hit = 1u;
        h.t = rayQueryGetIntersectionTEXT(q, true);
        h.instanceId = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true));
        h.primitive = uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, true));
        h.geometry = uint(rayQueryGetIntersectionGeometryIndexEXT(q, true));
        h.bary = rayQueryGetIntersectionBarycentricsEXT(q, true);
    }
    else
    {
        h.hit = 0u;
        h.t = -1.0;
        h.instanceId = 0u;
        h.primitive = 0u;
        h.geometry = 0u;
        h.bary = vec2(0.0);
    }
    hits[i] = h;
})";

constexpr const char *kShadowFs = R"(#version 460
#extension GL_EXT_ray_query : require
layout(set = 0, binding = 0) uniform accelerationStructureEXT scene;
layout(push_constant) uniform Push { vec2 size; } pc;
layout(location = 0) out vec4 color;
void main()
{
    // Point du sol y = -1 sous le pixel, rayon d'ombre vers le haut (lumière directionnelle).
    vec2 uv = gl_FragCoord.xy / pc.size;
    vec3 p = vec3(-4.0 + 8.0 * uv.x, -1.0, -4.0 + 8.0 * uv.y);
    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0xFF, p, 0.001, vec3(0.0, 1.0, 0.0), 100.0);
    while (rayQueryProceedEXT(q)) {}
    bool shadow = rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT;
    color = shadow ? vec4(1.0, 0.0, 0.0, 1.0) : vec4(1.0, 1.0, 1.0, 1.0);
})";

// Périphérique Vulkan avec ray queries ; nul (avec un message) si Vulkan manque ou si le pilote n'a pas les extensions.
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
    if (!(*created)->capabilities().rayQuery)
    {
        // CI (Mesa trop ancien) : pas d'échec, même avec ENGINE_TEST_REQUIRE_GPU ; la capacité est lue, jamais supposée.
        WARN_MESSAGE(false, "Skipped (no hardware ray query on ", (*created)->capabilities().deviceName,
                     "): Capabilities::rayQuery is false");
        skipped = true;
        return nullptr;
    }
    // G1095 : lavapipe (Mesa < 26.3) trie les codes de Morton de toute construction avec radix_sort_vk, réglé en dur pour des
    // sous-groupes de 8 ; llvmpipe en vecteurs de 128 bits (aarch64 NEON, x64 sans AVX, LP_NATIVE_VECTOR_WIDTH=128) n'a que des
    // sous-groupes de 4 : la première construction de BLAS plante (SIGSEGV dans le code JIT). Défaut du pilote, pas du RHI.
    const std::string &name = (*created)->capabilities().deviceName;
    if (name.starts_with("llvmpipe") && name.find(", 128 bits)") != std::string::npos)
    {
        WARN_MESSAGE(false, "Skipped (G1095, lavapipe bug: acceleration structure builds crash with 4-wide subgroups) on ", name);
        skipped = true;
        return nullptr;
    }
    return std::move(*created);
}

#define RAY_QUERY_DEVICE(var)                                                                                                              \
    bool var##Skipped = false;                                                                                                             \
    std::unique_ptr<Device> var##Owned = makeRayQueryDevice(var##Skipped);                                                                 \
    if (var##Skipped)                                                                                                                      \
        return;                                                                                                                            \
    SKIP_TEST_IF_NULL(var##Owned.get(), "Vulkan 1.3 device");                                                                              \
    Gpu var(std::move(var##Owned))

template <typename T> BufferHandle inputBuffer(Gpu &gpu, const std::vector<T> &data, const char *name)
{
    return gpu.buffer(BufferUsage::kAccelerationStructureInput, bytesOf(data), 0, name);
}

AccelerationStructureHandle createAs(Device &device, const AccelerationStructureDesc &desc)
{
    auto r = device.createAccelerationStructure(desc);
    INFO("createAccelerationStructure ", desc.debugName, ": ", r ? "" : r.error().message);
    REQUIRE(r.has_value());
    return *r;
}

// Scène de test : BLAS A (cube indexé 16 bits + triangle non indexé non opaque), BLAS B (sphère, indices 32 bits, stride 16).
struct Scene
{
    std::vector<Mesh> blasA, blasB;
    AccelerationStructureHandle a, b;
    std::vector<BufferHandle> buffers;
};

Scene makeScene(Gpu &gpu)
{
    Scene s;
    std::vector<float> cubePos, finPos, spherePos;
    std::vector<std::uint16_t> cubeIdx;
    std::vector<std::uint32_t> sphereIdx;
    s.blasA = {cubeMesh(cubePos, cubeIdx), finMesh(finPos)};
    s.blasB = {sphereMesh(spherePos, sphereIdx)};
    const BufferHandle cubeV = inputBuffer(gpu, cubePos, "cube.vertices");
    const BufferHandle cubeI = inputBuffer(gpu, cubeIdx, "cube.indices");
    const BufferHandle finV = inputBuffer(gpu, finPos, "fin.vertices");
    const BufferHandle sphV = inputBuffer(gpu, spherePos, "sphere.vertices");
    const BufferHandle sphI = inputBuffer(gpu, sphereIdx, "sphere.indices");
    s.buffers = {cubeV, cubeI, finV, sphV, sphI};

    AccelerationStructureDesc a;
    a.debugName = "blas.cube+fin";
    a.geometries.push_back(
        {.vertexBuffer = cubeV, .vertexCount = 8, .indexBuffer = cubeI, .indexType = IndexType::kUint16, .indexCount = 36});
    a.geometries.push_back({.vertexBuffer = finV, .vertexCount = 3, .opaque = false});
    s.a = createAs(*gpu, a);
    AccelerationStructureDesc b;
    b.debugName = "blas.sphere";
    b.geometries.push_back({.vertexBuffer = sphV,
                            .vertexStride = 16,
                            .vertexCount = static_cast<std::uint32_t>(spherePos.size() / 4),
                            .indexBuffer = sphI,
                            .indexType = IndexType::kUint32,
                            .indexCount = static_cast<std::uint32_t>(sphereIdx.size())});
    s.b = createAs(*gpu, b);
    return s;
}

std::vector<CpuInstance> sceneInstances(const Scene &s, const Transform &first)
{
    return {
        {first, 10, 0xFF, &s.blasA},
        {makeTransform(1.0, 0.0, 0.0, {2.0, 0.0, 0.0}), 20, 0xFF, &s.blasB},
        {makeTransform(0.8, 0.35, 0.52, {0.0, 2.0, -1.0}), 30, 0xFF, &s.blasA},
        {makeTransform(1.5, 0.0, 0.0, {0.2, -2.0, 1.0}), kMaxAccelerationStructureInstanceId, 0xFF, &s.blasB},
        {makeTransform(3.0, 0.0, 0.0, {0.0, 0.0, 4.0}), 50, 0x02, &s.blasA}, // masquée pour cullMask = 0x01
    };
}

std::vector<AccelerationStructureInstance> toRhi(const Scene &s, const std::vector<CpuInstance> &cpu)
{
    std::vector<AccelerationStructureInstance> out;
    for (const CpuInstance &c : cpu)
        out.push_back({.transform = c.transform, .instanceId = c.id, .mask = c.mask, .blas = c.blas == &s.blasA ? s.a : s.b});
    return out;
}

// Trace `rays` dans `tlas` en compute et renvoie les hits du GPU.
struct Tracer
{
    ShaderHandle shader;
    PipelineHandle pipeline;
    BufferHandle rays, hits;
    BindGroupHandle group;
    std::uint32_t count = 0;

    Tracer(Gpu &gpu, AccelerationStructureHandle tlas, const std::vector<Ray> &list) : count(static_cast<std::uint32_t>(list.size()))
    {
        shader = gpu.shader(ShaderStage::kCompute, kTraceCompute, "trace.comp");
        auto p = gpu->createComputePipeline({.compute = shader, .debugName = "trace"});
        INFO("error: ", p ? "" : p.error().message);
        REQUIRE(p.has_value());
        pipeline = *p;
        rays = gpu.buffer(BufferUsage::kStorage, bytesOf(list), 0, "rays");
        hits = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, list.size() * sizeof(GpuHit), "hits");
        BindGroupDesc g;
        g.entries = {{.binding = 0, .type = BindingType::kAccelerationStructure, .accelerationStructure = tlas},
                     {.binding = 1, .type = BindingType::kStorageBuffer, .buffer = rays},
                     {.binding = 2, .type = BindingType::kStorageBuffer, .buffer = hits}};
        g.debugName = "trace";
        auto made = gpu->createBindGroup(g);
        INFO("error: ", made ? "" : made.error().message);
        REQUIRE(made.has_value());
        group = *made;
    }

    void record(CommandEncoder &e) const
    {
        const std::uint32_t push[2] = {count, 0x01};
        e.bindComputePipeline(pipeline);
        e.setBindGroup(0, group);
        e.setPushConstants(std::as_bytes(std::span(push)));
        e.dispatch((count + 63) / 64, 1, 1);
    }

    std::vector<GpuHit> read(Gpu &gpu) const
    {
        auto bytes = gpu->readBuffer(hits, 0, count * sizeof(GpuHit));
        REQUIRE(bytes.has_value());
        std::vector<GpuHit> out(count);
        std::memcpy(out.data(), bytes->data(), bytes->size());
        return out;
    }
};

// Compare les hits du GPU à la référence CPU ; renvoie le nombre de rayons comparés strictement.
std::size_t compareHits(const std::vector<Ray> &rays, const std::vector<GpuHit> &gpu, const std::vector<CpuInstance> &instances,
                        std::size_t &hitCount)
{
    std::size_t compared = 0;
    hitCount = 0;
    for (std::size_t i = 0; i < rays.size(); ++i)
    {
        const CpuHit ref = traceCpu(rays[i], instances, 0x01);
        if (!ref.robust)
            continue;
        ++compared;
        const GpuHit &h = gpu[i];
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
    }
    return compared;
}

} // namespace

TEST_SUITE("rhi/vulkan/raytracing")
{
    TEST_CASE("EXT-03: ray queries in compute match a brute-force CPU reference (BLAS, TLAS, instances, mask, kUpdate)")
    {
        RAY_QUERY_DEVICE(gpu);
        const Capabilities &caps = gpu->capabilities();
        CHECK(caps.accelerationStructure);
        CHECK(caps.maxAccelerationStructureInstances >= 5);
        CHECK(caps.maxAccelerationStructurePrimitives >= 1000);
        CHECK_FALSE(caps.bufferDeviceAddress); // activé en interne, pas exposé
        MESSAGE("ray queries on ", caps.deviceName);

        Scene scene = makeScene(gpu);
        AccelerationStructureDesc tlasDesc;
        tlasDesc.type = AccelerationStructureType::kTopLevel;
        tlasDesc.flags = AccelerationStructureFlags::kPreferFastTrace | AccelerationStructureFlags::kAllowUpdate;
        tlasDesc.maxInstances = 8;
        tlasDesc.debugName = "tlas";
        const AccelerationStructureHandle tlas = createAs(*gpu, tlasDesc);
        CHECK(gpu->stats().accelerationStructures == 3);

        std::vector<CpuInstance> instances = sceneInstances(scene, makeTransform(1.0, 0.0, 0.0, {-2.0, 0.3, 0.0}));
        auto rhiInstances = toRhi(scene, instances);
        REQUIRE(gpu->setTopLevelInstances(tlas, rhiInstances).has_value());

        const std::vector<Ray> rays = makeRays();
        Tracer tracer(gpu, tlas, rays);
        gpu.run(
            [&](CommandEncoder &e)
            {
                e.buildAccelerationStructure(scene.a);
                e.buildAccelerationStructure(scene.b);
                e.buildAccelerationStructure(tlas);
                tracer.record(e);
            });
        std::size_t hits = 0;
        std::size_t compared = compareHits(rays, tracer.read(gpu), instances, hits);
        MESSAGE("build: ", compared, " of ", rays.size(), " rays compared, ", hits, " hits");
        CHECK(compared >= rays.size() * 9 / 10);
        CHECK(hits >= 200);

        // TLAS mise à jour en place après un déplacement (même nombre d'instances).
        instances[0].transform = makeTransform(1.2, 0.4, 0.1, {-1.5, -0.5, 0.5});
        instances[2].transform = makeTransform(0.8, -0.3, 0.9, {0.5, 2.2, -0.5});
        rhiInstances = toRhi(scene, instances);
        REQUIRE(gpu->setTopLevelInstances(tlas, rhiInstances).has_value());
        gpu.run(
            [&](CommandEncoder &e)
            {
                e.buildAccelerationStructure(tlas, AccelerationStructureBuildMode::kUpdate);
                tracer.record(e);
            });
        compared = compareHits(rays, tracer.read(gpu), instances, hits);
        MESSAGE("update: ", compared, " of ", rays.size(), " rays compared, ", hits, " hits");
        CHECK(compared >= rays.size() * 9 / 10);
        CHECK(hits >= 200);

        // BLAS mise à jour refusée sans kAllowUpdate ; TLAS : kUpdate avec un autre nombre d'instances refusé.
        {
            auto e = gpu->createCommandEncoder();
            e->buildAccelerationStructure(scene.a, AccelerationStructureBuildMode::kUpdate);
            auto r = gpu->submit(std::move(e));
            REQUIRE_FALSE(r.has_value());
            CHECK((r.error().code == ErrorCode::kInvalidArgument));
        }
        rhiInstances.pop_back();
        REQUIRE(gpu->setTopLevelInstances(tlas, rhiInstances).has_value());
        {
            auto e = gpu->createCommandEncoder();
            e->buildAccelerationStructure(tlas, AccelerationStructureBuildMode::kUpdate);
            auto r = gpu->submit(std::move(e));
            REQUIRE_FALSE(r.has_value());
            CHECK((r.error().code == ErrorCode::kInvalidArgument));
        }
        gpu->waitIdle();
        gpu.expectNoValidationErrors();
    }

    TEST_CASE("EXT-03: a shadow ray query in a fragment shader")
    {
        RAY_QUERY_DEVICE(gpu);
        std::vector<float> cubePos;
        std::vector<std::uint16_t> cubeIdx;
        cubeMesh(cubePos, cubeIdx);
        const BufferHandle v = inputBuffer(gpu, cubePos, "cube.vertices");
        const BufferHandle i = inputBuffer(gpu, cubeIdx, "cube.indices");
        AccelerationStructureDesc blasDesc;
        blasDesc.debugName = "cube";
        blasDesc.flags = AccelerationStructureFlags::kPreferFastBuild;
        blasDesc.geometries.push_back(
            {.vertexBuffer = v, .vertexCount = 8, .indexBuffer = i, .indexType = IndexType::kUint16, .indexCount = 36});
        const AccelerationStructureHandle blas = createAs(*gpu, blasDesc);
        const AccelerationStructureHandle tlas =
            createAs(*gpu, {.type = AccelerationStructureType::kTopLevel, .maxInstances = 1, .debugName = "shadow.tlas"});
        // Cube de côté 2 centré en (1.5, 2, 0) : ombre sur le sol pour x dans [0.5, 2.5], z dans [-1, 1] (symétrique en z).
        const AccelerationStructureInstance instance{
            .transform = makeTransform(2.0, 0.0, 0.0, {1.5, 2.0, 0.0}), .instanceId = 1, .blas = blas};
        REQUIRE(gpu->setTopLevelInstances(tlas, std::span(&instance, 1)).has_value());

        constexpr std::uint32_t kSize = 32;
        const TextureHandle target = gpu.target(Format::kRGBA8Unorm, {kSize, kSize}, "shadow.target");
        const ShaderHandle vs = gpu.shader(ShaderStage::kVertex, kFullscreenVsGlsl450, "fullscreen.vert");
        const ShaderHandle fs = gpu.shader(ShaderStage::kFragment, kShadowFs, "shadow.frag");
        const PipelineHandle pipeline = gpu.pipeline(vs, fs, {ColorTargetState{}}, Format::kUndefined, false, "shadow");
        auto group =
            gpu->createBindGroup({.entries = {{.binding = 0, .type = BindingType::kAccelerationStructure, .accelerationStructure = tlas}},
                                  .debugName = "shadow"});
        REQUIRE(group.has_value());
        const float size[2] = {static_cast<float>(kSize), static_cast<float>(kSize)};
        gpu.run(
            [&](CommandEncoder &e)
            {
                e.buildAccelerationStructure(blas);
                e.buildAccelerationStructure(tlas);
                e.beginRenderPass(passOn(target));
                e.setPipeline(pipeline);
                e.setBindGroup(0, *group);
                e.setPushConstants(std::as_bytes(std::span(size)));
                e.draw(3);
                e.endRenderPass();
            });
        auto pixels = gpu->readTexture(target);
        REQUIRE(pixels.has_value());
        int shadowed = 0, lit = 0;
        for (std::uint32_t y = 0; y < kSize; ++y)
        {
            for (std::uint32_t x = 0; x < kSize; ++x)
            {
                const double wx = -4.0 + 8.0 * (x + 0.5) / kSize;
                const double wz = -4.0 + 8.0 * (y + 0.5) / kSize;
                const double edge = std::min({std::abs(wx - 0.5), std::abs(wx - 2.5), std::abs(std::abs(wz) - 1.0)});
                if (edge < 0.15)
                    continue;
                const bool expected = wx > 0.5 && wx < 2.5 && std::abs(wz) < 1.0;
                const std::byte green = (*pixels)[(y * kSize + x) * 4 + 1];
                INFO("pixel ", x, ", ", y);
                CHECK((green == std::byte{0}) == expected);
                (expected ? shadowed : lit) += 1;
            }
        }
        CHECK(shadowed >= 20);
        CHECK(lit >= 500);
        gpu->waitIdle();
        gpu.expectNoValidationErrors();
    }

    TEST_CASE("EXT-03: Vulkan checks: refusals, deferred destruction, stale BLAS")
    {
        RAY_QUERY_DEVICE(gpu);
        Scene scene = makeScene(gpu);
        const AccelerationStructureHandle tlas =
            createAs(*gpu, {.type = AccelerationStructureType::kTopLevel, .maxInstances = 2, .debugName = "small.tlas"});

        // Trop d'instances, identifiant sur plus de 24 bits, BLAS périmée, TLAS comme BLAS.
        std::vector<AccelerationStructureInstance> three(3, AccelerationStructureInstance{.blas = scene.a});
        CHECK((gpu->setTopLevelInstances(tlas, three).error().code == ErrorCode::kOutOfRange));
        AccelerationStructureInstance bad{.instanceId = 1u << 24, .blas = scene.a};
        CHECK((gpu->setTopLevelInstances(tlas, std::span(&bad, 1)).error().code == ErrorCode::kOutOfRange));
        bad = {.blas = tlas};
        CHECK((gpu->setTopLevelInstances(tlas, std::span(&bad, 1)).error().code == ErrorCode::kInvalidArgument));
        CHECK((gpu->setTopLevelInstances(scene.a, three).error().code == ErrorCode::kInvalidArgument)); // pas une TLAS

        // Limite d'instances du périphérique ; tampon sans l'usage d'entrée.
        AccelerationStructureDesc huge{.type = AccelerationStructureType::kTopLevel,
                                       .maxInstances = gpu->capabilities().maxAccelerationStructureInstances};
        if (huge.maxInstances < 0xFFFFFFFFu)
        {
            huge.maxInstances += 1;
            CHECK((gpu->createAccelerationStructure(huge).error().code == ErrorCode::kOutOfRange));
        }
        const std::vector<float> tri{0, 0, 0, 1, 0, 0, 0, 1, 0};
        const BufferHandle plain = gpu.buffer(BufferUsage::kStorage, bytesOf(tri), 0, "plain");
        const AccelerationStructureHandle wrongInput =
            createAs(*gpu, {.geometries = {{.vertexBuffer = plain, .vertexCount = 3}}, .debugName = "wrong-input"});
        {
            auto e = gpu->createCommandEncoder();
            e->buildAccelerationStructure(wrongInput);
            CHECK((gpu->submit(std::move(e)).error().code == ErrorCode::kInvalidArgument));
        }

        // Une BLAS n'est pas liable ; une TLAS jamais construite est refusée à la liaison.
        auto blasGroup = gpu->createBindGroup(
            {.entries = {{.binding = 0, .type = BindingType::kAccelerationStructure, .accelerationStructure = scene.a}}});
        CHECK((blasGroup.error().code == ErrorCode::kInvalidArgument));
        AccelerationStructureInstance one{.blas = scene.a};
        REQUIRE(gpu->setTopLevelInstances(tlas, std::span(&one, 1)).has_value());
        const std::vector<Ray> rays(64, Ray{{0, 0, 10, 0.001f}, {0, 0, -1, 100}});
        Tracer tracer(gpu, tlas, rays);
        {
            auto e = gpu->createCommandEncoder();
            tracer.record(*e);
            CHECK((gpu->submit(std::move(e)).error().code == ErrorCode::kInvalidArgument));
        }
        // TLAS construite avant sa BLAS : refusé.
        {
            auto e = gpu->createCommandEncoder();
            e->buildAccelerationStructure(tlas);
            CHECK((gpu->submit(std::move(e)).error().code == ErrorCode::kInvalidArgument));
        }
        gpu.run(
            [&](CommandEncoder &e)
            {
                e.buildAccelerationStructure(scene.a);
                e.buildAccelerationStructure(tlas);
                tracer.record(e);
            });
        const auto hits = tracer.read(gpu);
        CHECK(hits[0].hit == 1u);
        CHECK(std::abs(hits[0].t - 9.5f) < 1e-3f); // face z = 0.5 du cube

        // Destruction différée : le handle est périmé tout de suite ; une TLAS dont la BLAS est détruite n'est plus liée.
        const std::uint32_t before = gpu->stats().accelerationStructures;
        gpu->destroy(scene.a);
        CHECK(gpu->stats().accelerationStructures == before - 1);
        CHECK(gpu->stats().pendingDestruction >= 1);
        {
            auto e = gpu->createCommandEncoder();
            tracer.record(*e);
            CHECK((gpu->submit(std::move(e)).error().code == ErrorCode::kNotFound));
        }
        CHECK((gpu->setTopLevelInstances(tlas, std::span(&one, 1)).error().code == ErrorCode::kNotFound));
        gpu->destroy(scene.a); // déjà détruite : sans effet
        gpu->waitIdle();
        gpu.expectNoValidationErrors();
    }

    TEST_CASE("EXT-03: without enableRayQuery, Vulkan keeps ray queries off and refuses cleanly")
    {
        auto device = []() -> std::unique_ptr<Device>
        {
            REQUIRE_GPU_ALLOWED();
            if (!isBackendCompiled(Backend::kVulkan))
                return nullptr;
            auto created = createDevice({.backend = Backend::kVulkan});
            return created ? std::move(*created) : nullptr;
        }();
        SKIP_TEST_IF_NULL(device.get(), "Vulkan 1.3 device");
        Gpu gpu(std::move(device));
        const Capabilities &caps = gpu->capabilities();
        CHECK_FALSE(caps.rayQuery);
        CHECK_FALSE(caps.accelerationStructure);
        CHECK(caps.maxAccelerationStructureInstances == 0);
        CHECK((gpu->createAccelerationStructure({.type = AccelerationStructureType::kTopLevel, .maxInstances = 1}).error().code ==
               ErrorCode::kUnsupported));
        CHECK((gpu->createBuffer({.size = 64, .usage = BufferUsage::kAccelerationStructureInput}).error().code == ErrorCode::kUnsupported));
        CHECK((gpu->setTopLevelInstances(AccelerationStructureHandle{0, 1}, {}).error().code == ErrorCode::kUnsupported));
        auto shader = createShaderFromGlsl(*gpu, ShaderStage::kCompute, kTraceCompute, {.name = "trace.comp"});
        REQUIRE_FALSE(shader.has_value());
        CHECK((shader.error().code == ErrorCode::kUnsupported));
        auto e = gpu->createCommandEncoder();
        e->buildAccelerationStructure(AccelerationStructureHandle{0, 1});
        CHECK((gpu->submit(std::move(e)).error().code == ErrorCode::kUnsupported));
        gpu.expectNoValidationErrors();
    }
}

TEST_SUITE("rhi/opengl/raytracing")
{
    TEST_CASE("EXT-03: OpenGL has no ray queries and refuses cleanly")
    {
        if (!tests::isBackendAvailable(Backend::kOpenGL))
        {
            WARN_MESSAGE(false, "Skipped (no driver): OpenGL");
            return;
        }
        Gpu gpu(Backend::kOpenGL);
        SKIP_TEST_IF_NULL(gpu.device.get(), "OpenGL device");
        const Capabilities &caps = gpu->capabilities();
        CHECK_FALSE(caps.rayQuery);
        CHECK_FALSE(caps.accelerationStructure);
        CHECK((gpu->createAccelerationStructure({.type = AccelerationStructureType::kTopLevel, .maxInstances = 1}).error().code ==
               ErrorCode::kUnsupported));
        CHECK((gpu->createBuffer({.size = 64, .usage = BufferUsage::kAccelerationStructureInput}).error().code == ErrorCode::kUnsupported));
        CHECK((gpu->setTopLevelInstances(AccelerationStructureHandle{0, 1}, {}).error().code == ErrorCode::kUnsupported));
        gpu->destroy(AccelerationStructureHandle{0, 1}); // sans effet
        auto shader = createShaderFromGlsl(*gpu, ShaderStage::kCompute, kTraceCompute, {.name = "trace.comp"});
        REQUIRE_FALSE(shader.has_value());
        CHECK((shader.error().code == ErrorCode::kUnsupported));
        auto group = gpu->createBindGroup({.entries = {{.binding = 0, .type = BindingType::kAccelerationStructure}}});
        CHECK((group.error().code == ErrorCode::kUnsupported));
        auto e = gpu->createCommandEncoder();
        e->buildAccelerationStructure(AccelerationStructureHandle{0, 1});
        CHECK((gpu->submit(std::move(e)).error().code == ErrorCode::kUnsupported));
        gpu.expectNoValidationErrors();
    }
}
