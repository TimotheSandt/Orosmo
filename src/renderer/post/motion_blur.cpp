// REN-20a (M10 bis L2) : flou de mouvement par objet (`MotionBlurFeature`), reconstruction de McGuire et al. 2012, et ses
// références CPU (vecteur de flou, TileMax, NeighborMax). Voir include/orosmo/renderer/camera_effects.hpp.
#include "orosmo/renderer/camera_effects.hpp"

#include <algorithm>
#include <cmath>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr rhi::Format kColorFormat = rhi::Format::kRGBA16Float;
constexpr rhi::Format kTileFormat = rhi::Format::kRG16Float; // demi-vecteur (pixels)

template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }

float clampedShutter(const MotionBlurSettings &s) { return std::clamp(s.shutter, 0.0f, 1.0f); }
float clampedMaxBlur(const MotionBlurSettings &s) { return std::clamp(s.maxBlurPixels, 2.0f, 128.0f); }

// Le plus long de `candidate` et `best` (strictement : à égalité, le premier gardé).
void keepLongest(glm::vec2 &best, const glm::vec2 &candidate)
{
    if (glm::dot(candidate, candidate) > glm::dot(best, best))
    {
        best = candidate;
    }
}

} // namespace

// ── Références CPU ──────────────────────────────────────────────────────────────────────────────────────────────────

glm::vec2 motionBlurVector(const glm::vec2 &motion, float width, float height, const MotionBlurSettings &settings) noexcept
{
    // Mouvement = (NDC courant − NDC précédent) / 2 = déplacement en uv ; v descend quand y NDC monte (repère A26).
    glm::vec2 v = glm::vec2(motion.x * width, -motion.y * height) * clampedShutter(settings);
    const float length = glm::length(v);
    const float maxBlur = clampedMaxBlur(settings);
    if (length > maxBlur)
    {
        v *= maxBlur / length;
    }
    return v;
}

std::uint32_t motionBlurTileSize(const MotionBlurSettings &settings) noexcept
{
    return std::max(static_cast<std::uint32_t>(std::ceil(0.5f * clampedMaxBlur(settings))), 1u);
}

std::vector<glm::vec2> motionBlurTileMax(std::span<const glm::vec2> halfVectors, std::uint32_t width, std::uint32_t height,
                                         std::uint32_t tileSize)
{
    const std::uint32_t k = std::max(tileSize, 1u);
    const std::uint32_t tilesX = (width + k - 1) / k;
    const std::uint32_t tilesY = (height + k - 1) / k;
    std::vector<glm::vec2> tiles(static_cast<std::size_t>(tilesX) * tilesY, glm::vec2(0.0f));
    if (halfVectors.size() < static_cast<std::size_t>(width) * height)
    {
        return tiles;
    }
    for (std::uint32_t ty = 0; ty < tilesY; ++ty)
    {
        for (std::uint32_t tx = 0; tx < tilesX; ++tx)
        {
            glm::vec2 &best = tiles[static_cast<std::size_t>(ty) * tilesX + tx];
            for (std::uint32_t y = ty * k; y < std::min((ty + 1) * k, height); ++y)
            {
                for (std::uint32_t x = tx * k; x < std::min((tx + 1) * k, width); ++x)
                {
                    keepLongest(best, halfVectors[static_cast<std::size_t>(y) * width + x]);
                }
            }
        }
    }
    return tiles;
}

std::vector<glm::vec2> motionBlurNeighborMax(std::span<const glm::vec2> tiles, std::uint32_t tilesX, std::uint32_t tilesY)
{
    std::vector<glm::vec2> out(static_cast<std::size_t>(tilesX) * tilesY, glm::vec2(0.0f));
    if (tiles.size() < out.size())
    {
        return out;
    }
    for (std::uint32_t ty = 0; ty < tilesY; ++ty)
    {
        for (std::uint32_t tx = 0; tx < tilesX; ++tx)
        {
            glm::vec2 &best = out[static_cast<std::size_t>(ty) * tilesX + tx];
            for (int dy = -1; dy <= 1; ++dy)
            {
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const auto x = static_cast<std::uint32_t>(std::clamp(static_cast<int>(tx) + dx, 0, static_cast<int>(tilesX) - 1));
                    const auto y = static_cast<std::uint32_t>(std::clamp(static_cast<int>(ty) + dy, 0, static_cast<int>(tilesY) - 1));
                    keepLongest(best, tiles[static_cast<std::size_t>(y) * tilesX + x]);
                }
            }
        }
    }
    return out;
}

// ── MotionBlurFeature ───────────────────────────────────────────────────────────────────────────────────────────────

core::Result<std::unique_ptr<MotionBlurFeature>> MotionBlurFeature::create(std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "MotionBlurFeature::create: null context");
    }
    std::unique_ptr<MotionBlurFeature> feature(new MotionBlurFeature(std::move(context)));
    const std::pair<std::shared_ptr<ShaderProgram> *, const char *> programs[] = {
        {&feature->tiles_, "motion_blur_tiles.frag"},
        {&feature->neighbor_, "motion_blur_neighbor.frag"},
        {&feature->reconstruct_, "motion_blur_reconstruct.frag"},
    };
    for (const auto &[slot, file] : programs)
    {
        auto program = feature->context_->fullscreenProgram(file);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        *slot = *program;
    }
    return feature;
}

core::Result<> MotionBlurFeature::prepare(const FrameData &frame)
{
    const bool perspective = frame.proj[2][3] != 0.0f;
    depthParams_ = glm::vec4(frame.proj[3][2], frame.proj[2][2], perspective ? 1.0f : 0.0f, 0.0f);
    return {};
}

core::Result<> MotionBlurFeature::declare(RenderGraphBuilder &builder)
{
    const RgTexture motion = builder.aov(Aov::kMotion);
    const RgTexture depth = builder.resources().sceneDepth;
    if (!motion.valid() || !depth.valid())
    {
        return makeError(ErrorCode::kUnsupported, "MotionBlurFeature: the scene pass has no motion vectors (requiredAovs) or no depth");
    }
    const rhi::Extent2D size = builder.resources().renderSize;
    const std::uint32_t k = motionBlurTileSize(settings_);
    const rhi::Extent2D tileSize{std::max((size.width + k - 1) / k, 1u), std::max((size.height + k - 1) / k, 1u)};
    struct Push
    {
        glm::vec4 params;
        glm::vec4 depth;
    } push{{clampedShutter(settings_), clampedMaxBlur(settings_), static_cast<float>(k),
            static_cast<float>(std::clamp(settings_.sampleCount, 4u, 64u))},
           depthParams_};

    RenderGraph &graph = builder.graph();
    const RgTexture scene = builder.resources().sceneColor;
    const RgTexture rows = graph.createTexture("post.motion-blur.tiles-x", {.format = kTileFormat, .size = {tileSize.width, size.height}});
    const RgTexture tiles = graph.createTexture("post.motion-blur.tiles", {.format = kTileFormat, .size = tileSize});
    const RgTexture neighbor = graph.createTexture("post.motion-blur.neighbor", {.format = kTileFormat, .size = tileSize});
    const RgTexture out = graph.createTexture("post.motion-blur.out", {.format = kColorFormat, .size = size});

    // Passe plein écran : `program`, une cible `format`, entrées (liaison i = texture i, au plus proche).
    auto draw = [this](RenderPassContext &ctx, const ShaderProgram &program, rhi::Format format, std::initializer_list<RgTexture> inputs,
                       std::span<const std::byte> bytes) -> core::Result<>
    {
        auto pipeline = fullscreenPipeline(program, format);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        rhi::BindGroupDesc desc;
        std::uint32_t binding = 0;
        for (const RgTexture input : inputs)
        {
            desc.entries.push_back({.binding = binding++,
                                    .type = rhi::BindingType::kSampledTexture,
                                    .texture = ctx.texture(input),
                                    .sampler = context_->nearestSampler()});
        }
        desc.debugName = program.name();
        auto group = frameGroup(desc);
        if (!group)
        {
            return std::unexpected(group.error());
        }
        ctx.encoder().setPipeline(*pipeline);
        ctx.encoder().setBindGroup(1, *group);
        if (!bytes.empty())
        {
            ctx.encoder().setPushConstants(bytes);
        }
        ctx.encoder().draw(3);
        return {};
    };

    // TileMax séparable : K pixels d'une ligne, puis K lignes (2K lectures par tuile au lieu de K²).
    const glm::vec4 rowsPush(push.params.x, push.params.y, push.params.z, 0.0f);
    const glm::vec4 columnsPush(push.params.x, push.params.y, push.params.z, 1.0f);
    graph
        .addPass("post.motion-blur.tiles-x", PassType::kRaster, [this, draw, motion, rowsPush](RenderPassContext &ctx)
                 { return draw(ctx, *tiles_, kTileFormat, {motion}, asBytes(rowsPush)); })
        .read(motion)
        .writeColor(rows, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.motion-blur.tiles", PassType::kRaster, [this, draw, rows, columnsPush](RenderPassContext &ctx)
                 { return draw(ctx, *tiles_, kTileFormat, {rows}, asBytes(columnsPush)); })
        .read(rows)
        .writeColor(tiles, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.motion-blur.neighbor", PassType::kRaster,
                 [this, draw, tiles](RenderPassContext &ctx) { return draw(ctx, *neighbor_, kTileFormat, {tiles}, {}); })
        .read(tiles)
        .writeColor(neighbor, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.motion-blur.reconstruct", PassType::kRaster,
                 [this, draw, scene, motion, depth, neighbor, push](RenderPassContext &ctx) -> core::Result<>
                 {
                     auto depthDesc = context_->device().textureDesc(ctx.texture(depth));
                     if (!depthDesc || !rhi::hasFlag(depthDesc->usage, rhi::TextureUsage::kSampled))
                     {
                         return makeError(ErrorCode::kUnsupported,
                                          "MotionBlurFeature: the scene depth is not sampled (setDepthAsTextureEnabled)");
                     }
                     return draw(ctx, *reconstruct_, kColorFormat, {scene, motion, depth, neighbor}, asBytes(push));
                 })
        .read(scene)
        .read(motion)
        .read(depth)
        .read(neighbor)
        .writeColor(out, rhi::LoadOp::kDontCare);
    declareCopyToScene(builder, "post.motion-blur.copy", out);
    return {};
}

} // namespace orosmo::renderer
