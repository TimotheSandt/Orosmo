#include "orosmo/renderer/half_lighting.hpp"

#include "orosmo/renderer/forward_plus.hpp"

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
    device_->destroy(texture_); // destruction différée par le RHI
    device_->destroy(sampler_);
}

void HalfLighting::frameEnded() noexcept { groups_.frameEnded(); }

core::Result<> HalfLighting::ensure(rhi::Device &device, ShaderLibrary &library, const std::filesystem::path &shaderDirectory,
                                    rhi::Extent2D renderSize, std::uint32_t tiles, bool clustered)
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
    if ((area_ == nullptr || areaClustered_ != clustered) && (tiles & halfTileBit(kHalfAreaTile)) != 0) // G1380, G1423
    {
        auto program = library.loadCompute(shaderDirectory / "area_half.comp", clustered ? forwardPlusDefines() : std::vector<Define>{});
        if (!program)
        {
            return std::unexpected(program.error());
        }
        area_ = *program;
        areaClustered_ = clustered;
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
    declareTile(graph, pipelines, targets, "half.guide", *guide_, kHalfGuideTile);
    return targets;
}

core::Result<> HalfLighting::declareArea(RenderGraph &graph, PipelineCache &pipelines, const HalfLightingTargets &targets)
{
    if (area_ == nullptr || !targets.target.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "HalfLighting: the area light tile was not asked for (ensure)");
    }
    declareTile(graph, pipelines, targets, kHalfAreaPass, *area_, kHalfAreaTile);
    return {};
}

void HalfLighting::declareTile(RenderGraph &graph, PipelineCache &pipelines, const HalfLightingTargets &targets, const char *name,
                               ShaderProgram &program, std::uint32_t tile)
{
    graph
        .addPass(
            name, PassType::kGeneric,
            [this, &pipelines, targets, name, &program, tile](RenderPassContext &ctx) -> core::Result<>
            {
                if (ctx.frame() == nullptr || ctx.frame()->group.isNull())
                {
                    return makeError(ErrorCode::kInvalidArgument, std::string(name) + ": the frame has no group 0 (FrameData)");
                }
                auto pipeline = pipelines.compute(program);
                if (!pipeline)
                {
                    return std::unexpected(pipeline.error());
                }
                rhi::BindGroupDesc desc;
                desc.debugName = name;
                desc.entries = {
                    {.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(targets.depth), .sampler = sampler_},
                    {.binding = 1, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(targets.normals), .sampler = sampler_},
                    {.binding = 2, .type = rhi::BindingType::kStorageImage, .texture = ctx.texture(targets.target)}};
                auto group = groups_.get(*device_, desc);
                if (!group)
                {
                    return std::unexpected(group.error());
                }
                const HalfLightingPush push = halfLightingPush(tileSize_, tile);
                rhi::CommandEncoder &e = ctx.encoder();
                e.bindComputePipeline(*pipeline);
                e.setBindGroup(0, ctx.frame()->group);
                e.setBindGroup(1, *group);
                e.setPushConstants(std::as_bytes(std::span(&push, 1)));
                e.dispatch((tileSize_.width + kHalfWorkgroup - 1) / kHalfWorkgroup,
                           (tileSize_.height + kHalfWorkgroup - 1) / kHalfWorkgroup, 1);
                return {};
            })
        .read(targets.depth)
        .read(targets.normals)
        .write(targets.target);
}

} // namespace orosmo::renderer
