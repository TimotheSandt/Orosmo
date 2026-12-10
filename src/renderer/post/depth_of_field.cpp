// REN-20a (M10 bis L2) : profondeur de champ (`DepthOfFieldFeature`), références CPU du cercle de confusion, et enregistrement des
// effets de caméra (`addCameraEffects`). Le flou de mouvement est dans motion_blur.cpp. Voir include/orosmo/renderer/camera_effects.hpp.
#include "orosmo/renderer/camera_effects.hpp"

#include "orosmo/renderer/scene_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr rhi::Format kColorFormat = rhi::Format::kRGBA16Float; // demi-résolution (couleur + CoC), champs, composition
constexpr rhi::Format kTileFormat = rhi::Format::kR16Float;     // CoC proche maximal par tuile
constexpr float kTilePixels = 2.0f * static_cast<float>(DepthOfFieldFeature::kTileSize); // une tuile en pixels de rendu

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
    const std::pair<std::shared_ptr<ShaderProgram> *, const char *> programs[] = {
        {&feature->setup_, "dof_setup.frag"},   {&feature->tiles_, "dof_tiles.frag"},         {&feature->dilate_, "dof_dilate.frag"},
        {&feature->gather_, "dof_gather.frag"}, {&feature->composite_, "dof_composite.frag"},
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

core::Result<> DepthOfFieldFeature::prepare(const FrameData &frame)
{
    const bool perspective = frame.proj[2][3] != 0.0f;
    projYScale_ = perspective ? frame.proj[1][1] : 0.0f;
    depthParams_ = glm::vec4(frame.proj[3][2], frame.proj[2][2], perspective ? 1.0f : 0.0f, 0.0f);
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
    lastCoc_ = depthOfFieldCoc(settings_, projYScale_, static_cast<float>(size.height));
    const DofCoc coc = lastCoc_;
    const glm::vec4 cocParams(coc.scale, coc.focusDistance, coc.maxRadius, 0.0f);
    const glm::vec4 depthParams = depthParams_;
    const auto samples = static_cast<float>(std::clamp(settings_.sampleCount, 8u, 128u));
    const float dilation = std::ceil(coc.maxRadius / kTilePixels);

    RenderGraph &graph = builder.graph();
    const RgTexture scene = builder.resources().sceneColor;
    const rhi::Extent2D halfSize = divideUp(size, 2);
    const rhi::Extent2D tileSize = divideUp(halfSize, kTileSize);
    const RgTexture setup = graph.createTexture("post.dof.setup", {.format = kColorFormat, .size = halfSize});
    const RgTexture tiles = graph.createTexture("post.dof.tiles", {.format = kTileFormat, .size = tileSize});
    const RgTexture dilated = graph.createTexture("post.dof.dilated", {.format = kTileFormat, .size = tileSize});
    const RgTexture nearField = graph.createTexture("post.dof.near", {.format = kColorFormat, .size = halfSize});
    const RgTexture ownField = graph.createTexture("post.dof.own", {.format = kColorFormat, .size = halfSize});
    const RgTexture out = graph.createTexture("post.dof.out", {.format = kColorFormat, .size = size});

    // Passe plein écran : `program`, cibles aux formats `targets`, entrées (liaison i = texture i, échantillonneur au choix).
    struct Input
    {
        RgTexture texture;
        bool linear = false;
    };
    auto draw = [this](RenderPassContext &ctx, const ShaderProgram &program, std::initializer_list<rhi::Format> targets,
                       std::initializer_list<Input> inputs, std::span<const std::byte> push) -> core::Result<>
    {
        GraphicsState state;
        state.raster.cull = rhi::CullMode::kNone;
        state.colorTargets.clear(); // une cible RGBA8 par défaut
        for (const rhi::Format format : targets)
        {
            state.colorTargets.push_back(rhi::ColorTargetState{.format = format});
        }
        state.debugName = program.name();
        auto pipeline = context_->pipelines().graphics(program, state);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        rhi::BindGroupDesc desc;
        std::uint32_t binding = 0;
        for (const Input &input : inputs)
        {
            desc.entries.push_back({.binding = binding++,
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
        ctx.encoder().setPushConstants(push);
        ctx.encoder().draw(3);
        return {};
    };

    struct CocPush
    {
        glm::vec4 coc;
        glm::vec4 depth;
    };
    const CocPush cocPush{cocParams, depthParams};
    graph
        .addPass("post.dof.setup", PassType::kRaster,
                 [this, draw, scene, depth, cocPush](RenderPassContext &ctx) -> core::Result<>
                 {
                     // La profondeur doit être échantillonnable (addCameraEffects : SceneRenderer::setDepthAsTextureEnabled).
                     auto depthDesc = context_->device().textureDesc(ctx.texture(depth));
                     if (!depthDesc || !rhi::hasFlag(depthDesc->usage, rhi::TextureUsage::kSampled))
                     {
                         return makeError(ErrorCode::kUnsupported,
                                          "DepthOfFieldFeature: the scene depth is not sampled (setDepthAsTextureEnabled)");
                     }
                     return draw(ctx, *setup_, {kColorFormat}, {{scene}, {depth}}, asBytes(cocPush));
                 })
        .read(scene)
        .read(depth)
        .writeColor(setup, rhi::LoadOp::kDontCare);
    const glm::vec4 tilePush(static_cast<float>(kTileSize), 0.0f, 0.0f, 0.0f);
    graph
        .addPass("post.dof.tiles", PassType::kRaster, [this, draw, setup, tilePush](RenderPassContext &ctx)
                 { return draw(ctx, *tiles_, {kTileFormat}, {{setup}}, asBytes(tilePush)); })
        .read(setup)
        .writeColor(tiles, rhi::LoadOp::kDontCare);
    const glm::vec4 dilatePush(dilation, 0.0f, 0.0f, 0.0f);
    graph
        .addPass("post.dof.dilate", PassType::kRaster, [this, draw, tiles, dilatePush](RenderPassContext &ctx)
                 { return draw(ctx, *dilate_, {kTileFormat}, {{tiles}}, asBytes(dilatePush)); })
        .read(tiles)
        .writeColor(dilated, rhi::LoadOp::kDontCare);
    const glm::vec4 gatherPush(samples, static_cast<float>(kTileSize), 0.0f, 0.0f);
    graph
        .addPass("post.dof.gather", PassType::kRaster, [this, draw, setup, dilated, gatherPush](RenderPassContext &ctx)
                 { return draw(ctx, *gather_, {kColorFormat, kColorFormat}, {{setup}, {dilated}}, asBytes(gatherPush)); })
        .read(setup)
        .read(dilated)
        .writeColor(nearField, rhi::LoadOp::kDontCare)
        .writeColor(ownField, rhi::LoadOp::kDontCare);
    graph
        .addPass("post.dof.composite", PassType::kRaster, [this, draw, scene, depth, nearField, ownField, cocPush](RenderPassContext &ctx)
                 { return draw(ctx, *composite_, {kColorFormat}, {{scene}, {depth}, {nearField, true}, {ownField}}, asBytes(cocPush)); })
        .read(scene)
        .read(depth)
        .read(nearField)
        .read(ownField)
        .writeColor(out, rhi::LoadOp::kDontCare);
    declareCopyToScene(builder, "post.dof.copy", out);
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
