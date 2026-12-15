// M10 bis L14 (REN-16, EXT-03) : traceur GPU des lightmaps (lightmap_gpu_tracer.hpp). Scène rangée en mots de 32 bits pour
// shaders/rhi/lightmap_trace.comp, scène de rayons d'EXT-03 (un maillage, une instance identité), lots de points envoyés et lus un
// par un. Les valeurs propres à chaque lumière sont calculées ici avec les fonctions du traceur CPU (lightmap_direct.cpp) : le
// shader ne refait que le calcul par point. Tests : tests/renderer/lightmap_gpu_tracer_tests.cpp.
#include "orosmo/renderer/lightmap_gpu_tracer.hpp"

#include "lightmap/lightmap_lights.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/forward_plus.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/shadow_feature.hpp"

#include <orosmo/core/log.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;
using namespace lightmap_detail;

namespace
{

constexpr std::uint32_t kGroupSize = 64;   // local_size_x de lightmap_trace.comp
constexpr std::uint32_t kHeaderWords = 16; // en-tête du tampon de la scène
constexpr std::uint32_t kPointBytes = 32;  // deux vec4 par point (entrée et sortie)
constexpr std::uint32_t kSceneBinding = kRayTracingBindingCount;
constexpr std::uint32_t kPointsBinding = kRayTracingBindingCount + 1;
constexpr std::uint32_t kOutputBinding = kRayTracingBindingCount + 2;
constexpr std::uint32_t kNoTexture = 0xFFFFFFFFu;
// Genres de lumière du shader (LM_LIGHT_*).
constexpr std::uint32_t kKindNone = 0;
constexpr std::uint32_t kKindPoint = 1;
constexpr std::uint32_t kKindSun = 2;
constexpr std::uint32_t kKindRect = 3;
constexpr std::uint32_t kKindDisk = 4;

// Push constants de lightmap_trace.comp (LmPush), 68 octets.
struct Push
{
    std::uint32_t pointBase = 0;
    std::uint32_t pointCount = 0;
    std::uint32_t needIndirect = 0;
    std::uint32_t bounces = 0;
    std::uint32_t directSamples = 0;
    std::uint32_t indirectSamples = 0;
    std::uint32_t environmentSamples = 0;
    std::uint32_t seedLo = 0;
    std::uint32_t seedHi = 0;
    float backfaceTolerance = 0.0f;
    std::uint32_t directGrid = 1;
    float directGridInv = 1.0f;
    std::uint32_t indirectGrid = 1;
    float indirectGridInv = 1.0f;
    std::uint32_t environmentGrid = 1;
    float environmentGridInv = 1.0f;
    std::uint32_t maxSteps = 0; // borne de la boucle par point (lightmapGpuStepBound + marge)
};
static_assert(sizeof(Push) == 68, "LmPush : 68 octets");

struct Words
{
    std::vector<std::uint32_t> w;

    void u(std::uint32_t value) { w.push_back(value); }
    void f(float value) { w.push_back(std::bit_cast<std::uint32_t>(value)); }
    void v3(const glm::vec3 &v)
    {
        f(v.x);
        f(v.y);
        f(v.z);
    }
    std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(w.size()); }
};

// m = ⌊√count⌋ de stratifiedSample (lightmap_sampling.hpp), même boucle.
std::uint32_t gridOf(std::uint32_t count) noexcept
{
    std::uint32_t m = 1;
    while ((m + 1u) * (m + 1u) <= count)
    {
        ++m;
    }
    return m;
}

// Fiche d'une lumière (disposition : lmSetupLight et lmSampleLight de lightmap_trace.comp), mêmes valeurs que pointOrSpot,
// directional et areaLight de lightmap_direct.cpp.
void packLight(Words &out, const LightmapLight &source)
{
    const Light &light = source.light;
    switch (light.type)
    {
        case LightType::kPoint:
        case LightType::kSpot:
        {
            out.u(kKindPoint);
            out.v3(light.position);
            out.v3(light.color);
            out.f(light.strength);
            out.f(light.a);
            out.f(light.b);
            out.f(lightRange(light));
            out.u(light.type == LightType::kSpot ? 1u : 0u);
            const float length = glm::length(light.direction);
            const bool axis = length > 0.0f;
            out.v3(axis ? light.direction / length : glm::vec3(0.0f));
            out.u(axis ? 1u : 0u);
            out.f(light.innerCone);
            out.f(light.outerCone);
            out.f(light.innerCone - light.outerCone);
            out.f(source.sourceRadius < 0.0f ? kDefaultSourceRadius : source.sourceRadius);
            return;
        }
        case LightType::kDirectional:
        {
            const glm::vec3 propagation = lightDirection(light);
            const float length = glm::length(propagation);
            const bool valid = length > 0.0f;
            const glm::vec3 toSun = valid ? negated(propagation) / length : glm::vec3(0.0f);
            const float diameter = source.sourceAngle < 0.0f ? kDefaultSourceAngleDegrees : std::min(source.sourceAngle, 90.0f);
            const float halfAngle = 0.5f * diameter * kDegreesToRadians;
            glm::vec3 t(0.0f);
            glm::vec3 b(0.0f);
            if (valid)
            {
                orthonormalBasis(toSun, t, b);
            }
            out.u(kKindSun);
            out.v3(toSun);
            out.v3(light.color);
            out.f(light.strength);
            out.u(halfAngle > 0.0f ? 1u : 0u);
            out.f(1.0f - cosSmall(halfAngle));
            out.v3(t);
            out.v3(b);
            out.u(valid ? 1u : 0u);
            return;
        }
        case LightType::kRect:
        case LightType::kDisk:
        {
            const bool disk = light.type == LightType::kDisk;
            const glm::vec3 bitangent = glm::cross(light.direction, light.axis);
            out.u(disk ? kKindDisk : kKindRect);
            out.v3(light.position);
            out.v3(light.direction);
            out.v3(light.axis);
            out.v3(bitangent);
            out.v3(light.color);
            out.f(light.strength);
            out.u(light.twoSided ? 1u : 0u);
            out.f(light.halfWidth);
            out.f(light.halfHeight);
            out.f(areaLightRange(light));
            out.f(areaLightBoundingRadius(light));
            out.v3(light.axis * light.halfWidth);
            out.v3(bitangent * light.halfHeight);
            if (disk)
            {
                const float radius = light.halfWidth * kDiskPolygonScale;
                for (const glm::vec2 &c : kUnitPolygon)
                {
                    out.v3(light.position + (light.axis * c.x + bitangent * c.y) * radius);
                }
            }
            return;
        }
        case LightType::kAmbient: // dans le ciel
        case LightType::kNone:
            break;
    }
    out.u(kKindNone);
}

// Scène du shader : en-tête, ciel, lumières, matériaux (+ le matériau par défaut), textures, triangles, texels. kOutOfRange au-delà
// de 2³² mots.
core::Result<std::vector<std::uint32_t>> packScene(const LightmapScene &scene)
{
    Words out;
    out.w.assign(kHeaderWords, 0u);
    const auto lights = static_cast<std::uint32_t>(scene.lights.size());
    const auto materials = static_cast<std::uint32_t>(scene.materials.size());
    const auto textures = static_cast<std::uint32_t>(scene.textures.size());
    const auto triangles = static_cast<std::uint32_t>(scene.triangles.size());
    if (scene.lights.size() > 0xFFFFu || scene.materials.size() >= 0x0FFFFFFFu || scene.textures.size() >= 0x0FFFFFFFu ||
        scene.triangles.size() >= 0x0FFFFFFFu)
    {
        return makeError(ErrorCode::kOutOfRange, "GpuLightmapTracer: scene too large for the GPU tracer");
    }
    // Ciel : ambiante (ciel + lumières ambiantes, skyModel), environnement présent, 9 coefficients.
    out.w[8] = out.size();
    const SkyModel sky = skyModel(scene);
    out.v3(sky.ambient);
    out.u(sky.environment ? 1u : 0u);
    for (const glm::vec3 &c : scene.sky.environment)
    {
        out.v3(c);
    }
    // Lumières : table des fiches, puis les fiches.
    out.w[0] = lights;
    out.w[1] = out.size();
    const std::uint32_t table = out.size();
    out.w.resize(out.w.size() + lights, 0u);
    for (std::uint32_t k = 0; k < lights; ++k)
    {
        out.w[table + k] = out.size();
        packLight(out, scene.lights[k]);
    }
    // Matériaux, puis le matériau par défaut (index hors du tableau).
    out.w[2] = materials + 1u;
    out.w[3] = out.size();
    const auto packMaterial = [&](const LightmapMaterial &m)
    {
        out.v3(m.baseColor);
        out.v3(m.emission);
        out.u(m.baseColorTexture < textures ? m.baseColorTexture : kNoTexture);
        out.u(m.doubleSided ? 1u : 0u);
    };
    for (const LightmapMaterial &m : scene.materials)
    {
        packMaterial(m);
    }
    packMaterial(LightmapMaterial{});
    // Textures : largeur, hauteur, premier mot des texels (texture incomplète : 0 × 0, donc blanche comme sur CPU).
    out.w[4] = textures;
    out.w[5] = out.size();
    const std::uint32_t textureTable = out.size();
    out.w.resize(out.w.size() + 3u * textures, 0u);
    // Triangles : sommets, matériau (résolu), UV de l'albédo.
    out.w[6] = triangles;
    out.w[7] = out.size();
    for (const LightmapTriangle &t : scene.triangles)
    {
        for (const glm::vec3 &p : t.positions)
        {
            out.v3(p);
        }
        out.u(t.material < materials ? t.material : materials);
        for (const glm::vec2 &uv : t.uvs)
        {
            out.f(uv.x);
            out.f(uv.y);
        }
    }
    for (std::uint32_t i = 0; i < textures; ++i)
    {
        const LightmapTexture &texture = scene.textures[i];
        const std::size_t texels = static_cast<std::size_t>(texture.width) * texture.height;
        if (texture.width == 0 || texture.height == 0 || texture.texels.size() < texels)
        {
            continue;
        }
        if (out.w.size() + 3u * texels >= std::numeric_limits<std::uint32_t>::max())
        {
            return makeError(ErrorCode::kOutOfRange, "GpuLightmapTracer: textures too large for the GPU tracer");
        }
        out.w[textureTable + 3u * i] = texture.width;
        out.w[textureTable + 3u * i + 1u] = texture.height;
        out.w[textureTable + 3u * i + 2u] = out.size();
        for (std::size_t k = 0; k < texels; ++k)
        {
            out.v3(texture.texels[k]);
        }
    }
    if (out.w.size() >= std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kOutOfRange, "GpuLightmapTracer: scene too large for the GPU tracer");
    }
    return std::move(out.w);
}

double millisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

template <typename T> std::span<const std::byte> bytesOf(std::span<const T> values) { return std::as_bytes(values); }

} // namespace

bool gpuLightmapperSupported(const rhi::Capabilities &caps) noexcept
{
    return caps.compute && caps.maxStorageBufferBindings >= kLightmapGpuBindings;
}

Lightmapper chooseLightmapper(Lightmapper wanted, const rhi::Capabilities *caps) noexcept
{
    if (wanted == Lightmapper::kCpu)
    {
        return Lightmapper::kCpu;
    }
    return caps != nullptr && gpuLightmapperSupported(*caps) ? Lightmapper::kGpu : Lightmapper::kCpu;
}

core::Result<std::unique_ptr<GpuLightmapTracer>> GpuLightmapTracer::create(RenderContext &context, const GpuLightmapTracerDesc &desc)
{
    const rhi::Capabilities &caps = context.device().capabilities();
    if (!gpuLightmapperSupported(caps))
    {
        return makeError(ErrorCode::kUnsupported, "GpuLightmapTracer: " + caps.deviceName + " has no compute or fewer than " +
                                                      std::to_string(kLightmapGpuBindings) + " storage buffer bindings");
    }
    return std::unique_ptr<GpuLightmapTracer>(new GpuLightmapTracer(context, desc));
}

GpuLightmapTracer::~GpuLightmapTracer() = default;

core::Result<std::shared_ptr<ShaderProgram>> GpuLightmapTracer::program(const RayTracingScene &rays)
{
    if (program_ && programMode_ == rays.mode())
    {
        return program_;
    }
    auto loaded = context_.library().loadCompute(context_.shaderDirectory() / "lightmap_trace.comp", rays.shaderDefines());
    if (!loaded)
    {
        return makeError(loaded.error().code, "GpuLightmapTracer: lightmap_trace.comp: " + loaded.error().message);
    }
    program_ = *loaded;
    programMode_ = rays.mode();
    return program_;
}

core::Result<> GpuLightmapTracer::bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points,
                                       const LightmapSettings &settings, const LightmapBakeTargets &targets)
{
    // Mêmes contrôles que CpuLightmapTracer::bake.
    const auto sized = [&](std::size_t size) { return size == 0 || size == points.size(); };
    if (targets.radiance.size() != points.size() || !sized(targets.validity.size()) || !sized(targets.indirect.size()) ||
        !sized(targets.indirectVariance.size()))
    {
        return makeError(ErrorCode::kInvalidArgument, "GpuLightmapTracer::bake: an output and the points differ in size");
    }
    if (points.size() > std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kInvalidArgument, "GpuLightmapTracer::bake: 2^32 points at most");
    }
    if (auto valid = settings.validate(); !valid)
    {
        return std::unexpected(valid.error());
    }
    for (const LightmapTriangle &t : scene.triangles)
    {
        for (const glm::vec3 &p : t.positions)
        {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            {
                return makeError(ErrorCode::kInvalidArgument, "GpuLightmapTracer::bake: a vertex is not finite");
            }
        }
    }
    if (points.empty())
    {
        return {};
    }
    const auto buildStart = std::chrono::steady_clock::now();
    rhi::Device &device = context_.device();

    // Scène de rayons : un maillage (triangles non indexés, primitive = index dans `scene.triangles`), une instance identité.
    // Sans triangle : un triangle dégénéré dans une instance de masque 0 (jamais touchée), pour que les tampons existent.
    auto rays = RayTracingScene::create(device, {.fallback = RayTracingFallback::kSoftware,
                                                 .allowHardware = desc_.allowHardware,
                                                 .instanceCapacity = 1,
                                                 .debugName = "lightmap.rays"});
    if (!rays)
    {
        return std::unexpected(rays.error());
    }
    if (!(*rays)->supported())
    {
        return makeError(ErrorCode::kUnsupported, "GpuLightmapTracer::bake: no ray tracing on this device");
    }
    std::vector<glm::vec3> positions;
    positions.reserve(std::max<std::size_t>(scene.triangles.size(), 1) * 3);
    for (const LightmapTriangle &t : scene.triangles)
    {
        positions.insert(positions.end(), t.positions.begin(), t.positions.end());
    }
    const bool empty = positions.empty();
    if (empty)
    {
        positions.assign(3, glm::vec3(0.0f));
    }
    const RayTracingGeometry geometry{.positions = positions};
    auto mesh = (*rays)->addMesh(std::span(&geometry, 1), "lightmap");
    if (!mesh)
    {
        return makeError(mesh.error().code, "GpuLightmapTracer::bake: " + mesh.error().message);
    }
    auto instance = (*rays)->addInstance(
        {.mesh = *mesh, .transform = glm::mat4(1.0f), .instanceId = 0, .mask = empty ? std::uint8_t{0} : std::uint8_t{0xFF}});
    if (!instance)
    {
        return std::unexpected(instance.error());
    }
    auto packed = packScene(scene);
    if (!packed)
    {
        return std::unexpected(packed.error());
    }
    auto loaded = program(**rays);
    if (!loaded)
    {
        return std::unexpected(loaded.error());
    }
    auto pipeline = context_.pipelines().compute(**loaded);
    if (!pipeline)
    {
        return makeError(pipeline.error().code, "GpuLightmapTracer: pipeline: " + pipeline.error().message);
    }

    // Lots : rayons estimés par point (direct, ciel, chemins avec la NEE de chaque impact) ; au moins un groupe par lot.
    const std::uint64_t lights = scene.lights.size();
    const bool needIndirect =
        settings.bounces > 0 || !targets.validity.empty() || !targets.indirect.empty() || !targets.indirectVariance.empty();
    const std::uint64_t raysPerPoint = std::max<std::uint64_t>(
        1, lights * settings.directSamples + settings.environmentSamples +
               (needIndirect ? std::uint64_t{settings.indirectSamples} * (settings.bounces + 1u) * (lights + 1u) : 0u));
    // Au moins un point par lot (les fils au-delà de `pointCount` sortent tout de suite) : `raysPerDispatch` reste une vraie borne
    // même quand un point demande beaucoup de rayons (revue de la PR #152).
    const std::uint64_t perDispatch = std::clamp<std::uint64_t>(desc_.raysPerDispatch / raysPerPoint, 1, std::uint64_t{1} << 20);
    const auto chunk = static_cast<std::uint32_t>(std::min<std::uint64_t>(perDispatch, points.size()));

    auto sceneBuffer = GpuBuffer::create(device,
                                         {.size = std::max<std::uint64_t>(packed->size() * 4u, 64),
                                          .usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst,
                                          .memory = rhi::MemoryKind::kGpuOnly,
                                          .debugName = "lightmap.scene"},
                                         bytesOf(std::span<const std::uint32_t>(*packed)));
    auto pointBuffer = GpuBuffer::create(device, {.size = std::uint64_t{chunk} * kPointBytes,
                                                  .usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst,
                                                  .memory = rhi::MemoryKind::kGpuOnly,
                                                  .debugName = "lightmap.points"});
    auto outputBuffer = GpuBuffer::create(device, {.size = std::uint64_t{chunk} * kPointBytes,
                                                   .usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopySrc,
                                                   .memory = rhi::MemoryKind::kGpuOnly,
                                                   .debugName = "lightmap.output"});
    for (const core::Result<GpuBuffer> *made : {&sceneBuffer, &pointBuffer, &outputBuffer})
    {
        if (!*made)
        {
            return makeError(made->error().code, "GpuLightmapTracer: buffer: " + made->error().message);
        }
    }
    ++stats_.bakes;
    stats_.mode = (*rays)->mode();
    stats_.sceneBytes = packed->size() * 4u;

    // Scène de rayons envoyée dans le premier encodeur, puis le groupe de liaison (valide après `commit`).
    auto first = device.createCommandEncoder();
    if (auto committed = (*rays)->commit(*first); !committed)
    {
        return makeError(committed.error().code, "GpuLightmapTracer: ray tracing scene: " + committed.error().message);
    }
    if (auto submitted = device.submit(std::move(first)); !submitted)
    {
        return makeError(submitted.error().code, "GpuLightmapTracer: " + submitted.error().message);
    }
    rhi::BindGroupDesc groupDesc;
    (*rays)->appendBindings(groupDesc.entries, 0);
    groupDesc.entries.push_back({.binding = kSceneBinding, .type = rhi::BindingType::kStorageBuffer, .buffer = sceneBuffer->handle()});
    groupDesc.entries.push_back({.binding = kPointsBinding, .type = rhi::BindingType::kStorageBuffer, .buffer = pointBuffer->handle()});
    groupDesc.entries.push_back({.binding = kOutputBinding, .type = rhi::BindingType::kStorageBuffer, .buffer = outputBuffer->handle()});
    groupDesc.debugName = "lightmap.trace";
    auto group = device.createBindGroup(groupDesc);
    if (!group)
    {
        return makeError(group.error().code, "GpuLightmapTracer: bind group: " + group.error().message);
    }
    struct GroupGuard
    {
        rhi::Device &device;
        rhi::BindGroupHandle handle;
        ~GroupGuard() { device.destroy(handle); }
    } guard{device, *group};
    stats_.buildMs += millisecondsSince(buildStart);

    Push push;
    push.needIndirect = needIndirect ? 1u : 0u;
    push.bounces = settings.bounces;
    push.directSamples = settings.directSamples;
    push.indirectSamples = settings.indirectSamples;
    push.environmentSamples = settings.environmentSamples;
    push.seedLo = static_cast<std::uint32_t>(settings.seed);
    push.seedHi = static_cast<std::uint32_t>(settings.seed >> 32u);
    push.backfaceTolerance = settings.backfaceTolerance;
    push.directGrid = gridOf(settings.directSamples);
    push.directGridInv = 1.0f / static_cast<float>(push.directGrid);
    push.indirectGrid = gridOf(settings.indirectSamples);
    push.indirectGridInv = 1.0f / static_cast<float>(push.indirectGrid);
    push.environmentGrid = gridOf(settings.environmentSamples);
    push.environmentGridInv = 1.0f / static_cast<float>(push.environmentGrid);
    push.maxSteps = desc_.maxSteps != 0 ? desc_.maxSteps
                                        : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                                              lightmapGpuStepBound(lights, settings, needIndirect) + kLightmapGpuStepMargin,
                                              std::numeric_limits<std::uint32_t>::max()));
    stats_.maxSteps = push.maxSteps;
    std::uint64_t limited = 0;

    const auto traceStart = std::chrono::steady_clock::now();
    std::vector<glm::vec4> staged(std::size_t{chunk} * 2u);
    for (std::size_t base = 0; base < points.size(); base += chunk)
    {
        const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(chunk, points.size() - base));
        for (std::uint32_t i = 0; i < count; ++i)
        {
            const LightmapSurfacePoint &p = points[base + i];
            staged[2u * i] = glm::vec4(p.position, 1.0f);
            staged[2u * i + 1u] = glm::vec4(p.normal, 0.0f);
        }
        if (auto updated = pointBuffer->update(0, bytesOf(std::span<const glm::vec4>(staged.data(), std::size_t{count} * 2u))); !updated)
        {
            return makeError(updated.error().code, "GpuLightmapTracer: points: " + updated.error().message);
        }
        push.pointBase = static_cast<std::uint32_t>(base);
        push.pointCount = count;
        auto encoder = device.createCommandEncoder();
        encoder->beginDebugGroup("lightmap.trace");
        encoder->bindComputePipeline(*pipeline);
        encoder->setBindGroup(0, *group);
        encoder->setPushConstants(std::as_bytes(std::span(&push, 1)));
        encoder->dispatch((count + kGroupSize - 1u) / kGroupSize, 1, 1);
        encoder->endDebugGroup();
        if (auto submitted = device.submit(std::move(encoder)); !submitted)
        {
            return makeError(submitted.error().code, "GpuLightmapTracer: " + submitted.error().message);
        }
        auto read = outputBuffer->read(0, std::uint64_t{count} * kPointBytes);
        if (!read)
        {
            return makeError(read.error().code, "GpuLightmapTracer: read back: " + read.error().message);
        }
        std::memcpy(staged.data(), read->data(), std::min<std::size_t>(read->size(), staged.size() * sizeof(glm::vec4)));
        for (std::uint32_t i = 0; i < count; ++i)
        {
            const std::size_t at = base + i;
            glm::vec4 radiance = staged[2u * i];
            glm::vec4 indirect = staged[2u * i + 1u];
            if (indirect.w < 0.0f)
            {
                // Point arrêté par la borne de la boucle (variance -1 : jamais négative sinon) : 0 et invalide.
                ++limited;
                radiance = glm::vec4(0.0f);
                indirect = glm::vec4(0.0f);
            }
            targets.radiance[at] = glm::vec3(radiance);
            if (!targets.validity.empty())
            {
                targets.validity[at] = radiance.w > 0.5f ? 1 : 0;
            }
            if (!targets.indirect.empty())
            {
                targets.indirect[at] = glm::vec3(indirect);
            }
            if (!targets.indirectVariance.empty())
            {
                targets.indirectVariance[at] = indirect.w;
            }
        }
        ++stats_.dispatches;
    }
    stats_.traceMs += millisecondsSince(traceStart);
    stats_.stepLimitPoints += limited;
    if (limited > 0)
    {
        LOG_WARNING("lightmaps: GPU lightmapper: ", limited, " point(s) reached the shader step bound (", push.maxSteps,
                    " steps) and were marked invalid");
    }
    return {};
}

std::uint64_t lightmapGpuStepBound(std::uint64_t lights, const LightmapSettings &settings, bool needIndirect) noexcept
{
    const std::uint64_t direct = lights * (std::uint64_t{settings.directSamples} + 2u) + 1u;
    const std::uint64_t sky = std::uint64_t{settings.environmentSamples} + 2u;
    const std::uint64_t bounces = settings.bounces;
    const std::uint64_t path = 1u + (bounces + 1u) + bounces * (3u * lights + 2u);
    return direct + sky + (needIndirect ? std::uint64_t{settings.indirectSamples} * path + 1u : 0u);
}

LightmapTracerChoice makeLightmapTracer(const LightmapSettings &settings, RenderContext *context, core::TaskSystem *tasks,
                                        const GpuLightmapTracerDesc &desc)
{
    LightmapTracerChoice out;
    if (settings.lightmapper != Lightmapper::kCpu)
    {
        const rhi::Capabilities *caps = context != nullptr ? &context->device().capabilities() : nullptr;
        if (chooseLightmapper(settings.lightmapper, caps) == Lightmapper::kGpu)
        {
            auto gpu = GpuLightmapTracer::create(*context, desc);
            if (gpu)
            {
                out.tracer = std::move(*gpu);
                out.used = Lightmapper::kGpu;
                return out;
            }
            out.reason = gpu.error().message;
        }
        else
        {
            out.reason = caps == nullptr ? "no graphics device"
                                         : caps->deviceName + " has no compute or fewer than " + std::to_string(kLightmapGpuBindings) +
                                               " storage buffer bindings";
        }
        if (settings.lightmapper == Lightmapper::kGpu)
        {
            LOG_WARNING("lightmaps: GPU lightmapper unavailable (", out.reason, "): baking on the CPU");
        }
        else
        {
            LOG_INFO("lightmaps: lightmapper auto: baking on the CPU (", out.reason, ")");
        }
    }
    out.tracer = std::make_unique<CpuLightmapTracer>(tasks);
    out.used = Lightmapper::kCpu;
    return out;
}

} // namespace orosmo::renderer
