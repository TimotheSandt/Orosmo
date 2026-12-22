// EXT-03 (M10 bis L1) : validation des structures d'accélération sans périphérique, et refus par défaut des backends sans ray
// tracing (OpenGL, Metal). Voir src/rhi/README.md, « Structures d'accélération ».
#include "orosmo/rhi/device.hpp"

#include <cmath>
#include <string>

namespace orosmo::rhi
{

using orosmo::core::ErrorCode;
using orosmo::core::makeError;

namespace
{

Result<> unsupported(const char *what)
{
    return makeError(ErrorCode::kUnsupported,
                     std::string(what) +
                         ": acceleration structures are not supported by this device (Capabilities::accelerationStructure)");
}

} // namespace

std::uint32_t triangleCount(const AccelerationStructureGeometry &geometry) noexcept
{
    return (geometry.indexBuffer ? geometry.indexCount : geometry.vertexCount) / 3;
}

Result<> validateAccelerationStructureDesc(const AccelerationStructureDesc &desc)
{
    const std::string name = " (" + desc.debugName + ")";
    if (hasFlag(desc.flags, AccelerationStructureFlags::kPreferFastTrace) &&
        hasFlag(desc.flags, AccelerationStructureFlags::kPreferFastBuild))
        return makeError(ErrorCode::kInvalidArgument, "acceleration structure: kPreferFastTrace and kPreferFastBuild are exclusive" + name);
    if (desc.type == AccelerationStructureType::kTopLevel)
    {
        if (!desc.geometries.empty())
            return makeError(ErrorCode::kInvalidArgument, "acceleration structure: a TLAS has instances, not geometries" + name);
        if (desc.maxInstances == 0)
            return makeError(ErrorCode::kInvalidArgument, "acceleration structure: a TLAS needs maxInstances > 0" + name);
        return {};
    }
    if (desc.maxInstances != 0)
        return makeError(ErrorCode::kInvalidArgument, "acceleration structure: maxInstances is for a TLAS only" + name);
    if (desc.geometries.empty())
        return makeError(ErrorCode::kInvalidArgument, "acceleration structure: a BLAS needs at least one geometry" + name);
    for (std::size_t i = 0; i < desc.geometries.size(); ++i)
    {
        const AccelerationStructureGeometry &g = desc.geometries[i];
        const std::string where = " (geometry " + std::to_string(i) + name + ")";
        if (!g.vertexBuffer)
            return makeError(ErrorCode::kInvalidArgument, "acceleration structure: null vertex buffer" + where);
        if (g.vertexFormat != VertexFormat::kFloat3)
            return makeError(ErrorCode::kInvalidArgument, "acceleration structure: vertex positions must be kFloat3" + where);
        if (g.vertexStride < 12 || g.vertexStride % 4 != 0)
            return makeError(ErrorCode::kInvalidArgument,
                             "acceleration structure: vertex stride must be a multiple of 4, at least 12" + where);
        if (g.vertexOffset % 4 != 0)
            return makeError(ErrorCode::kInvalidArgument, "acceleration structure: vertex offset must be a multiple of 4" + where);
        if (g.vertexCount == 0)
            return makeError(ErrorCode::kInvalidArgument, "acceleration structure: vertexCount is 0" + where);
        if (g.indexBuffer)
        {
            const std::uint64_t indexSize = g.indexType == IndexType::kUint16 ? 2 : 4;
            if (g.indexCount == 0 || g.indexCount % 3 != 0)
                return makeError(ErrorCode::kInvalidArgument,
                                 "acceleration structure: indexCount must be a non-zero multiple of 3" + where);
            if (g.indexOffset % indexSize != 0)
                return makeError(ErrorCode::kInvalidArgument,
                                 "acceleration structure: index offset must be a multiple of the index size" + where);
        }
        else
        {
            if (g.indexCount != 0)
                return makeError(ErrorCode::kInvalidArgument, "acceleration structure: indexCount without an index buffer" + where);
            if (g.vertexCount % 3 != 0)
                return makeError(ErrorCode::kInvalidArgument,
                                 "acceleration structure: non-indexed vertexCount must be a multiple of 3" + where);
        }
    }
    return {};
}

Result<> validateAccelerationStructureInstance(const AccelerationStructureInstance &instance)
{
    if (!instance.blas)
        return makeError(ErrorCode::kInvalidArgument, "acceleration structure instance: null BLAS");
    if (instance.instanceId > kMaxAccelerationStructureInstanceId)
        return makeError(ErrorCode::kOutOfRange,
                         "acceleration structure instance: instanceId " + std::to_string(instance.instanceId) + " does not fit in 24 bits");
    for (const float v : instance.transform)
    {
        if (!std::isfinite(v))
            return makeError(ErrorCode::kInvalidArgument, "acceleration structure instance: the transform is not finite");
    }
    return {};
}

// ── Refus par défaut (backends sans ray tracing) ────────────────────────────────────────────────────────────────────

Result<AccelerationStructureHandle> Device::createAccelerationStructure(const AccelerationStructureDesc &)
{
    return std::unexpected(unsupported("createAccelerationStructure").error());
}

void Device::destroy(AccelerationStructureHandle) {}

Result<> Device::setTopLevelInstances(AccelerationStructureHandle, std::span<const AccelerationStructureInstance>)
{
    return unsupported("setTopLevelInstances");
}

} // namespace orosmo::rhi
