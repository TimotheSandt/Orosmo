#include "orosmo/renderer/mesh_pool.hpp"

#include <algorithm>
#include <span>
#include <utility>

namespace orosmo::renderer
{

namespace
{
constexpr std::uint64_t kMaxBlockBytes = 4ull << 20;
} // namespace

core::Result<Mesh> MeshPool::create(rhi::Device &device, const MeshData &data)
{
    std::uint64_t stride = 0;
    for (const std::uint32_t floats : data.attributeSizes)
    {
        stride += std::uint64_t{floats} * sizeof(float);
    }
    const std::uint64_t bytes = data.vertices.size() * sizeof(float);
    const bool pooled = stride != 0 && bytes != 0 && bytes % stride == 0 && !data.indices.empty() && data.instanceAttributeSizes.empty() &&
                        data.lightmapUvs.empty() && data.extraVertexUsage == rhi::BufferUsage::kNone;
    // Un index hors des sommets est une erreur de `Mesh::create` : elle est rendue avant de prendre une place.
    if (!pooled || std::ranges::max(data.indices) >= bytes / stride)
    {
        return Mesh::create(device, data);
    }
    std::uint64_t hash = 14695981039346656037ull;
    for (const std::uint32_t i : data.indices)
    {
        hash = (hash ^ i) * 1099511628211ull;
        hash ^= hash >> 32;
    }
    std::erase_if(families_,
                  [](auto &entry)
                  {
                      std::erase_if(entry.second, [](const auto &block) { return block.expired(); });
                      return entry.second.empty();
                  });
    auto &blocks = families_[Family{&device, data.attributeSizes, bytes, data.indices.size(), hash}];
    std::shared_ptr<Block> block;
    std::shared_ptr<GpuBuffer> indices;
    std::uint64_t held = 0;
    for (const auto &weak : blocks)
    {
        const auto live = weak.lock();
        held += live->used.size();
        indices = live->indices;
        if (live->free > 0)
        {
            block = live;
            break;
        }
    }
    const auto buffer = [&](rhi::BufferUsage usage, std::uint64_t size, std::span<const std::byte> initial, const char *suffix)
    {
        rhi::BufferDesc desc;
        desc.size = size;
        desc.usage = usage | rhi::BufferUsage::kCopyDst | rhi::BufferUsage::kCopySrc;
        desc.debugName = data.name + suffix;
        return GpuBuffer::create(device, desc, initial);
    };
    if (block == nullptr)
    {
        const std::uint64_t capacity = std::clamp<std::uint64_t>(held, 1, std::max<std::uint64_t>(1, kMaxBlockBytes / bytes));
        if (indices == nullptr)
        {
            auto made = buffer(rhi::BufferUsage::kIndex, data.indices.size() * sizeof(std::uint32_t),
                               std::as_bytes(std::span(data.indices)), ".indices");
            if (!made)
            {
                return std::unexpected(made.error());
            }
            indices = std::make_shared<GpuBuffer>(std::move(*made));
        }
        auto vertices = buffer(rhi::BufferUsage::kVertex, bytes * capacity, {}, ".vertices");
        if (!vertices)
        {
            return std::unexpected(vertices.error());
        }
        block = std::make_shared<Block>();
        block->vertices = std::make_shared<GpuBuffer>(std::move(*vertices));
        block->indices = std::move(indices);
        block->used.assign(capacity, false);
        block->free = static_cast<std::uint32_t>(capacity);
        blocks.push_back(block);
    }
    const auto slot = static_cast<std::uint32_t>(std::ranges::find(block->used, false) - block->used.begin());
    if (auto r = block->vertices->update(bytes * slot, std::as_bytes(std::span(data.vertices))); !r)
    {
        return std::unexpected(r.error());
    }
    block->used[slot] = true;
    --block->free;
    MeshPlacement placement;
    placement.vertices = block->vertices;
    placement.indices = block->indices;
    placement.firstVertex = static_cast<std::uint32_t>(slot * (bytes / stride));
    placement.owner = std::make_shared<const Place>(block, slot);
    return Mesh::create(device, data, &placement);
}

} // namespace orosmo::renderer
