#include "orosmo/renderer/half_lighting.hpp"

#include <algorithm>
#include <bit>
#include <span>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

rhi::Extent2D halfTileSize(rhi::Extent2D size) noexcept
{
    return {std::max((size.width + 1) / 2, 1u), std::max((size.height + 1) / 2, 1u)};
}

std::uint32_t halfTileCount(std::uint32_t tiles) noexcept { return static_cast<std::uint32_t>(std::bit_width(tiles)); }

HalfLightingPush halfLightingPush(rhi::Extent2D tileSize, std::uint32_t tile) noexcept
{
    return {.tileWidth = tileSize.width, .tileHeight = tileSize.height, .offsetX = tile * tileSize.width};
}

HalfLighting::~HalfLighting()
{
    if (device_ == nullptr)
    {
        return;
    }
    frameEnded();
    device_->destroy(texture_); // destruction différée par le RHI
    device_->destroy(sampler_);
}

void HalfLighting::frameEnded() noexcept
{
    for (const rhi::BindGroupHandle group : groups_)
    {
        device_->destroy(group);
    }
    groups_.clear();
}

core::Result<> HalfLighting::ensure(rhi::Device &device, ShaderLibrary &library, const std::filesystem::path &shaderDirectory,
                                    rhi::Extent2D renderSize, std::uint32_t tiles)
{
    device_ = &device;
    if (guide_ == nullptr)
    {
        auto program = library.loadCompute(shaderDirectory / "half_guide.comp");
        if (!program)
        {
            return std::unexpected(program.error());
        }
        guide_ = *program;
    }
    if (sampler_.isNull())
    {
        rhi::SamplerDesc desc;
        desc.minFilter = rhi::Filter::kNearest;
        desc.magFilter = rhi::Filter::kNearest;
        desc.mipFilter = rhi::Filter::kNearest;
        desc.addressU = rhi::AddressMode::kClampToEdge;
        desc.addressV = rhi::AddressMode::kClampToEdge;
        desc.debugName = "scene.half";
        auto sampler = device.createSampler(desc);
        if (!sampler)
        {
            return std::unexpected(sampler.error());
        }
        sampler_ = *sampler;
    }
    const rhi::Extent2D tile = halfTileSize(renderSize);
    const std::uint32_t count = halfTileCount(tiles);
    if (!texture_.isNull() && tile.width == tileSize_.width && tile.height == tileSize_.height && count == tileCount_)
    {
        return {};
    }
    rhi::TextureDesc desc;
    desc.format = rhi::Format::kRGBA16Float;
    desc.size = {tile.width * count, tile.height, 1};
    desc.usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kStorage;
    desc.debugName = "scene.half";
    auto texture = device.createTexture(desc);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    device.destroy(texture_); // une image en vol a pu la lire : destruction différée par le RHI
    texture_ = *texture;
    tileSize_ = tile;
    tileCount_ = count;
    return {};
}

core::Result<HalfLightingTargets> HalfLighting::declareGuide(RenderGraph &graph, PipelineCache &pipelines, RgTexture depth,
                                                             RgTexture normals)
{
    if (texture_.isNull() || !depth.valid() || !normals.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "HalfLighting: no texture, or no depth and normals from the depth prepass");
    }
    HalfLightingTargets targets{.target = graph.importTexture("scene.half", texture_,
                                                              {.format = rhi::Format::kRGBA16Float,
                                                               .size = {tileSize_.width * tileCount_, tileSize_.height},
                                                               .usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kStorage}),
                                .depth = depth,
                                .normals = normals,
                                .sampler = sampler_,
                                .tileSize = tileSize_};
    graph
        .addPass(
            "half.guide", PassType::kGeneric,
            [this, &pipelines, targets](RenderPassContext &ctx) -> core::Result<>
            {
                if (ctx.frame() == nullptr || ctx.frame()->group.isNull())
                {
                    return makeError(ErrorCode::kInvalidArgument, "half.guide: the frame has no group 0 (FrameData)");
                }
                auto pipeline = pipelines.compute(*guide_);
                if (!pipeline)
                {
                    return std::unexpected(pipeline.error());
                }
                rhi::BindGroupDesc desc;
                desc.debugName = "half.guide";
                desc.entries = {
                    {.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(targets.depth), .sampler = sampler_},
                    {.binding = 1, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(targets.normals), .sampler = sampler_},
                    {.binding = 2, .type = rhi::BindingType::kStorageImage, .texture = ctx.texture(targets.target)}};
                auto group = device_->createBindGroup(desc);
                if (!group)
                {
                    return std::unexpected(group.error());
                }
                groups_.push_back(*group);
                const HalfLightingPush push = halfLightingPush(tileSize_, kHalfGuideTile);
                rhi::CommandEncoder &e = ctx.encoder();
                e.bindComputePipeline(*pipeline);
                e.setBindGroup(0, ctx.frame()->group);
                e.setBindGroup(1, *group);
                e.setPushConstants(std::as_bytes(std::span(&push, 1)));
                e.dispatch((tileSize_.width + kHalfWorkgroup - 1) / kHalfWorkgroup,
                           (tileSize_.height + kHalfWorkgroup - 1) / kHalfWorkgroup, 1);
                return {};
            })
        .read(depth)
        .read(normals)
        .write(targets.target);
    return targets;
}

} // namespace orosmo::renderer
