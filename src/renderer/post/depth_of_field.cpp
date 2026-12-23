// REN-20a (M10 bis L2) : profondeur de champ (`DepthOfFieldFeature`), références CPU du cercle de confusion, et enregistrement des
// effets de caméra (`addCameraEffects`). Le flou de mouvement est dans motion_blur.cpp. Voir include/orosmo/renderer/camera_effects.hpp.
#include "orosmo/renderer/camera_effects.hpp"

#include "orosmo/renderer/scene_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr rhi::Format kColorFormat = rhi::Format::kRGBA16Float;           // demi-résolution (couleur + CoC), champs, tuiles
constexpr std::uint32_t kTilePixels = 2 * DepthOfFieldFeature::kTileSize; // une tuile en pixels de rendu
constexpr std::uint32_t kSquareTiles = 4;                                 // tuiles par côté d'un carré dessiné (dof_squares.vert)
constexpr float kNoCoc = -1000.0f; // CoC du champ du pixel hors des carrés flous : écarté par l'agrandissement bilatéral

template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }

rhi::Extent2D divideUp(rhi::Extent2D size, std::uint32_t by)
{
    return {std::max((size.width + by - 1) / by, 1u), std::max((size.height + by - 1) / by, 1u)};
}

} // namespace

// ── Cercle de confusion (références CPU) ────────────────────────────────────────────────────────────────────────────

float thinLensCocDiameter(float distance, float focusDistance, float aperture, float focalLengthMm) noexcept
{
    const float z = distance * 1000.0f; // mm
    const float s = focusDistance * 1000.0f;
    const float f = focalLengthMm;
    if (z <= 0.0f || s <= f || aperture <= 0.0f || f <= 0.0f)
    {
        return 0.0f;
    }
    // c = A · f · (z − S) / (z · (S − f)), A = f / N (signe : négatif devant la mise au point).
    return (f / aperture) * f * (z - s) / (z * (s - f));
}

float focalLengthFromProjection(float projYScale, float sensorHeightMm) noexcept
{
    // proj[1][1] = 1 / tan(fov / 2) et tan(fov / 2) = (hauteur du capteur / 2) / focale.
    return 0.5f * sensorHeightMm * projYScale;
}

DofCoc depthOfFieldCoc(const DepthOfFieldSettings &settings, float projYScale, float imageHeight) noexcept
{
    DofCoc coc;
    const float sensor = std::max(settings.sensorHeight, 1e-3f);
    coc.focalLength = settings.focalLength > 0.0f ? settings.focalLength : focalLengthFromProjection(projYScale, sensor);
    coc.maxRadius = std::clamp(settings.maxCocRadius, 1.0f, 64.0f);
    const float f = coc.focalLength;
    // Mise au point au moins un millimètre au-delà de la focale (sinon l'image est derrière l'infini).
    const float s = std::max(settings.focusDistance * 1000.0f, f + 1.0f);
    coc.focusDistance = s / 1000.0f;
    if (f <= 0.0f || settings.aperture <= 0.0f || imageHeight <= 0.0f)
    {
        coc.scale = 0.0f;
        return coc;
    }
    // Rayon (pixels) = ½ · c · hauteur image / hauteur capteur, et c = f² / (N (S − f)) · (1 − S / z).
    coc.scale = 0.5f * (imageHeight / sensor) * f * f / (settings.aperture * (s - f));
    return coc;
}

float dofCocRadius(const DofCoc &coc, float distance) noexcept
{
    return std::clamp(coc.scale * (1.0f - coc.focusDistance / std::max(distance, 1e-6f)), -coc.maxRadius, coc.maxRadius);
}

// ── DepthOfFieldFeature ─────────────────────────────────────────────────────────────────────────────────────────────

core::Result<std::unique_ptr<DepthOfFieldFeature>> DepthOfFieldFeature::create(std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "DepthOfFieldFeature::create: null context");
    }
    std::unique_ptr<DepthOfFieldFeature> feature(new DepthOfFieldFeature(std::move(context)));
    struct Program
    {
        std::shared_ptr<ShaderProgram> *slot;
        const char *fragment;
        const char *vertex;
        std::vector<Define> defines;
    };
    const Program programs[] = {
        {&feature->setup_, "dof_setup.frag", nullptr, {}},
        {&feature->tiles_, "dof_tiles.frag", nullptr, {}},
        {&feature->dilate_, "dof_dilate.frag", nullptr, {}},
        {&feature->gather_, "dof_gather.frag", "dof_squares.vert", {}},
        {&feature->composite_, "dof_composite.frag", "dof_squares.vert", {{"OROSMO_DOF_REACH", "1"}}},
    };
    for (const auto &[slot, file, vertex, defines] : programs)
    {
        const std::filesystem::path post = feature->context_->shaderDirectory() / "post";
        auto program = vertex == nullptr ? feature->context_->fullscreenProgram(file)
                                         : feature->context_->library().loadGraphics(post / vertex, post / file, defines);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        *slot = *program;
    }
    return feature;
}

core::Result<> DepthOfFieldFeature::prepare(const FrameData &frame)
{
    const bool perspective = frame.proj[2][3] != 0.0f;
    projYScale_ = perspective ? frame.proj[1][1] : 0.0f;
    depthParams_ = glm::vec4(frame.proj[3][2], frame.proj[2][2], perspective ? 1.0f : 0.0f, 0.0f);
    return {};
}

std::optional<std::uint64_t> DepthOfFieldFeature::declareSignature() const
{
    return projYScale_ > 0.0f ? 1 : 0; // réglages et caméra lus à l'exécution (`constants`) ; seule l'absence de lentille change les passes
}

DepthOfFieldFeature::Push DepthOfFieldFeature::constants(rhi::Extent2D size) const
{
    const DofCoc coc = depthOfFieldCoc(settings_, projYScale_, static_cast<float>(size.height));
    return {.coc = {coc.scale, coc.focusDistance, coc.maxRadius, 0.0f},
            .depth = depthParams_,
            .params = {static_cast<float>(std::clamp(settings_.sampleCount, 8u, 128u)), static_cast<float>(kTileSize),
                       std::ceil(coc.maxRadius / static_cast<float>(kTilePixels)), 0.0f},
            .target = {1.0f / static_cast<float>(size.width), 1.0f / static_cast<float>(size.height), 0.0f, 0.0f}};
}

core::Result<> DepthOfFieldFeature::draw(RenderPassContext &ctx, const ShaderProgram &program, std::initializer_list<rhi::Format> targets,
                                         std::initializer_list<Input> inputs, const Push &push, std::uint32_t vertices)
{
    GraphicsState state;
    state.raster.cull = rhi::CullMode::kNone;
    state.colorTargets.clear(); // une cible RGBA8 par défaut
    for (const rhi::Format format : targets)
    {
        state.colorTargets.push_back(rhi::ColorTargetState{.format = format});
    }
    if (&program == composite_.get()) // par-dessus la scène : source + scène × (1 − alpha), alpha de la scène intact
    {
        state.colorTargets.front().blend = {true,
                                            rhi::BlendFactor::kOne,
                                            rhi::BlendFactor::kOneMinusSrcAlpha,
                                            rhi::BlendOp::kAdd,
                                            rhi::BlendFactor::kZero,
                                            rhi::BlendFactor::kOne,
                                            rhi::BlendOp::kAdd};
        state.colorTargets.front().writeMask = rhi::ColorWriteMask::kR | rhi::ColorWriteMask::kG | rhi::ColorWriteMask::kB;
    }
    state.debugName = program.name();
    auto pipeline = context_->pipelines().graphics(program, state);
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
                                .sampler = input.linear ? context_->linearSampler() : context_->nearestSampler()});
    }
    desc.debugName = program.name();
    auto group = frameGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    ctx.encoder().setPipeline(*pipeline);
    ctx.encoder().setBindGroup(1, *group);
    ctx.encoder().setPushConstants(asBytes(push));
    ctx.encoder().draw(vertices);
    return {};
}

core::Result<> DepthOfFieldFeature::declare(RenderGraphBuilder &builder)
{
    const RgTexture depth = builder.resources().sceneDepth;
    if (!depth.valid())
    {
        return makeError(ErrorCode::kUnsupported, "DepthOfFieldFeature: the scene has no depth");
    }
    const rhi::Extent2D size = builder.resources().renderSize;
    if (projYScale_ <= 0.0f)
    {
        lastCoc_ = {};
        return {}; // caméra orthographique : pas de lentille, pas de profondeur de champ (G1034)
    }

    RenderGraph &graph = builder.graph();
    // L'effet filtre la couleur de la scène et s'y mélange : ni l'un ni l'autre n'est garanti sur RGBA32F (règle 11). Dans ce format, il
    // travaille sur une copie RGBA16F, remise dans la scène à la fin.
    const RgTexture sceneColor = builder.resources().sceneColor;
    const bool onCopy = builder.resources().sceneFormat == rhi::Format::kRGBA32Float;
    const RgTexture scene = onCopy ? graph.createTexture("post.dof.scene", {.format = kColorFormat, .size = size}) : sceneColor;
    if (onCopy)
    {
        graph
            .addPass("post.dof.scene", PassType::kRaster, [this, sceneColor](RenderPassContext &ctx)
                     { return context_->blit().draw(ctx.encoder(), ctx.texture(sceneColor), context_->nearestSampler(), kColorFormat); })
            .read(sceneColor)
            .writeColor(scene, rhi::LoadOp::kDontCare);
    }
    const rhi::Extent2D halfSize = divideUp(size, 2);
    const rhi::Extent2D tileSize = divideUp(halfSize, kTileSize);
    const RgTexture setup = graph.createTexture("post.dof.setup", {.format = kColorFormat, .size = halfSize});
    const rhi::Extent2D rowsSize{tileSize.width, halfSize.height};
    const RgTexture rowsHigh = graph.createTexture("post.dof.tiles-x.high", {.format = kColorFormat, .size = rowsSize});
    const RgTexture rowsLow = graph.createTexture("post.dof.tiles-x.low", {.format = kColorFormat, .size = rowsSize});
    const RgTexture tileHigh = graph.createTexture("post.dof.tiles.high", {.format = kColorFormat, .size = tileSize});
    const RgTexture tileLow = graph.createTexture("post.dof.tiles.low", {.format = kColorFormat, .size = tileSize});
    const RgTexture classes = graph.createTexture("post.dof.dilated", {.format = kColorFormat, .size = tileSize});
    const RgTexture nearField = graph.createTexture("post.dof.near", {.format = kColorFormat, .size = halfSize});
    const RgTexture ownField = graph.createTexture("post.dof.own", {.format = kColorFormat, .size = halfSize});
    // `gather` et `composite` : six sommets par carré de tuiles, réduits à un point quand rien n'y est flou (dof_squares.vert).
    const rhi::Extent2D squares = divideUp(tileSize, kSquareTiles);
    const std::uint32_t squareVertices = 6 * squares.width * squares.height;

    graph
        .addPass("post.dof.setup", PassType::kRaster,
                 [this, scene, depth, size](RenderPassContext &ctx) -> core::Result<>
                 {
                     // La profondeur doit être échantillonnable (addCameraEffects : SceneRenderer::setDepthAsTextureEnabled).
                     auto depthDesc = context_->device().textureDesc(ctx.texture(depth));
                     if (!depthDesc || !rhi::hasFlag(depthDesc->usage, rhi::TextureUsage::kSampled))
                     {
                         return makeError(ErrorCode::kUnsupported,
                                          "DepthOfFieldFeature: the scene depth is not sampled (setDepthAsTextureEnabled)");
                     }
                     lastCoc_ = depthOfFieldCoc(settings_, projYScale_, static_cast<float>(size.height));
                     return draw(ctx, *setup_, {kColorFormat}, {{0, scene, true}, {1, depth}}, constants(size));
                 })
        .read(scene)
        .read(depth)
        .writeColor(setup, rhi::LoadOp::kDontCare);
    // Tuiles en deux temps : huit pixels d'une ligne, puis huit lignes (assez de pixels à la fois pour que les lectures se recouvrent).
    graph
        .addPass("post.dof.tiles-x", PassType::kRaster, [this, setup, size](RenderPassContext &ctx)
                 { return draw(ctx, *tiles_, {kColorFormat, kColorFormat}, {{0, setup}, {1, setup}}, constants(size)); })
        .read(setup)
        .writeColor(rowsHigh, rhi::LoadOp::kDontCare)
        .writeColor(rowsLow, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.dof.tiles", PassType::kRaster,
                 [this, rowsHigh, rowsLow, size](RenderPassContext &ctx)
                 {
                     Push push = constants(size);
                     push.params.w = 1.0f;
                     return draw(ctx, *tiles_, {kColorFormat, kColorFormat}, {{0, rowsHigh}, {1, rowsLow}}, push);
                 })
        .read(rowsHigh)
        .read(rowsLow)
        .writeColor(tileHigh, rhi::LoadOp::kDontCare)
        .writeColor(tileLow, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.dof.dilate", PassType::kRaster, [this, tileHigh, tileLow, size](RenderPassContext &ctx)
                 { return draw(ctx, *dilate_, {kColorFormat}, {{0, tileHigh}, {1, tileLow}}, constants(size)); })
        .read(tileHigh)
        .read(tileLow)
        .writeColor(classes, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.dof.gather", PassType::kRaster,
                 [this, setup, classes, size, halfSize, squareVertices](RenderPassContext &ctx)
                 {
                     Push push = constants(size);
                     push.target.x = 0.5f / static_cast<float>(halfSize.width); // un texel couvre deux pixels de rendu
                     push.target.y = 0.5f / static_cast<float>(halfSize.height);
                     return draw(ctx, *gather_, {kColorFormat, kColorFormat}, {{0, setup}, {4, classes}}, push, squareVertices);
                 })
        .read(setup)
        .read(classes)
        .writeColor(nearField, rhi::LoadOp::kClear, {0.0f, 0.0f, 0.0f, 0.0f})
        .writeColor(ownField, rhi::LoadOp::kClear, {0.0f, 0.0f, 0.0f, kNoCoc});
    if (builder.sceneColorHandedOff())
    {
        // G1493 : la scène est l'historique du TAA. Tous les carrés sont dessinés dans la couleur de rechange, mélange fait par le shader :
        // le TAA n'a pas à écrire son résultat une seconde fois.
        if (compositeAll_ == nullptr)
        {
            const std::filesystem::path post = context_->shaderDirectory() / "post";
            auto program = context_->library().loadGraphics(post / "dof_squares.vert", post / "dof_composite.frag",
                                                            {{"OROSMO_DOF_REACH", "1"}, {"OROSMO_DOF_REPLACE", "1"}});
            if (!program)
            {
                return std::unexpected(program.error());
            }
            compositeAll_ = *program;
        }
        const RgTexture out = sceneOutput(builder, "post.dof.out");
        graph
            .addPass("post.dof.composite", PassType::kRaster,
                     [this, scene, depth, nearField, ownField, classes, size, squareVertices](RenderPassContext &ctx)
                     {
                         return draw(ctx, *compositeAll_, {kColorFormat},
                                     {{0, ownField, true}, {1, depth}, {2, nearField, true}, {3, scene}, {4, classes}}, constants(size),
                                     squareVertices);
                     })
            .read(scene)
            .read(depth)
            .read(nearField)
            .read(ownField)
            .read(classes)
            .writeColor(out, rhi::LoadOp::kDontCare);
        declareCopyToScene(builder, "post.dof.copy", out);
        return {};
    }
    graph
        .addPass("post.dof.composite", PassType::kRaster,
                 [this, scene, depth, nearField, ownField, classes, size, squareVertices](RenderPassContext &ctx)
                 {
                     return draw(ctx, *composite_, {ctx.desc(scene).format},
                                 {{0, ownField, true}, {1, depth}, {2, nearField, true}, {4, classes}}, constants(size), squareVertices);
                 })
        .read(depth)
        .read(nearField)
        .read(ownField)
        .read(classes)
        .writeColor(scene, rhi::LoadOp::kLoad);
    if (onCopy)
    {
        declareCopyToScene(builder, "post.dof.copy", scene);
    }
    return {};
}

// ── Enregistrement ──────────────────────────────────────────────────────────────────────────────────────────────────

void CameraEffects::disableAll() noexcept
{
    if (depthOfField != nullptr)
    {
        depthOfField->setEnabled(false);
    }
    if (motionBlur != nullptr)
    {
        motionBlur->setEnabled(false);
    }
}

core::Result<CameraEffects> addCameraEffects(SceneRenderer &renderer, std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "addCameraEffects: null context");
    }
    // Tout est créé avant d'enregistrer quoi que ce soit : un échec ne laisse aucun effet à moitié installé.
    std::unique_ptr<DepthOfFieldFeature> dof;
    if (DepthOfFieldFeature::supportedBy(context->device().capabilities())) // règle 11 : sinon pas de profondeur de champ
    {
        auto created = DepthOfFieldFeature::create(context);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        dof = std::move(*created);
    }
    auto blur = MotionBlurFeature::create(context);
    if (!blur)
    {
        return std::unexpected(blur.error());
    }
    CameraEffects effects;
    if (dof != nullptr)
    {
        dof->setEnabled(false);
        auto registered = renderer.addFeature(std::move(dof));
        if (!registered)
        {
            return std::unexpected(registered.error());
        }
        effects.depthOfField = static_cast<DepthOfFieldFeature *>(*registered);
    }
    (*blur)->setEnabled(false);
    auto registered = renderer.addFeature(std::move(*blur));
    if (!registered)
    {
        if (effects.depthOfField != nullptr)
        {
            renderer.removeFeature(DepthOfFieldFeature::kName);
        }
        return std::unexpected(registered.error());
    }
    effects.motionBlur = static_cast<MotionBlurFeature *>(*registered);
    renderer.setDepthAsTextureEnabled(true); // les deux effets lisent la profondeur de la scène
    return effects;
}

} // namespace orosmo::renderer
