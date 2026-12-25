// EXT-03 (M10 bis L1) : structures d'accélération du backend Vulkan (VK_KHR_acceleration_structure, ray queries). Création
// (taille, mémoire, scratch buffer), instances d'une TLAS, construction enregistrée par l'encodeur. Voir README.md,
// « Structures d'accélération ».
#include "vk_encoder.hpp"
#include "vk_sync.hpp"
#include "vk_translate.hpp"

#include <orosmo/core/log.hpp>

#include <algorithm>
#include <cstring>

namespace orosmo::rhi::vk
{

using orosmo::core::ErrorCode;
using orosmo::core::makeError;

namespace
{

constexpr VkDeviceSize kInstanceAlignment = 16; // VUID-vkCmdBuildAccelerationStructuresKHR-pInfos-03715

VkBuildAccelerationStructureFlagsKHR buildFlags(AccelerationStructureFlags flags) noexcept
{
    VkBuildAccelerationStructureFlagsKHR out = 0;
    if (hasFlag(flags, AccelerationStructureFlags::kPreferFastTrace))
        out |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    if (hasFlag(flags, AccelerationStructureFlags::kPreferFastBuild))
        out |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    if (hasFlag(flags, AccelerationStructureFlags::kAllowUpdate))
        out |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    return out;
}

// Géométrie de triangles d'une BLAS. `vertexAddress` et `indexAddress` nuls : calcul des tailles (vkGetAccelerationStructureBuildSizesKHR).
VkAccelerationStructureGeometryKHR triangles(const AccelerationStructureGeometry &g, VkDeviceAddress vertexAddress,
                                             VkDeviceAddress indexAddress)
{
    auto data =
        makeStruct<VkAccelerationStructureGeometryTrianglesDataKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR);
    data.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    data.vertexData.deviceAddress = vertexAddress;
    data.vertexStride = g.vertexStride;
    data.maxVertex = g.vertexCount - 1;
    data.indexType = g.indexBuffer ? toVk(g.indexType) : VK_INDEX_TYPE_NONE_KHR;
    data.indexData.deviceAddress = indexAddress;
    auto geometry = makeStruct<VkAccelerationStructureGeometryKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geometry.geometry.triangles = data;
    geometry.flags = g.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0;
    return geometry;
}

VkAccelerationStructureGeometryKHR instancesGeometry(VkDeviceAddress address)
{
    auto data =
        makeStruct<VkAccelerationStructureGeometryInstancesDataKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR);
    data.arrayOfPointers = VK_FALSE;
    data.data.deviceAddress = address;
    auto geometry = makeStruct<VkAccelerationStructureGeometryKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances = data;
    return geometry;
}

bool rangeFits(std::uint64_t offset, std::uint64_t required, std::uint64_t size) { return offset <= size && required <= size - offset; }

} // namespace

// ── Création et destruction ──────────────────────────────────────────────────

Result<> VulkanDevice::createInternalBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkDeviceSize alignment, const std::string &name,
                                            VkBuffer &buffer, VmaAllocation &allocation, VkDeviceAddress *address)
{
    auto info = makeStruct<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    info.size = std::max<VkDeviceSize>(size, 4);
    info.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (auto r = fromVk(vmaCreateBufferWithAlignment(allocator_, &info, &alloc, alignment, &buffer, &allocation, nullptr),
                        ("createAccelerationStructure: cannot allocate " + std::to_string(size) + " bytes (" + name + ")").c_str());
        !r)
    {
        buffer = VK_NULL_HANDLE;
        allocation = nullptr;
        return r;
    }
    trackAllocation(MemoryCategory::kAccelerationStructure, allocation); // M10 bis L15
    setObjectName(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<std::uint64_t>(buffer), name);
    if (address != nullptr)
    {
        auto addressInfo = makeStruct<VkBufferDeviceAddressInfo>(VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO);
        addressInfo.buffer = buffer;
        *address = vkGetBufferDeviceAddress(device_, &addressInfo);
    }
    return {};
}

void VulkanDevice::destroyAccelerationStructureNow(AccelerationStructureRes &as) noexcept
{
    if (as.structure != VK_NULL_HANDLE)
        vkDestroyAccelerationStructureKHR(device_, as.structure, nullptr);
    for (auto [buffer, allocation] : {std::pair{as.storage, as.storageAllocation}, std::pair{as.scratch, as.scratchAllocation},
                                      std::pair{as.instances, as.instancesAllocation}})
    {
        if (buffer != VK_NULL_HANDLE)
        {
            untrackAllocation(MemoryCategory::kAccelerationStructure, allocation);
            vmaDestroyBuffer(allocator_, buffer, allocation);
        }
    }
    as = AccelerationStructureRes{};
}

Result<AccelerationStructureHandle> VulkanDevice::createAccelerationStructure(const AccelerationStructureDesc &desc)
{
    if (!caps_.accelerationStructure)
        return Device::createAccelerationStructure(desc); // refus kUnsupported commun
    if (auto valid = validateAccelerationStructureDesc(desc); !valid)
        return std::unexpected(valid.error());
    const std::string name = " (" + desc.debugName + ")";
    const bool top = desc.type == AccelerationStructureType::kTopLevel;

    // Limites du périphérique.
    std::uint64_t primitives = 0;
    for (const AccelerationStructureGeometry &g : desc.geometries)
        primitives += triangleCount(g);
    if (top && desc.maxInstances > caps_.maxAccelerationStructureInstances)
        return makeError(ErrorCode::kOutOfRange,
                         "createAccelerationStructure: maxInstances exceeds Capabilities::maxAccelerationStructureInstances" + name);
    if (!top &&
        (desc.geometries.size() > caps_.maxAccelerationStructureGeometries || primitives > caps_.maxAccelerationStructurePrimitives))
        return makeError(ErrorCode::kOutOfRange, "createAccelerationStructure: too many geometries or triangles for the device" + name);
    collectReleases();

    // Tailles : structure, scratch de construction et de mise à jour.
    std::vector<VkAccelerationStructureGeometryKHR> geometries;
    std::vector<std::uint32_t> maxPrimitives;
    if (top)
    {
        geometries.push_back(instancesGeometry(0));
        maxPrimitives.push_back(desc.maxInstances);
    }
    else
    {
        for (const AccelerationStructureGeometry &g : desc.geometries)
        {
            geometries.push_back(triangles(g, 0, 0));
            maxPrimitives.push_back(triangleCount(g));
        }
    }
    auto build = makeStruct<VkAccelerationStructureBuildGeometryInfoKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR);
    build.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build.flags = buildFlags(desc.flags);
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = static_cast<std::uint32_t>(geometries.size());
    build.pGeometries = geometries.data();
    auto sizes = makeStruct<VkAccelerationStructureBuildSizesInfoKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR);
    vkGetAccelerationStructureBuildSizesKHR(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, maxPrimitives.data(), &sizes);

    AccelerationStructureRes res;
    res.desc = desc;
    // Toute erreur ci-dessous libère ce qui a déjà été créé (aucun GPU ne l'utilise encore).
    auto fail = [&](Result<> error) -> Result<AccelerationStructureHandle>
    {
        destroyAccelerationStructureNow(res);
        return std::unexpected(error.error());
    };
    if (auto r = createInternalBuffer(sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, 256,
                                      desc.debugName + " (storage)", res.storage, res.storageAllocation, nullptr);
        !r)
        return fail(r);
    const VkDeviceSize scratchSize = hasFlag(desc.flags, AccelerationStructureFlags::kAllowUpdate)
                                         ? std::max(sizes.buildScratchSize, sizes.updateScratchSize)
                                         : sizes.buildScratchSize;
    if (auto r = createInternalBuffer(scratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, asScratchAlignment_, desc.debugName + " (scratch)",
                                      res.scratch, res.scratchAllocation, &res.scratchAddress);
        !r)
        return fail(r);
    if (top)
    {
        const VkDeviceSize bytes = VkDeviceSize{desc.maxInstances} * sizeof(VkAccelerationStructureInstanceKHR);
        if (auto r = createInternalBuffer(
                bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                kInstanceAlignment, desc.debugName + " (instances)", res.instances, res.instancesAllocation, &res.instancesAddress);
            !r)
            return fail(r);
    }
    auto info = makeStruct<VkAccelerationStructureCreateInfoKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR);
    info.buffer = res.storage;
    info.size = sizes.accelerationStructureSize;
    info.type = build.type;
    if (auto r = fromVk(vkCreateAccelerationStructureKHR(device_, &info, nullptr, &res.structure), "vkCreateAccelerationStructureKHR"); !r)
    {
        res.structure = VK_NULL_HANDLE;
        return fail(r);
    }
    setObjectName(VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR, reinterpret_cast<std::uint64_t>(res.structure), desc.debugName);
    auto addressInfo =
        makeStruct<VkAccelerationStructureDeviceAddressInfoKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR);
    addressInfo.accelerationStructure = res.structure;
    res.address = vkGetAccelerationStructureDeviceAddressKHR(device_, &addressInfo);
    return accelerationStructures_.add(std::move(res));
}

void VulkanDevice::destroy(AccelerationStructureHandle handle)
{
    auto as = accelerationStructures_.remove(handle);
    if (!as)
        return;
    ++resourceEpoch_;
    queueRelease([this, a = std::move(*as)]() mutable { destroyAccelerationStructureNow(a); });
}

// ── Instances d'une TLAS ─────────────────────────────────────────────────────

Result<> VulkanDevice::setTopLevelInstances(AccelerationStructureHandle handle, std::span<const AccelerationStructureInstance> instances)
{
    if (!caps_.accelerationStructure)
        return Device::setTopLevelInstances(handle, instances);
    AccelerationStructureRes *tlas = accelerationStructures_.get(handle);
    if (tlas == nullptr)
        return makeError(ErrorCode::kNotFound, "setTopLevelInstances: stale or null acceleration structure");
    if (tlas->desc.type != AccelerationStructureType::kTopLevel)
        return makeError(ErrorCode::kInvalidArgument, "setTopLevelInstances: not a TLAS (" + tlas->desc.debugName + ")");
    if (instances.size() > tlas->desc.maxInstances)
        return makeError(ErrorCode::kOutOfRange, "setTopLevelInstances: " + std::to_string(instances.size()) +
                                                     " instances, maxInstances is " + std::to_string(tlas->desc.maxInstances) + " (" +
                                                     tlas->desc.debugName + ")");
    ++resourceEpoch_; // un groupe qui lit cette TLAS vérifie de nouveau ses BLAS
    std::vector<VkAccelerationStructureInstanceKHR> out(instances.size());
    std::vector<AccelerationStructureHandle> blasList;
    for (std::size_t i = 0; i < instances.size(); ++i)
    {
        const AccelerationStructureInstance &in = instances[i];
        if (auto valid = validateAccelerationStructureInstance(in); !valid)
            return makeError(valid.error().code,
                             valid.error().message + " (instance " + std::to_string(i) + ", " + tlas->desc.debugName + ")");
        const AccelerationStructureRes *blas = accelerationStructures_.get(in.blas);
        if (blas == nullptr)
            return makeError(ErrorCode::kNotFound, "setTopLevelInstances: instance " + std::to_string(i) + " refers to a stale BLAS");
        if (blas->desc.type != AccelerationStructureType::kBottomLevel)
            return makeError(ErrorCode::kInvalidArgument,
                             "setTopLevelInstances: instance " + std::to_string(i) + " refers to a TLAS, not a BLAS");
        VkAccelerationStructureInstanceKHR &v = out[i];
        std::memcpy(&v.transform, in.transform.data(), sizeof(v.transform));
        v.instanceCustomIndex = in.instanceId;
        v.mask = in.mask;
        v.instanceShaderBindingTableRecordOffset = 0;
        v.flags = 0;
        v.accelerationStructureReference = blas->address;
        if (std::find(blasList.begin(), blasList.end(), in.blas) == blasList.end())
            blasList.push_back(in.blas);
    }
    if (!out.empty())
    {
        // Ordonné avec les soumissions, comme updateBuffer : la construction suivante lit ces instances.
        const auto data = std::as_bytes(std::span(out));
        UploadSpace space;
        auto commandBuffer = stageUpload(data, kInstanceAlignment, space);
        if (!commandBuffer)
            return std::unexpected(commandBuffer.error());
        tlas = accelerationStructures_.get(handle); // aucune adresse gardée d'avant un appel qui a pu toucher les tables
        batchCopyBarrier(tlas->instances, 0, data.size());
        const VkBufferCopy region{space.offset, 0, data.size()};
        vkCmdCopyBuffer(*commandBuffer, space.buffer, tlas->instances, 1, &region);
    }
    tlas->instanceCount = static_cast<std::uint32_t>(out.size());
    tlas->instanceBlas = std::move(blasList);
    return {};
}

// ── Construction (encodeur) ──────────────────────────────────────────────────

void VkEncoder::buildAccelerationStructure(AccelerationStructureHandle handle, AccelerationStructureBuildMode mode)
{
    const bool update = mode == AccelerationStructureBuildMode::kUpdate;
    if (!check(device_.capabilities().accelerationStructure, ErrorCode::kUnsupported,
               "buildAccelerationStructure: acceleration structures need Capabilities::accelerationStructure (DeviceDesc::enableRayQuery)"))
        return;
    AccelerationStructureRes *as = device_.get(handle);
    if (!check(recording(), ErrorCode::kUnknown, "buildAccelerationStructure: the encoder has no command buffer") ||
        !check(!inPass_, ErrorCode::kInvalidArgument, "buildAccelerationStructure: inside a render pass") ||
        !check(as != nullptr, ErrorCode::kNotFound, "buildAccelerationStructure: stale or null acceleration structure"))
        return;
    const std::string name = " (" + as->desc.debugName + ")";
    if (update && (!check(hasFlag(as->desc.flags, AccelerationStructureFlags::kAllowUpdate), ErrorCode::kInvalidArgument,
                          "buildAccelerationStructure: kUpdate needs AccelerationStructureFlags::kAllowUpdate" + name) ||
                   !check(as->built, ErrorCode::kInvalidArgument, "buildAccelerationStructure: kUpdate before any kBuild" + name)))
        return;

    const bool top = as->desc.type == AccelerationStructureType::kTopLevel;
    std::vector<VkAccelerationStructureGeometryKHR> geometries;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    std::uint32_t count = 0;
    if (top)
    {
        // Chaque instance vise une BLAS vivante, déjà construite (enregistrée avant) ; une mise à jour garde le même nombre.
        for (const AccelerationStructureHandle blas : as->instanceBlas)
        {
            const AccelerationStructureRes *b = device_.get(blas);
            if (!check(b != nullptr, ErrorCode::kNotFound, "buildAccelerationStructure: an instance refers to a destroyed BLAS" + name) ||
                !check(b->built, ErrorCode::kInvalidArgument,
                       "buildAccelerationStructure: an instance refers to a BLAS never built" + name))
                return;
        }
        count = as->instanceCount;
        if (update && !check(count == as->builtCount, ErrorCode::kInvalidArgument,
                             "buildAccelerationStructure: kUpdate needs the same instance count as the last kBuild" + name))
            return;
        geometries.push_back(instancesGeometry(as->instancesAddress));
        ranges.push_back({count, 0, 0, 0});
    }
    else
    {
        for (std::size_t i = 0; i < as->desc.geometries.size(); ++i)
        {
            const AccelerationStructureGeometry &g = as->desc.geometries[i];
            const std::string where = " (geometry " + std::to_string(i) + name + ")";
            const BufferRes *vb = device_.get(g.vertexBuffer);
            noteBuffer(g.vertexBuffer, vb);
            const BufferRes *ib = g.indexBuffer ? device_.get(g.indexBuffer) : nullptr;
            if (g.indexBuffer)
                noteBuffer(g.indexBuffer, ib);
            const std::uint64_t vertexBytes = std::uint64_t{g.vertexCount - 1} * g.vertexStride + 12;
            const std::uint64_t indexBytes = std::uint64_t{g.indexCount} * (g.indexType == IndexType::kUint16 ? 2 : 4);
            if (!check(vb != nullptr && (!g.indexBuffer || ib != nullptr), ErrorCode::kNotFound,
                       "buildAccelerationStructure: a geometry buffer was destroyed" + where) ||
                !check(hasFlag(vb->desc.usage, BufferUsage::kAccelerationStructureInput) &&
                           (ib == nullptr || hasFlag(ib->desc.usage, BufferUsage::kAccelerationStructureInput)),
                       ErrorCode::kInvalidArgument,
                       "buildAccelerationStructure: geometry buffers need BufferUsage::kAccelerationStructureInput" + where) ||
                !check(rangeFits(g.vertexOffset, vertexBytes, vb->desc.size) &&
                           (ib == nullptr || rangeFits(g.indexOffset, indexBytes, ib->desc.size)),
                       ErrorCode::kOutOfRange, "buildAccelerationStructure: vertices or indices exceed their buffer" + where))
                return;
            auto addressOf = [&](VkBuffer buffer)
            {
                auto info = makeStruct<VkBufferDeviceAddressInfo>(VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO);
                info.buffer = buffer;
                return vkGetBufferDeviceAddress(device_.device(), &info);
            };
            geometries.push_back(
                triangles(g, addressOf(vb->buffer) + g.vertexOffset, ib != nullptr ? addressOf(ib->buffer) + g.indexOffset : 0));
            ranges.push_back({triangleCount(g), 0, 0, 0});
            count += triangleCount(g);
        }
    }

    auto build = makeStruct<VkAccelerationStructureBuildGeometryInfoKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR);
    build.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build.flags = buildFlags(as->desc.flags);
    build.mode = update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.srcAccelerationStructure = update ? as->structure : VK_NULL_HANDLE; // mise à jour en place
    build.dstAccelerationStructure = as->structure;
    build.geometryCount = static_cast<std::uint32_t>(geometries.size());
    build.pGeometries = geometries.data();
    build.scratchData.deviceAddress = as->scratchAddress;
    const VkAccelerationStructureBuildRangeInfoKHR *rangeList = ranges.data();

    // Barrières du RHI (docs/03 §3 règle 1) : tout ce qui précède (écritures des entrées, construction des BLAS, lectures d'une
    // construction précédente) est fini avant ; la construction est finie et visible avant toute lecture qui suit (ray query
    // d'un shader, construction d'une TLAS).
    memoryBarrierAll(commandBuffer_);
    vkCmdBuildAccelerationStructuresKHR(commandBuffer_, 1, &build, &rangeList);
    memoryBarrierAll(commandBuffer_);
    as->built = true;
    as->builtCount = count;
}

} // namespace orosmo::rhi::vk
