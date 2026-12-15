// EXT-03 (M10 bis L7) : scène de rayons, voie matérielle (BLAS/TLAS du RHI) ou logicielle (BVH à deux niveaux dans des storage
// buffers). Voir ray_tracing_scene.hpp et shaders/include/orosmo/ray_query.glsl.
#include "orosmo/renderer/ray_tracing_scene.hpp"

#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/mesh.hpp"

#include <orosmo/core/log.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <optional>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

double millisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

template <typename T> std::span<const std::byte> asBytes(std::span<const T> data) { return std::as_bytes(data); }

} // namespace

const char *rayTracingModeName(RayTracingMode mode) noexcept
{
    switch (mode)
    {
        case RayTracingMode::kHardware:
            return "hardware";
        case RayTracingMode::kSoftware:
            return "software";
        case RayTracingMode::kDisabled:
            return "disabled";
        case RayTracingMode::kCustom:
            return "custom";
    }
    return "?";
}

RayTracingMode chooseRayTracingMode(const rhi::Capabilities &caps, RayTracingFallback fallback, bool allowHardware) noexcept
{
    if (allowHardware && caps.rayQuery && caps.accelerationStructure)
    {
        return RayTracingMode::kHardware;
    }
    switch (fallback)
    {
        case RayTracingFallback::kSoftware:
            return caps.compute && caps.maxStorageBufferBindings >= kRayTracingBindingCount ? RayTracingMode::kSoftware
                                                                                            : RayTracingMode::kDisabled;
        case RayTracingFallback::kDisable:
            return RayTracingMode::kDisabled;
        case RayTracingFallback::kCustom:
            return RayTracingMode::kCustom;
    }
    return RayTracingMode::kDisabled;
}

// ── État interne ─────────────────────────────────────────────────────────────────────────────────────────────────────
struct RayTracingScene::Impl
{
    struct HardwareMesh
    {
        GpuBuffer positions; // toutes les géométries, à la suite (float3 serrés)
        GpuBuffer indices;   // uint32, à la suite ; vide si aucune géométrie n'est indexée
        rhi::AccelerationStructureHandle blas;
        bool built = false;
        std::uint32_t geometryBase = 0;
    };

    std::vector<std::optional<RayTracingInstanceDesc>> slots; // instances par identifiant ; l'ordre des vivantes est celui du GPU
    std::uint32_t meshCount = 0;
    bool meshesDirty = false;
    bool instancesDirty = false;
    bool transformsOnly = true; // depuis le dernier commit, seules des transformations ont changé
    double pendingMeshMs = 0.0;

    // Communs : triangles et instances (+ en-tête) lus par ray_query.glsl.
    GpuBuffer triangles;
    GpuBuffer instances;
    // Logiciel : nœuds des deux niveaux.
    GpuBuffer nodes;
    // Matériel : maillages, table des géométries, TLAS ; triangles dans l'ordre des primitives (copie CPU).
    std::vector<HardwareMesh> hardwareMeshes;
    std::vector<BvhPackedTriangle> primitiveTriangles;
    std::vector<std::uint32_t> geometryFirst;
    GpuBuffer geometries;
    rhi::AccelerationStructureHandle tlas;
    std::uint32_t tlasCapacity = 0;
    std::uint32_t tlasCount = 0;
    bool tlasBuilt = false;
};

RayTracingScene::RayTracingScene(rhi::Device &device, const RayTracingSceneDesc &desc, RayTracingMode mode)
    : device_(device), desc_(desc), mode_(mode), impl_(std::make_unique<Impl>())
{
}

RayTracingScene::~RayTracingScene()
{
    if (impl_)
    {
        for (Impl::HardwareMesh &mesh : impl_->hardwareMeshes)
        {
            device_.destroy(mesh.blas);
        }
        device_.destroy(impl_->tlas);
    }
}

core::Result<std::unique_ptr<RayTracingScene>> RayTracingScene::create(rhi::Device &device, const RayTracingSceneDesc &desc)
{
    if (desc.instanceCapacity == 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "RayTracingScene: instanceCapacity must be at least 1");
    }
    const rhi::Capabilities &caps = device.capabilities();
    const RayTracingMode mode = chooseRayTracingMode(caps, desc.fallback, desc.allowHardware);
    if (mode == RayTracingMode::kDisabled)
    {
        LOG_WARNING("RayTracingScene '", desc.debugName, "': ray tracing disabled on ", caps.deviceName,
                    desc.fallback == RayTracingFallback::kDisable ? " (no hardware ray query, fallback kDisable)"
                                                                  : " (no hardware ray query, no compute or too few storage buffers)");
    }
    else
    {
        LOG_INFO("RayTracingScene '", desc.debugName, "': ", rayTracingModeName(mode), " ray tracing on ", caps.deviceName);
    }
    return std::unique_ptr<RayTracingScene>(new RayTracingScene(device, desc, mode));
}

core::Result<RayTracingMeshId> RayTracingScene::addMesh(const MeshData &data)
{
    std::uint32_t stride = 0;
    for (const std::uint32_t size : data.attributeSizes)
    {
        stride += size;
    }
    if (data.attributeSizes.empty() || data.attributeSizes[0] < 3 || stride == 0 || data.vertices.size() % stride != 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "RayTracingScene::addMesh: MeshData needs a position attribute of 3 floats or more");
    }
    std::vector<glm::vec3> positions(data.vertices.size() / stride);
    for (std::size_t v = 0; v < positions.size(); ++v)
    {
        const float *p = data.vertices.data() + v * stride;
        positions[v] = glm::vec3(p[0], p[1], p[2]);
    }
    const RayTracingGeometry geometry{positions, data.indices};
    return addMesh(std::span(&geometry, 1), data.name);
}

core::Result<RayTracingMeshId> RayTracingScene::addMesh(std::span<const RayTracingGeometry> geometries, std::string_view name)
{
    if (!supported())
    {
        return makeError(ErrorCode::kUnsupported, std::string("RayTracingScene::addMesh: ray tracing is ") + rayTracingModeName(mode_));
    }
    if (auto ok = validateRayTracingGeometries(geometries); !ok)
    {
        return std::unexpected(ok.error());
    }
    const auto start = std::chrono::steady_clock::now();
    Impl &impl = *impl_;
    if (mode_ == RayTracingMode::kSoftware)
    {
        auto index = bvh_.addMesh(geometries);
        if (!index)
        {
            return std::unexpected(index.error());
        }
    }
    else
    {
        const rhi::Capabilities &caps = device_.capabilities();
        std::uint64_t triangleCount = 0;
        for (const RayTracingGeometry &g : geometries)
        {
            triangleCount += rayTracingTriangleCount(g);
        }
        if (geometries.size() > caps.maxAccelerationStructureGeometries || triangleCount > caps.maxAccelerationStructurePrimitives)
        {
            return makeError(ErrorCode::kOutOfRange,
                             "RayTracingScene::addMesh: too many geometries or triangles for one BLAS on this device");
        }
        std::vector<glm::vec3> positions;
        std::vector<std::uint32_t> indices;
        for (const RayTracingGeometry &g : geometries)
        {
            positions.insert(positions.end(), g.positions.begin(), g.positions.end());
            indices.insert(indices.end(), g.indices.begin(), g.indices.end());
        }
        const std::string base =
            desc_.debugName + "." + (name.empty() ? std::string("mesh") + std::to_string(impl.meshCount) : std::string(name));
        Impl::HardwareMesh mesh;
        rhi::BufferDesc vb{.size = positions.size() * sizeof(glm::vec3),
                           .usage = rhi::BufferUsage::kAccelerationStructureInput,
                           .memory = rhi::MemoryKind::kGpuOnly,
                           .debugName = base + ".positions"};
        auto vbuf = GpuBuffer::create(device_, vb, asBytes(std::span<const glm::vec3>(positions)));
        if (!vbuf)
        {
            return std::unexpected(vbuf.error());
        }
        mesh.positions = std::move(*vbuf);
        if (!indices.empty())
        {
            rhi::BufferDesc ib{.size = indices.size() * sizeof(std::uint32_t),
                               .usage = rhi::BufferUsage::kAccelerationStructureInput,
                               .memory = rhi::MemoryKind::kGpuOnly,
                               .debugName = base + ".indices"};
            auto ibuf = GpuBuffer::create(device_, ib, asBytes(std::span<const std::uint32_t>(indices)));
            if (!ibuf)
            {
                return std::unexpected(ibuf.error());
            }
            mesh.indices = std::move(*ibuf);
        }
        rhi::AccelerationStructureDesc blas;
        blas.type = rhi::AccelerationStructureType::kBottomLevel;
        blas.flags = rhi::AccelerationStructureFlags::kPreferFastTrace;
        blas.debugName = base + ".blas";
        std::uint64_t firstVertex = 0;
        std::uint64_t firstIndex = 0;
        mesh.geometryBase = static_cast<std::uint32_t>(impl.geometryFirst.size());
        for (std::size_t gi = 0; gi < geometries.size(); ++gi)
        {
            const RayTracingGeometry &g = geometries[gi];
            rhi::AccelerationStructureGeometry geometry;
            geometry.vertexBuffer = mesh.positions.handle();
            geometry.vertexOffset = firstVertex * sizeof(glm::vec3);
            geometry.vertexStride = sizeof(glm::vec3);
            geometry.vertexCount = static_cast<std::uint32_t>(g.positions.size());
            if (!g.indices.empty())
            {
                geometry.indexBuffer = mesh.indices.handle();
                geometry.indexOffset = firstIndex * sizeof(std::uint32_t);
                geometry.indexType = rhi::IndexType::kUint32;
                geometry.indexCount = static_cast<std::uint32_t>(g.indices.size());
            }
            blas.geometries.push_back(geometry);
            firstVertex += g.positions.size();
            firstIndex += g.indices.size();
            // Copie CPU des triangles dans l'ordre des primitives (rtHitTriangle) et table des géométries.
            impl.geometryFirst.push_back(static_cast<std::uint32_t>(impl.primitiveTriangles.size()));
            const std::uint32_t count = rayTracingTriangleCount(g);
            for (std::uint32_t p = 0; p < count; ++p)
            {
                const std::array<glm::vec3, 3> t = rayTracingTriangle(g, p);
                impl.primitiveTriangles.push_back(
                    BvhPackedTriangle{t[0], p, t[1] - t[0], static_cast<std::uint32_t>(gi), t[2] - t[0], kBvhAllMask});
            }
        }
        auto handle = device_.createAccelerationStructure(blas);
        if (!handle)
        {
            impl.geometryFirst.resize(mesh.geometryBase);
            impl.primitiveTriangles.resize(impl.primitiveTriangles.size() - triangleCount);
            return std::unexpected(handle.error());
        }
        mesh.blas = *handle;
        impl.hardwareMeshes.push_back(std::move(mesh));
    }
    impl.pendingMeshMs += millisecondsSince(start);
    impl.meshesDirty = true;
    impl.transformsOnly = false;
    ++stats_.meshes;
    for (const RayTracingGeometry &g : geometries)
    {
        stats_.triangles += rayTracingTriangleCount(g);
    }
    return RayTracingMeshId{impl.meshCount++};
}

core::Result<> RayTracingScene::validateInstance(const RayTracingInstanceDesc &desc) const
{
    if (!supported())
    {
        return makeError(ErrorCode::kUnsupported, std::string("RayTracingScene: ray tracing is ") + rayTracingModeName(mode_));
    }
    if (!desc.mesh.valid() || desc.mesh.value >= impl_->meshCount)
    {
        return makeError(ErrorCode::kInvalidArgument, "RayTracingScene: unknown mesh");
    }
    if (desc.instanceId > kRayTracingMaxInstanceId)
    {
        return makeError(ErrorCode::kInvalidArgument, "RayTracingScene: instanceId above 24 bits");
    }
    return validateRayTracingTransform(desc.transform);
}

core::Result<RayTracingInstanceId> RayTracingScene::addInstance(const RayTracingInstanceDesc &desc)
{
    if (auto ok = validateInstance(desc); !ok)
    {
        return std::unexpected(ok.error());
    }
    impl_->slots.push_back(desc);
    impl_->instancesDirty = true;
    impl_->transformsOnly = false;
    ++stats_.instances;
    return RayTracingInstanceId{static_cast<std::uint32_t>(impl_->slots.size() - 1)};
}

core::Result<> RayTracingScene::setTransform(RayTracingInstanceId instance, const glm::mat4 &transform)
{
    if (!instance.valid() || instance.value >= impl_->slots.size() || !impl_->slots[instance.value])
    {
        return makeError(ErrorCode::kNotFound, "RayTracingScene::setTransform: unknown or removed instance");
    }
    if (auto ok = validateRayTracingTransform(transform); !ok)
    {
        return ok;
    }
    impl_->slots[instance.value]->transform = transform;
    impl_->instancesDirty = true;
    return {};
}

core::Result<> RayTracingScene::setInstance(RayTracingInstanceId instance, const RayTracingInstanceDesc &desc)
{
    if (!instance.valid() || instance.value >= impl_->slots.size() || !impl_->slots[instance.value])
    {
        return makeError(ErrorCode::kNotFound, "RayTracingScene::setInstance: unknown or removed instance");
    }
    if (auto ok = validateInstance(desc); !ok)
    {
        return ok;
    }
    impl_->slots[instance.value] = desc;
    impl_->instancesDirty = true;
    impl_->transformsOnly = false;
    return {};
}

core::Result<> RayTracingScene::removeInstance(RayTracingInstanceId instance)
{
    if (!instance.valid() || instance.value >= impl_->slots.size() || !impl_->slots[instance.value])
    {
        return makeError(ErrorCode::kNotFound, "RayTracingScene::removeInstance: unknown or removed instance");
    }
    impl_->slots[instance.value].reset();
    impl_->instancesDirty = true;
    impl_->transformsOnly = false;
    --stats_.instances;
    return {};
}

namespace
{

// Crée ou agrandit un tampon de stockage pour `size` octets ; vrai si le handle a changé.
core::Result<bool> ensureStorage(rhi::Device &device, GpuBuffer &buffer, std::uint64_t size, const std::string &name)
{
    size = std::max<std::uint64_t>(size, 64);
    if (buffer.valid() && buffer.size() >= size)
    {
        return false;
    }
    const std::uint64_t grown = buffer.valid() ? std::max(size, buffer.size() + buffer.size() / 2) : size;
    rhi::BufferDesc desc{.size = grown,
                         .usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst,
                         .memory = rhi::MemoryKind::kGpuOnly,
                         .debugName = name};
    auto created = GpuBuffer::create(device, desc);
    if (!created)
    {
        return std::unexpected(created.error());
    }
    buffer = std::move(*created);
    return true;
}

// En-tête + instances, d'un seul tenant.
std::vector<std::byte> instanceBytes(const RayTracingGpuHeader &header, std::span<const RayTracingGpuInstance> instances)
{
    std::vector<std::byte> out(sizeof(RayTracingGpuHeader) + instances.size_bytes());
    std::memcpy(out.data(), &header, sizeof(header));
    if (!instances.empty())
    {
        std::memcpy(out.data() + sizeof(header), instances.data(), instances.size_bytes());
    }
    return out;
}

} // namespace

core::Result<> RayTracingScene::commit(rhi::CommandEncoder &encoder)
{
    if (!supported())
    {
        return makeError(ErrorCode::kUnsupported, std::string("RayTracingScene::commit: ray tracing is ") + rayTracingModeName(mode_));
    }
    Impl &impl = *impl_;
    if (!impl.meshesDirty && !impl.instancesDirty && impl.instances.valid())
    {
        return {};
    }
    auto done = mode_ == RayTracingMode::kHardware ? commitHardware(encoder) : commitSoftware();
    if (!done)
    {
        return done;
    }
    stats_.lastMeshBuildMs = impl.pendingMeshMs;
    impl.pendingMeshMs = 0.0;
    impl.meshesDirty = false;
    impl.instancesDirty = false;
    impl.transformsOnly = true;
    ++stats_.commits;
    stats_.gpuBytes = impl.triangles.size() + impl.instances.size() + impl.nodes.size() + impl.geometries.size();
    for (const Impl::HardwareMesh &mesh : impl.hardwareMeshes)
    {
        stats_.gpuBytes += mesh.positions.size() + mesh.indices.size();
    }
    return {};
}

core::Result<> RayTracingScene::commitSoftware()
{
    Impl &impl = *impl_;
    const bool meshes = impl.meshesDirty || !impl.nodes.valid();
    const auto start = std::chrono::steady_clock::now();
    std::vector<RayTracingBvhInstance> live;
    for (const std::optional<RayTracingInstanceDesc> &slot : impl.slots)
    {
        if (slot)
        {
            live.push_back({slot->mesh.value, slot->transform, slot->instanceId, slot->mask});
        }
    }
    if (auto ok = bvh_.setInstances(live); !ok)
    {
        return ok;
    }
    stats_.lastInstanceBuildMs = millisecondsSince(start);
    stats_.nodes = static_cast<std::uint32_t>(bvh_.nodes().size());

    const std::span<const BvhNode> nodes = bvh_.nodes();
    const std::span<const BvhPackedTriangle> triangles = bvh_.triangles();
    auto nodesChanged = ensureStorage(device_, impl.nodes, nodes.size_bytes(), desc_.debugName + ".nodes");
    auto trianglesChanged = ensureStorage(device_, impl.triangles, triangles.size_bytes(), desc_.debugName + ".triangles");
    const std::vector<std::byte> instances = instanceBytes(bvh_.header(), bvh_.instances());
    auto instancesChanged = ensureStorage(device_, impl.instances, instances.size(), desc_.debugName + ".instances");
    for (const core::Result<bool> *r : {&nodesChanged, &trianglesChanged, &instancesChanged})
    {
        if (!*r)
        {
            return std::unexpected(r->error());
        }
    }
    if (*nodesChanged || *trianglesChanged || *instancesChanged)
    {
        ++bindingsRevision_;
    }
    // Nœuds : tous si un maillage a été ajouté (ou le tampon recréé), sinon seulement ceux de la TLAS (à la fin).
    const std::size_t firstNode = (meshes || *nodesChanged) ? 0 : bvh_.tlasRoot();
    if (nodes.size() > firstNode)
    {
        if (auto ok = impl.nodes.update(firstNode * sizeof(BvhNode), asBytes(nodes.subspan(firstNode))); !ok)
        {
            return ok;
        }
    }
    if ((meshes || *trianglesChanged) && !triangles.empty())
    {
        if (auto ok = impl.triangles.update(0, asBytes(triangles)); !ok)
        {
            return ok;
        }
    }
    return impl.instances.update(0, instances);
}

core::Result<> RayTracingScene::commitHardware(rhi::CommandEncoder &encoder)
{
    Impl &impl = *impl_;
    const auto start = std::chrono::steady_clock::now();
    bool revised = false;

    // Triangles dans l'ordre des primitives et table des géométries (rtHitTriangle).
    if (impl.meshesDirty || !impl.triangles.valid())
    {
        auto t = ensureStorage(device_, impl.triangles, std::span<const BvhPackedTriangle>(impl.primitiveTriangles).size_bytes(),
                               desc_.debugName + ".triangles");
        auto g =
            ensureStorage(device_, impl.geometries, impl.geometryFirst.size() * sizeof(std::uint32_t), desc_.debugName + ".geometries");
        if (!t || !g)
        {
            return std::unexpected(!t ? t.error() : g.error());
        }
        revised = *t || *g;
        if (!impl.primitiveTriangles.empty())
        {
            if (auto ok = impl.triangles.update(0, asBytes(std::span<const BvhPackedTriangle>(impl.primitiveTriangles))); !ok)
            {
                return ok;
            }
            if (auto ok = impl.geometries.update(0, asBytes(std::span<const std::uint32_t>(impl.geometryFirst))); !ok)
            {
                return ok;
            }
        }
    }
    // BLAS des nouveaux maillages, avant la TLAS (le RHI pose la barrière).
    for (Impl::HardwareMesh &mesh : impl.hardwareMeshes)
    {
        if (!mesh.built)
        {
            encoder.buildAccelerationStructure(mesh.blas);
            mesh.built = true;
        }
    }

    // Instances vivantes, dans l'ordre des identifiants : instanceIndex = position dans la TLAS.
    std::vector<rhi::AccelerationStructureInstance> rhiInstances;
    std::vector<RayTracingGpuInstance> gpu;
    for (const std::optional<RayTracingInstanceDesc> &slot : impl.slots)
    {
        if (!slot)
        {
            continue;
        }
        const Impl::HardwareMesh &mesh = impl.hardwareMeshes[slot->mesh.value];
        RayTracingGpuInstance g;
        rayTracingRows(slot->transform, g.objectToWorld, g.worldToObject);
        g.instanceId = slot->instanceId;
        g.mask = slot->mask;
        g.geometryBase = mesh.geometryBase;
        gpu.push_back(g);
        rhi::AccelerationStructureInstance r;
        for (std::size_t row = 0; row < 3; ++row)
        {
            for (std::size_t c = 0; c < 4; ++c)
            {
                r.transform[row * 4 + c] = g.objectToWorld[row][static_cast<glm::length_t>(c)];
            }
        }
        r.instanceId = slot->instanceId;
        r.mask = slot->mask;
        r.blas = mesh.blas;
        rhiInstances.push_back(r);
    }
    const auto count = static_cast<std::uint32_t>(rhiInstances.size());
    bool rebuild = !impl.tlasBuilt || !impl.transformsOnly || count != impl.tlasCount;
    if (impl.tlas.isNull() || count > impl.tlasCapacity)
    {
        const std::uint32_t capacity = std::min(std::max({count, desc_.instanceCapacity, impl.tlasCapacity * 2}),
                                                std::max(1u, device_.capabilities().maxAccelerationStructureInstances));
        if (count > capacity)
        {
            return makeError(ErrorCode::kOutOfRange, "RayTracingScene: more instances than the device TLAS limit");
        }
        rhi::AccelerationStructureDesc tlas;
        tlas.type = rhi::AccelerationStructureType::kTopLevel;
        tlas.flags = rhi::AccelerationStructureFlags::kPreferFastTrace | rhi::AccelerationStructureFlags::kAllowUpdate;
        tlas.maxInstances = capacity;
        tlas.debugName = desc_.debugName + ".tlas";
        auto created = device_.createAccelerationStructure(tlas);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        device_.destroy(impl.tlas);
        impl.tlas = *created;
        impl.tlasCapacity = capacity;
        impl.tlasBuilt = false;
        rebuild = true;
        revised = true;
    }
    if (auto ok = device_.setTopLevelInstances(impl.tlas, rhiInstances); !ok)
    {
        return ok;
    }
    encoder.buildAccelerationStructure(impl.tlas, rebuild ? rhi::AccelerationStructureBuildMode::kBuild
                                                          : rhi::AccelerationStructureBuildMode::kUpdate);
    impl.tlasBuilt = true;
    impl.tlasCount = count;

    RayTracingGpuHeader header;
    header.instanceCount = count;
    header.triangleCount = static_cast<std::uint32_t>(impl.primitiveTriangles.size());
    const std::vector<std::byte> bytes = instanceBytes(header, gpu);
    auto changed = ensureStorage(device_, impl.instances, bytes.size(), desc_.debugName + ".instances");
    if (!changed)
    {
        return std::unexpected(changed.error());
    }
    if (*changed || revised)
    {
        ++bindingsRevision_;
    }
    stats_.lastInstanceBuildMs = millisecondsSince(start);
    return impl.instances.update(0, bytes);
}

std::vector<std::pair<std::string, std::string>> RayTracingScene::shaderDefines() const
{
    switch (mode_)
    {
        case RayTracingMode::kHardware:
            return {{"OROSMO_RT_HARDWARE", "1"}};
        case RayTracingMode::kSoftware:
            return {{"OROSMO_RT_SOFTWARE", "1"}};
        default:
            return {};
    }
}

void RayTracingScene::appendBindings(std::vector<rhi::BindGroupEntry> &entries, std::uint32_t firstBinding) const
{
    if (!supported())
    {
        return;
    }
    const Impl &impl = *impl_;
    auto storage = [&](std::uint32_t offset, const GpuBuffer &buffer)
    { entries.push_back({.binding = firstBinding + offset, .type = rhi::BindingType::kStorageBuffer, .buffer = buffer.handle()}); };
    if (mode_ == RayTracingMode::kHardware)
    {
        entries.push_back({.binding = firstBinding, .type = rhi::BindingType::kAccelerationStructure, .accelerationStructure = impl.tlas});
    }
    else
    {
        storage(0, impl.nodes);
    }
    storage(1, impl.triangles);
    storage(2, impl.instances);
    if (mode_ == RayTracingMode::kHardware)
    {
        storage(3, impl.geometries);
    }
}

} // namespace orosmo::renderer
