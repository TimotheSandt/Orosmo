// REN-20b (M10 bis L4b) : mode de mise à l'échelle FSR1 (EASU + RCAS). Les shaders sont le port GLSL du code d'AMD (licence MIT,
// shaders/rhi/post/fsr1_*) ; ce fichier ne fait que les enchaîner. Les constantes sont calculées ici avec les formules de
// `FsrEasuCon` et `FsrRcasCon` (ffx_fsr1.h, AMD), en flottants.
#include "orosmo/renderer/fsr1.hpp"

#include "orosmo/renderer/scene_renderer.hpp"

#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr float kMaxSharpnessStops = 20.0f;

template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }

// Intermédiaire d'EASU : 8 bits par canal (AMD : « use 32bpp formats »), sauf si la source ou la destination est en flottants.
rhi::Format intermediateFormatFor(rhi::Format source, rhi::Format destination) noexcept
{
    const bool floating =
        rhi::formatInfo(source).kind == rhi::FormatKind::kFloat || rhi::formatInfo(destination).kind == rhi::FormatKind::kFloat;
    return floating ? rhi::Format::kRGBA16Float : rhi::Format::kRGBA8Unorm;
}

} // namespace

Fsr1EasuConstants fsr1EasuConstants(rhi::Extent2D viewport, rhi::Extent2D input, rhi::Extent2D output) noexcept
{
    const float vw = static_cast<float>(viewport.width);
    const float vh = static_cast<float>(viewport.height);
    const float rcpInW = 1.0f / static_cast<float>(input.width);
    const float rcpInH = 1.0f / static_cast<float>(input.height);
    const float rcpOutW = 1.0f / static_cast<float>(output.width);
    const float rcpOutH = 1.0f / static_cast<float>(output.height);
    Fsr1EasuConstants c;
    // Pixel de sortie entier → position dans le viewport de la source (centre de pixel à centre de pixel).
    c.con0 = {vw * rcpOutW, vh * rcpOutH, 0.5f * vw * rcpOutW - 0.5f, 0.5f * vh * rcpOutH - 0.5f};
    // Viewport → coordonnées normalisées (coin supérieur gauche du texel « F »), puis centre du premier gather.
    c.con1 = {rcpInW, rcpInH, 1.0f * rcpInW, -1.0f * rcpInH};
    // Centres des gathers 1 et 2, depuis le premier.
    c.con2 = {-1.0f * rcpInW, 2.0f * rcpInH, 1.0f * rcpInW, 2.0f * rcpInH};
    // Centre du gather 3 ; zw : taille de sortie (ajout du port, AMD y met 0).
    c.con3 = {0.0f * rcpInW, 4.0f * rcpInH, static_cast<float>(output.width), static_cast<float>(output.height)};
    return c;
}

float fsr1RcasSharpness(float stops) noexcept { return std::exp2(-stops); }

core::Result<> Fsr1UpscaleMode::validate(const Fsr1Settings &settings)
{
    if (!std::isfinite(settings.sharpness) || settings.sharpness < 0.0f || settings.sharpness > kMaxSharpnessStops)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "Fsr1UpscaleMode: sharpness must be finite and in [0, 20] stops, got " + std::to_string(settings.sharpness));
    }
    return {};
}

core::Result<std::unique_ptr<Fsr1UpscaleMode>> Fsr1UpscaleMode::create(rhi::Device &device, ShaderLibrary &library,
                                                                       PipelineCache &pipelines,
                                                                       const std::filesystem::path &shaderDirectory,
                                                                       const Fsr1Settings &settings)
{
    if (auto valid = validate(settings); !valid)
    {
        return std::unexpected(valid.error());
    }
    std::unique_ptr<Fsr1UpscaleMode> mode(new Fsr1UpscaleMode(device, pipelines));
    mode->settings_ = settings;
    for (auto [file, slot] : {std::pair{"fsr1_easu.frag", &mode->easu_}, std::pair{"fsr1_rcas.frag", &mode->rcas_}})
    {
        auto program = library.loadGraphics(shaderDirectory / "blit.vert", shaderDirectory / "post" / file);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        *slot = *program;
    }
    // Bords bornés (gather d'EASU au bord de l'image) ; le filtre ne compte pas pour textureGather et texelFetch, sauf pour
    // l'alpha d'EASU, échantillonné en bilinéaire comme la copie par défaut.
    rhi::SamplerDesc sd;
    sd.mipFilter = std::nullopt;
    sd.addressU = rhi::AddressMode::kClampToEdge;
    sd.addressV = rhi::AddressMode::kClampToEdge;
    sd.addressW = rhi::AddressMode::kClampToEdge;
    sd.debugName = "upscale.fsr1";
    auto sampler = device.createSampler(sd);
    if (!sampler)
    {
        return std::unexpected(sampler.error());
    }
    mode->sampler_ = *sampler;
    return mode;
}

Fsr1UpscaleMode::~Fsr1UpscaleMode()
{
    shutdown();
    if (!sampler_.isNull()) // nul quand create a échoué avant le sampler
    {
        device_.destroy(sampler_);
    }
}

void Fsr1UpscaleMode::releaseGroups()
{
    for (const rhi::BindGroupHandle group : groups_)
    {
        device_.destroy(group);
    }
    groups_.clear();
}

void Fsr1UpscaleMode::shutdown()
{
    releaseGroups();
    if (!intermediate_.isNull())
    {
        device_.destroy(intermediate_);
    }
    intermediate_ = {};
    intermediateSize_ = {};
}

core::Result<> Fsr1UpscaleMode::setSettings(const Fsr1Settings &settings)
{
    if (auto valid = validate(settings); !valid)
    {
        return valid;
    }
    settings_ = settings;
    return {};
}

core::Result<> Fsr1UpscaleMode::ensureIntermediate(rhi::Extent2D size, rhi::Format format)
{
    if (!intermediate_.isNull() && intermediateSize_.width == size.width && intermediateSize_.height == size.height &&
        intermediateFormat_ == format)
    {
        return {};
    }
    if (!intermediate_.isNull())
    {
        device_.destroy(intermediate_); // destruction différée par le RHI : l'image précédente peut encore la lire
        intermediate_ = {};
    }
    rhi::TextureDesc desc;
    desc.format = format;
    desc.size = {size.width, size.height, 1};
    desc.usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kRenderTarget;
    desc.debugName = "upscale.fsr1.easu";
    auto texture = device_.createTexture(desc);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    intermediate_ = *texture;
    intermediateSize_ = size;
    intermediateFormat_ = format;
    ++intermediateAllocations_;
    return {};
}

core::Result<> Fsr1UpscaleMode::drawPass(rhi::CommandEncoder &encoder, const ShaderProgram &program, rhi::TextureHandle input,
                                         rhi::TextureHandle target, rhi::Format format, std::span<const std::byte> push,
                                         const char *passName)
{
    GraphicsState state;
    state.raster.cull = rhi::CullMode::kNone;
    state.colorTargets.assign(1, rhi::ColorTargetState{.format = format});
    state.debugName = program.name();
    auto pipeline = pipelines_.graphics(program, state);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    rhi::BindGroupDesc desc;
    desc.entries.push_back({.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = input, .sampler = sampler_});
    desc.debugName = passName;
    auto group = device_.createBindGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    groups_.push_back(*group);
    rhi::RenderPassDesc pass;
    pass.colors.push_back({.texture = target, .load = rhi::LoadOp::kDontCare});
    pass.debugName = passName;
    const bool encoderFailedBefore = encoder.error().has_value();
    encoder.beginRenderPass(pass);
    encoder.setPipeline(*pipeline);
    encoder.setBindGroup(1, *group);
    encoder.setPushConstants(push);
    encoder.draw(3);
    encoder.endRenderPass();
    if (!encoderFailedBefore && encoder.error())
    {
        return std::unexpected(*encoder.error());
    }
    return {};
}

core::Result<> Fsr1UpscaleMode::upscale(FrameContext &context, const RenderTarget &source, const UpscaleTarget &destination)
{
    releaseGroups(); // groupes de l'image précédente : leur destruction est différée par le RHI
    const rhi::Extent2D input{source.width(), source.height()};
    const rhi::Extent2D output = destination.size;
    if (input.width == 0 || input.height == 0 || output.width == 0 || output.height == 0 || destination.texture.isNull())
    {
        return makeError(ErrorCode::kInvalidArgument, "Fsr1UpscaleMode::upscale: empty source or destination");
    }
    // Constantes d'EASU recalculées seulement quand une taille change (échelle de la résolution dynamique, sortie redimensionnée).
    if (constantUpdates_ == 0 || input.width != constantsInput_.width || input.height != constantsInput_.height ||
        output.width != constantsOutput_.width || output.height != constantsOutput_.height)
    {
        constants_ = fsr1EasuConstants(input, input, output);
        constantsInput_ = input;
        constantsOutput_ = output;
        ++constantUpdates_;
    }
    const rhi::TextureHandle color = source.color(0);
    if (!settings_.sharpen)
    {
        if (!intermediate_.isNull()) // RCAS coupé : l'intermédiaire ne sert plus (contrat de intermediate())
        {
            device_.destroy(intermediate_); // destruction différée par le RHI : l'image précédente peut encore la lire
            intermediate_ = {};
            intermediateSize_ = {};
        }
        return drawPass(context.encoder, *easu_, color, destination.texture, destination.format, asBytes(constants_), "upscale.fsr1.easu");
    }
    const rhi::Format format = intermediateFormatFor(
        source.info().colorFormats.empty() ? rhi::Format::kRGBA8Unorm : source.info().colorFormats[0], destination.format);
    if (auto made = ensureIntermediate(output, format); !made)
    {
        return made;
    }
    if (auto easu = drawPass(context.encoder, *easu_, color, intermediate_, format, asBytes(constants_), "upscale.fsr1.easu"); !easu)
    {
        return easu;
    }
    const glm::vec4 rcas(fsr1RcasSharpness(settings_.sharpness), 0.0f, 0.0f, 0.0f);
    return drawPass(context.encoder, *rcas_, intermediate_, destination.texture, destination.format, asBytes(rcas), "upscale.fsr1.rcas");
}

core::Result<Fsr1UpscaleMode *> enableFsr1(SceneRenderer &renderer, rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                           const std::filesystem::path &shaderDirectory, const Fsr1Settings &settings)
{
    auto mode = Fsr1UpscaleMode::create(device, library, pipelines, shaderDirectory, settings);
    if (!mode)
    {
        return std::unexpected(mode.error());
    }
    Fsr1UpscaleMode *raw = mode->get();
    renderer.registerUpscaleMode(std::move(*mode));
    if (!renderer.setActiveUpscaleMode(Fsr1UpscaleMode::kName))
    {
        return makeError(ErrorCode::kUnsupported, "enableFsr1: the renderer refused to activate the fsr1 upscale mode");
    }
    return raw;
}

core::Result<Fsr1UpscaleMode *> enableFsr1(SceneRenderer &renderer, const RenderContext &context, const Fsr1Settings &settings)
{
    return enableFsr1(renderer, context.device(), context.library(), context.pipelines(), context.shaderDirectory(), settings);
}

} // namespace orosmo::renderer
