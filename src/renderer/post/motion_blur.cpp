// REN-20a (M10 bis L2) : flou de mouvement par objet (`MotionBlurFeature`), reconstruction de McGuire et al. 2012, et ses
// références CPU (vecteur de flou, TileMax, NeighborMax). Voir include/orosmo/renderer/camera_effects.hpp.
#include "orosmo/renderer/camera_effects.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr rhi::Format kColorFormat = rhi::Format::kRGBA16Float;
constexpr rhi::Format kTileFormat = rhi::Format::kRGBA16Float; // demi-vecteur le plus long, longueur du plus court (pixels)
constexpr std::uint32_t kSquarePixels = 64;                    // côté visé des carrés dessinés (motion_blur_squares.vert)

constexpr std::uint32_t kSmallestSquareTile = 4; // tuiles plus petites : choisir les carrés coûterait plus que l'image entière

std::uint32_t squareTiles(std::uint32_t tileSize) { return std::max(kSquarePixels / tileSize, 1u); }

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
    struct Program
    {
        std::shared_ptr<ShaderProgram> *slot;
        const char *fragment;
        const char *vertex;
    };
    const Program programs[] = {
        {&feature->tiles_, "motion_blur_tiles.frag", nullptr},
        {&feature->neighbor_, "motion_blur_neighbor.frag", nullptr},
        {&feature->reconstruct_, "motion_blur_reconstruct.frag", nullptr},
        {&feature->reconstructSquares_, "motion_blur_reconstruct.frag", "motion_blur_squares.vert"},
        {&feature->apply_, "motion_blur_apply.frag", "motion_blur_squares.vert"},
    };
    for (const auto &[slot, file, vertex] : programs)
    {
        const std::filesystem::path post = feature->context_->shaderDirectory() / "post";
        auto program = vertex == nullptr ? feature->context_->fullscreenProgram(file)
                                         : feature->context_->library().loadGraphics(post / vertex, post / file);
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
    glm::mat4 projection = frame.proj;
    projection[2][0] = 0.0f; // décalage de sous-pixel (TAA) : ne compte pas dans les vecteurs de mouvement
    projection[2][1] = 0.0f;
    cameraStill_ = frame.view == lastView_ && projection == lastProjection_ && frame.cameraWorldHigh == lastCameraHigh_ &&
                   frame.cameraWorldLow == lastCameraLow_;
    lastView_ = frame.view;
    lastProjection_ = projection;
    lastCameraHigh_ = frame.cameraWorldHigh;
    lastCameraLow_ = frame.cameraWorldLow;
    return {};
}

std::optional<std::uint64_t> MotionBlurFeature::declareSignature() const
{
    // Le reste des réglages et la caméra sont lus à l'exécution (`constants`).
    return mixPassSignature(motionBlurTileSize(settings_), std::uint64_t{cameraStill_ ? 1u : 0u});
}

MotionBlurFeature::Push MotionBlurFeature::constants(rhi::Extent2D size) const
{
    const std::uint32_t k = motionBlurTileSize(settings_);
    return {.params = {clampedShutter(settings_), clampedMaxBlur(settings_), static_cast<float>(k),
                       static_cast<float>(std::clamp(settings_.sampleCount, 4u, 64u))},
            .depth = depthParams_,
            .squares = {static_cast<float>(squareTiles(k)), 1.0f / static_cast<float>(size.width), 1.0f / static_cast<float>(size.height),
                        0.0f}};
}

core::Result<> MotionBlurFeature::draw(RenderPassContext &ctx, const ShaderProgram &program, rhi::Format format,
                                       std::initializer_list<Input> inputs, const Push &push, std::uint32_t vertices)
{
    auto pipeline = fullscreenPipeline(program, format);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    rhi::BindGroupDesc desc;
    for (const Input &input : inputs)
    {
        desc.entries.push_back({.binding = input.binding,
                                .type = rhi::BindingType::kSampledTexture,
                                .texture = ctx.texture(input.texture),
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
    if (&program != neighbor_.get()) // le seul sans constantes
    {
        ctx.encoder().setPushConstants(asBytes(push));
    }
    ctx.encoder().draw(vertices);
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

    RenderGraph &graph = builder.graph();
    const RgTexture scene = builder.resources().sceneColor;
    const RgTexture rows = graph.createTexture("post.motion-blur.tiles-x", {.format = kTileFormat, .size = {tileSize.width, size.height}});
    const RgTexture tiles = graph.createTexture("post.motion-blur.tiles", {.format = kTileFormat, .size = tileSize});
    const RgTexture neighbor = graph.createTexture("post.motion-blur.neighbor", {.format = kTileFormat, .size = tileSize});
    // TileMax séparable : K pixels d'une ligne, puis K lignes. Une seule passe sur K × K pixels est deux fois plus lente (G1444) : trop peu
    // de pixels à la fois, chacun attend ses lectures.
    graph
        .addPass("post.motion-blur.tiles-x", PassType::kRaster,
                 [this, motion, size](RenderPassContext &ctx) { return draw(ctx, *tiles_, kTileFormat, {{0, motion}}, constants(size)); })
        .read(motion)
        .writeColor(rows, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.motion-blur.tiles", PassType::kRaster,
                 [this, rows, size](RenderPassContext &ctx)
                 {
                     Push push = constants(size);
                     push.squares.w = 1.0f;
                     return draw(ctx, *tiles_, kTileFormat, {{0, rows}}, push);
                 })
        .read(rows)
        .writeColor(tiles, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.motion-blur.neighbor", PassType::kRaster,
                 [this, tiles, size](RenderPassContext &ctx) { return draw(ctx, *neighbor_, kTileFormat, {{0, tiles}}, constants(size)); })
        .read(tiles)
        .writeColor(neighbor, rhi::LoadOp::kDontCare);

    // G1444 : caméra immobile, seuls les carrés où un objet bouge sont reconstruits, dans une texture à part, puis remis dans la scène.
    // Caméra qui bouge : toute l'image bouge, une seule passe la reconstruit dans la couleur de rechange de la scène.
    const bool squares = cameraStill_ && k >= kSmallestSquareTile;
    const std::uint32_t side = squareTiles(k);
    const std::uint32_t vertices =
        squares ? 6 * ((tileSize.width + side - 1) / side) * ((tileSize.height + side - 1) / side) : std::uint32_t{3};
    const RgTexture out = squares ? graph.createTexture("post.motion-blur.squares", {.format = kColorFormat, .size = size})
                                  : sceneOutput(builder, "post.motion-blur.out");
    graph
        .addPass("post.motion-blur.reconstruct", PassType::kRaster,
                 [this, scene, motion, depth, neighbor, size, squares, vertices](RenderPassContext &ctx) -> core::Result<>
                 {
                     auto depthDesc = context_->device().textureDesc(ctx.texture(depth));
                     if (!depthDesc || !rhi::hasFlag(depthDesc->usage, rhi::TextureUsage::kSampled))
                     {
                         return makeError(ErrorCode::kUnsupported,
                                          "MotionBlurFeature: the scene depth is not sampled (setDepthAsTextureEnabled)");
                     }
                     return draw(ctx, squares ? *reconstructSquares_ : *reconstruct_, kColorFormat,
                                 {{0, scene}, {1, motion}, {2, depth}, {3, neighbor}}, constants(size), vertices);
                 })
        .read(scene)
        .read(motion)
        .read(depth)
        .read(neighbor)
        .writeColor(out, rhi::LoadOp::kDontCare);
    if (!squares)
    {
        declareCopyToScene(builder, "post.motion-blur.copy", out);
        return {};
    }
    graph
        .addPass("post.motion-blur.copy", PassType::kRaster, [this, scene, out, neighbor, size, vertices](RenderPassContext &ctx)
                 { return draw(ctx, *apply_, ctx.desc(scene).format, {{0, out}, {3, neighbor}}, constants(size), vertices); })
        .read(out)
        .read(neighbor)
        .writeColor(scene, rhi::LoadOp::kLoad);
    return {};
}

} // namespace orosmo::renderer
