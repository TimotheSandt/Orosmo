#include "orosmo/renderer/skinned_geometry.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{
constexpr std::uint64_t kMaxBlockBytes = 64ull << 20; // sous les 128 Mio qu'un tampon de stockage Vulkan permet toujours de lier
// Places non demandées entre deux demandées : refaites avec leur dernière palette (même résultat) plutôt qu'un dispatch de plus.
constexpr std::uint32_t kMaxGap = 4;
} // namespace

const std::shared_ptr<GpuBuffer> &SkinnedGeometry::Output::vertices() const noexcept { return block_->vertices; }

std::uint32_t SkinnedGeometry::Output::firstVertex() const noexcept { return slot_ * geometry_->vertexCount_; }

std::span<glm::mat4> SkinnedGeometry::Output::palette() const noexcept
{
    return std::span(block_->matrices).subspan(std::size_t{slot_} * geometry_->jointCount_, geometry_->jointCount_);
}

SkinnedGeometry::Output::~Output()
{
    block_->used[slot_] = false;
    ++block_->free;
}

SkinnedGeometry::~SkinnedGeometry()
{
    for (const auto &block : blocks_)
    {
        device_->destroy(block->group);
    }
}

core::Result<std::shared_ptr<SkinnedGeometry>> SkinnedGeometry::create(rhi::Device &device, std::shared_ptr<GpuBuffer> rest,
                                                                       std::span<const SkinInfluence> influences, std::uint32_t jointCount,
                                                                       std::string name)
{
    if (rest == nullptr || !rest->valid() || influences.empty() || jointCount == 0 || rest->size() % influences.size() != 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "SkinnedGeometry: rest vertices, influences and joints do not match (" + name + ")");
    }
    std::shared_ptr<SkinnedGeometry> out(new SkinnedGeometry());
    out->device_ = &device;
    out->name_ = std::move(name);
    out->rest_ = std::move(rest);
    out->vertexCount_ = static_cast<std::uint32_t>(influences.size());
    out->jointCount_ = jointCount;
    for (const SkinInfluence &i : influences)
    {
        out->maxJoint_ = std::max({out->maxJoint_, i.joints[0], i.joints[1], i.joints[2], i.joints[3]});
    }
    rhi::BufferDesc desc;
    desc.size = influences.size_bytes();
    desc.usage = rhi::BufferUsage::kStorage;
    desc.debugName = out->name_ + ".influences";
    auto buffer = GpuBuffer::create(device, desc, std::as_bytes(influences));
    if (!buffer)
    {
        return std::unexpected(buffer.error());
    }
    out->influences_ = std::move(*buffer);
    return out;
}

std::size_t SkinnedGeometry::outputCount() const noexcept
{
    std::size_t n = 0;
    for (const auto &block : blocks_)
    {
        n += block->used.size() - block->free;
    }
    return n;
}

core::Result<SkinnedGeometry::Block *> SkinnedGeometry::addBlock()
{
    const std::uint64_t outputBytes = rest_->size();
    std::uint64_t held = 0;
    for (const auto &block : blocks_)
    {
        held += block->used.size();
    }
    const std::uint64_t paletteBytes = std::uint64_t{jointCount_} * sizeof(glm::mat4);
    const std::uint64_t most = std::max<std::uint64_t>(1, kMaxBlockBytes / std::max(outputBytes, paletteBytes));
    const auto capacity = static_cast<std::uint32_t>(std::clamp<std::uint64_t>(held, 1, most));
    auto block = std::make_unique<Block>();
    block->rank = static_cast<std::uint32_t>(blocks_.size());
    rhi::BufferDesc vertices = rest_->desc(); // mêmes usages : sommets, stockage, copies
    vertices.size = outputBytes * capacity;
    vertices.debugName = name_ + ".skinned";
    auto vertexBuffer = GpuBuffer::create(*device_, vertices);
    rhi::BufferDesc palettes;
    palettes.size = paletteBytes * capacity;
    palettes.usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst;
    palettes.debugName = name_ + ".palettes";
    auto paletteBuffer = GpuBuffer::create(*device_, palettes);
    if (!vertexBuffer || !paletteBuffer)
    {
        return std::unexpected(!vertexBuffer ? vertexBuffer.error() : paletteBuffer.error());
    }
    block->vertices = std::make_shared<GpuBuffer>(std::move(*vertexBuffer));
    block->palettes = std::move(*paletteBuffer);
    block->matrices.assign(std::size_t{capacity} * jointCount_, glm::mat4(1.0f));
    rhi::BindGroupDesc group;
    group.debugName = name_ + ".skin";
    group.entries.push_back({.binding = 0, .type = rhi::BindingType::kStorageBuffer, .buffer = rest_->handle()});
    group.entries.push_back({.binding = 1, .type = rhi::BindingType::kStorageBuffer, .buffer = influences_.handle()});
    group.entries.push_back({.binding = 2, .type = rhi::BindingType::kStorageBuffer, .buffer = block->palettes.handle()});
    group.entries.push_back({.binding = 3, .type = rhi::BindingType::kStorageBuffer, .buffer = block->vertices->handle()});
    auto made = device_->createBindGroup(group);
    if (!made)
    {
        return std::unexpected(made.error());
    }
    block->group = *made;
    block->used.assign(capacity, false);
    block->free = capacity;
    blocks_.push_back(std::move(block));
    return blocks_.back().get();
}

core::Result<std::shared_ptr<SkinnedGeometry::Output>> SkinnedGeometry::acquire(std::span<const std::byte> restVertices)
{
    if (restVertices.size() != rest_->size())
    {
        return makeError(ErrorCode::kInvalidArgument, "SkinnedGeometry::acquire: not the rest vertices of this geometry (" + name_ + ")");
    }
    Block *block = nullptr;
    for (const auto &b : blocks_)
    {
        if (b->free > 0)
        {
            block = b.get();
            break;
        }
    }
    if (block == nullptr)
    {
        auto added = addBlock();
        if (!added)
        {
            return std::unexpected(added.error());
        }
        block = *added;
    }
    const auto slot = static_cast<std::uint32_t>(std::ranges::find(block->used, false) - block->used.begin());
    if (auto r = block->vertices->update(rest_->size() * slot, restVertices); !r)
    {
        return std::unexpected(r.error());
    }
    block->used[slot] = true;
    --block->free;
    std::shared_ptr<Output> out(new Output(shared_from_this(), *block, slot));
    std::ranges::fill(out->palette(), glm::mat4(1.0f));
    return out;
}

core::Result<> SkinnedGeometry::dispatch(rhi::CommandEncoder &encoder, PipelineCache &pipelines, const ShaderProgram &program,
                                         std::span<const Output *const> outputs)
{
    if (outputs.empty())
    {
        return {};
    }
    auto pipeline = pipelines.compute(program);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    // Par bloc, dans l'ordre de la première place demandée, puis par place : même ordre d'une exécution à l'autre.
    struct Wanted
    {
        std::uint32_t order;
        const Output *output;
    };
    std::vector<Wanted> wanted;
    wanted.reserve(outputs.size());
    std::vector<const Block *> blocks;
    for (const Output *output : outputs)
    {
        // Les places des copies d'un personnage se suivent : le bloc cherché est le plus souvent parmi les derniers vus.
        auto found = std::find(blocks.rbegin(), blocks.rend(), output->block_);
        if (found == blocks.rend())
        {
            blocks.push_back(output->block_);
            found = blocks.rbegin();
        }
        wanted.push_back({static_cast<std::uint32_t>(blocks.rend() - found) - 1u, output});
    }
    std::ranges::sort(wanted, [](const Wanted &a, const Wanted &b)
                      { return a.order != b.order ? a.order < b.order : a.output->slot_ < b.output->slot_; });

    const std::uint32_t maxRun = std::max(1u, pipelines.device().capabilities().maxComputeWorkGroupCount[1]);
    encoder.beginDebugGroup("anim.skin");
    encoder.bindComputePipeline(*pipeline);
    for (std::size_t i = 0; i < wanted.size();)
    {
        Block &block = *wanted[i].output->block_;
        const SkinnedGeometry &geometry = *wanted[i].output->geometry_;
        const std::uint32_t first = wanted[i].output->slot_;
        std::uint32_t last = first;
        for (++i; i < wanted.size() && wanted[i].output->block_ == &block && wanted[i].output->slot_ - last <= kMaxGap + 1 &&
                  wanted[i].output->slot_ - first < maxRun;
             ++i)
        {
            last = wanted[i].output->slot_;
        }
        const std::uint32_t count = last - first + 1;
        const std::span<const glm::mat4> matrices =
            std::span(block.matrices).subspan(std::size_t{first} * geometry.jointCount_, std::size_t{count} * geometry.jointCount_);
        if (auto r = block.palettes.update(std::uint64_t{first} * geometry.jointCount_ * sizeof(glm::mat4), std::as_bytes(matrices)); !r)
        {
            encoder.endDebugGroup();
            return r;
        }
        encoder.setBindGroup(0, block.group);
        const std::array<std::uint32_t, 2> range{first, geometry.jointCount_};
        encoder.setPushConstants(std::as_bytes(std::span(range)));
        encoder.dispatch((geometry.vertexCount_ + kSkinWorkgroupSize - 1) / kSkinWorkgroupSize, count, 1);
    }
    encoder.endDebugGroup();
    return {};
}

} // namespace orosmo::renderer
