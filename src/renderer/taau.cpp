// REN-20c (M10 bis L13) : mode de mise à l'échelle temporel TAAU. Une passe de résolution à la taille de sortie
// (`post/taau_resolve.frag`, deux cibles : couleur et information de l'historique ; G1431 : et la destination, quand elle accepte d'autres
// cibles à côté d'elle), puis RCAS de FSR1 (`post/fsr1_rcas.frag`) ou, sans cette troisième cible, une copie de l'historique vers la
// destination. Algorithme : include/orosmo/renderer/taau.hpp.
#include "orosmo/renderer/taau.hpp"

#include "orosmo/renderer/fsr1.hpp"
#include "orosmo/renderer/scene_renderer.hpp"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr rhi::Format kHistoryFormat = rhi::Format::kRGBA16Float;
constexpr rhi::Format kInfoFormat = rhi::Format::kRGBA16Float;
constexpr float kKernel = 2.29f;      // exp(−2,29 d²), comme taau_resolve.frag
constexpr float kSmoothWeight = 0.1f; // ε de la reconstruction lissée (historique faible)
constexpr float kSmoothTaps = 9.0f;   // ses lectures (taau_resolve.frag)

template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }

struct ResolvePush
{
    glm::vec4 sample0;
    glm::vec4 params;
    glm::vec4 flags;
};

} // namespace

std::uint32_t taauJitterSequenceLength(float renderScale, std::uint32_t basePhases, std::uint32_t maxPhases) noexcept
{
    const std::uint32_t base = std::max(basePhases, 1u);
    const std::uint32_t top = std::max(maxPhases, base);
    if (!std::isfinite(renderScale) || renderScale <= 0.0f)
    {
        return base;
    }
    const float scale = std::min(renderScale, 1.0f);
    const double wanted = std::ceil(static_cast<double>(base) / (static_cast<double>(scale) * static_cast<double>(scale)) - 1e-6);
    return static_cast<std::uint32_t>(std::clamp(wanted, static_cast<double>(base), static_cast<double>(top)));
}

glm::vec2 taauSampleOffset(glm::vec2 jitterNdc, glm::vec2 renderResolution) noexcept
{
    return {-0.5f * jitterNdc.x * renderResolution.x, 0.5f * jitterNdc.y * renderResolution.y};
}

float taauSampleWeight(glm::vec2 distanceOutputPixels) noexcept
{
    return std::exp(-kKernel * (distanceOutputPixels.x * distanceOutputPixels.x + distanceOutputPixels.y * distanceOutputPixels.y));
}

core::Result<> TaauUpscaleMode::validate(const TaauSettings &settings)
{
    const auto bad = [](const std::string &what) { return makeError(ErrorCode::kInvalidArgument, "TaauUpscaleMode: " + what); };
    if (!std::isfinite(settings.maxAccumulatedWeight) || settings.maxAccumulatedWeight < 2.0f || settings.maxAccumulatedWeight > 256.0f)
    {
        return bad("maxAccumulatedWeight must be in [2, 256], got " + std::to_string(settings.maxAccumulatedWeight));
    }
    if (!std::isfinite(settings.clipGamma) || settings.clipGamma < 0.0f || settings.clipGamma > 8.0f)
    {
        return bad("clipGamma must be in [0, 8], got " + std::to_string(settings.clipGamma));
    }
    if (!std::isfinite(settings.motionTolerancePixels) || settings.motionTolerancePixels <= 0.0f)
    {
        return bad("motionTolerancePixels must be finite and > 0, got " + std::to_string(settings.motionTolerancePixels));
    }
    if (!std::isfinite(settings.sharpness) || settings.sharpness < 0.0f || settings.sharpness > 20.0f)
    {
        return bad("sharpness must be in [0, 20] stops, got " + std::to_string(settings.sharpness));
    }
    if (settings.baseJitterPhases < 1 || settings.baseJitterPhases > 1024 || settings.maxJitterPhases < settings.baseJitterPhases ||
        settings.maxJitterPhases > 1024)
    {
        return bad("jitter phases must satisfy 1 <= baseJitterPhases <= maxJitterPhases <= 1024");
    }
    return {};
}

TaauUpscaleMode::TaauUpscaleMode(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                 std::filesystem::path shaderDirectory)
    : device_(device), library_(library), pipelines_(pipelines), shaderDirectory_(std::move(shaderDirectory))
{
    desc_.name = kName;
    desc_.quality = UpscaleQualityMode::kQuality;
    desc_.requirements.needsColor = true;
    desc_.requirements.needsDepth = true;
    desc_.requirements.needsMotionVectors = true;
    desc_.requirements.needsJitter = true;
    desc_.requirements.needsHistory = false; // historique propre, à la taille de sortie
    desc_.supportsJitter = true;
}

core::Result<std::unique_ptr<TaauUpscaleMode>> TaauUpscaleMode::create(rhi::Device &device, ShaderLibrary &library,
                                                                       PipelineCache &pipelines,
                                                                       const std::filesystem::path &shaderDirectory,
                                                                       const TaauSettings &settings)
{
    if (auto valid = validate(settings); !valid)
    {
        return std::unexpected(valid.error());
    }
    std::unique_ptr<TaauUpscaleMode> mode(new TaauUpscaleMode(device, library, pipelines, shaderDirectory));
    mode->settings_ = settings;
    for (const bool toOutput : {false, true})
    {
        if (auto program = mode->resolveProgram(toOutput); !program)
        {
            return std::unexpected(program.error());
        }
    }
    auto rcas = library.loadGraphics(shaderDirectory / "blit.vert", shaderDirectory / "post" / "fsr1_rcas.frag");
    if (!rcas)
    {
        return std::unexpected(rcas.error());
    }
    mode->rcas_ = *rcas;
    for (auto [filter, slot, name] : {std::tuple{rhi::Filter::kLinear, &mode->linear_, "upscale.taau.linear"},
                                      std::tuple{rhi::Filter::kNearest, &mode->nearest_, "upscale.taau.nearest"}})
    {
        rhi::SamplerDesc sd;
        sd.minFilter = filter;
        sd.magFilter = filter;
        sd.mipFilter = std::nullopt;
        sd.addressU = rhi::AddressMode::kClampToEdge;
        sd.addressV = rhi::AddressMode::kClampToEdge;
        sd.addressW = rhi::AddressMode::kClampToEdge;
        sd.debugName = name;
        auto sampler = device.createSampler(sd);
        if (!sampler)
        {
            return std::unexpected(sampler.error());
        }
        *slot = *sampler;
    }
    return mode;
}

core::Result<const ShaderProgram *> TaauUpscaleMode::resolveProgram(bool toOutput)
{
    std::shared_ptr<ShaderProgram> &slot = resolve_[(toOutput ? 1u : 0u) | (settings_.stableClip ? 2u : 0u)];
    if (slot == nullptr)
    {
        std::vector<Define> defines;
        if (toOutput)
        {
            defines.push_back({"OROSMO_TAAU_OUTPUT", "1"});
        }
        if (settings_.stableClip)
        {
            defines.push_back({"OROSMO_STABLE_CLIP", "1"});
        }
        auto program = library_.loadGraphics(shaderDirectory_ / "blit.vert", shaderDirectory_ / "post" / "taau_resolve.frag", defines);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        slot = *program;
    }
    return slot.get();
}

TaauUpscaleMode::~TaauUpscaleMode()
{
    shutdown();
    for (const rhi::SamplerHandle sampler : {linear_, nearest_})
    {
        if (!sampler.isNull()) // nul quand create a échoué avant lui
        {
            device_.destroy(sampler);
        }
    }
}

void TaauUpscaleMode::releaseGroups()
{
    for (const rhi::BindGroupHandle group : groups_)
    {
        device_.destroy(group);
    }
    groups_.clear();
}

void TaauUpscaleMode::destroyHistory() noexcept
{
    for (auto *set : {&color_, &info_})
    {
        for (rhi::TextureHandle &texture : *set)
        {
            if (!texture.isNull())
            {
                device_.destroy(texture); // destruction différée par le RHI : l'image précédente peut encore la lire
            }
            texture = {};
        }
    }
    historySize_ = {};
    historyValid_ = false;
}

void TaauUpscaleMode::shutdown()
{
    releaseGroups();
    destroyHistory();
    lastRenderSize_ = {};
}

core::Result<> TaauUpscaleMode::setSettings(const TaauSettings &settings)
{
    if (auto valid = validate(settings); !valid)
    {
        return valid;
    }
    settings_ = settings;
    return {};
}

core::Result<> TaauUpscaleMode::ensureHistory(rhi::Extent2D size)
{
    if (!color_[0].isNull() && historySize_.width == size.width && historySize_.height == size.height)
    {
        return {};
    }
    destroyHistory();
    rhi::TextureDesc desc;
    desc.size = {size.width, size.height, 1};
    desc.usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kRenderTarget | rhi::TextureUsage::kCopySrc;
    for (std::size_t i = 0; i < 2; ++i)
    {
        desc.format = kHistoryFormat;
        desc.debugName = i == 0 ? "upscale.taau.history0" : "upscale.taau.history1";
        auto color = device_.createTexture(desc);
        if (!color)
        {
            destroyHistory();
            return std::unexpected(color.error());
        }
        color_[i] = *color;
        desc.format = kInfoFormat;
        desc.debugName = i == 0 ? "upscale.taau.info0" : "upscale.taau.info1";
        auto info = device_.createTexture(desc);
        if (!info)
        {
            destroyHistory();
            return std::unexpected(info.error());
        }
        info_[i] = *info;
    }
    historySize_ = size;
    ++stats_.historyAllocations;
    return {};
}

core::Result<rhi::BindGroupHandle> TaauUpscaleMode::makeGroup(const rhi::BindGroupDesc &desc)
{
    auto group = device_.createBindGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    groups_.push_back(*group);
    return *group;
}

core::Result<> TaauUpscaleMode::execute(FrameContext &context, const UpscaleInput &input, UpscaleOutput &output)
{
    releaseGroups(); // groupes de l'image précédente : leur destruction est différée par le RHI
    if (input.color.isNull() || output.output.isNull() || input.outputResolution.x < 1.0f || input.outputResolution.y < 1.0f ||
        input.renderResolution.x < 1.0f || input.renderResolution.y < 1.0f)
    {
        return makeError(ErrorCode::kInvalidArgument, "TaauUpscaleMode::execute: empty source or destination");
    }
    if (input.motionVectors.isNull())
    {
        return makeError(ErrorCode::kUnsupported,
                         "TaauUpscaleMode: no motion vectors (SceneRenderer::setMotionVectorsEnabled(true), done by enableTaau)");
    }
    auto destination = device_.textureDesc(output.output);
    if (!destination)
    {
        return std::unexpected(destination.error());
    }
    const rhi::Extent2D outputSize{static_cast<std::uint32_t>(input.outputResolution.x),
                                   static_cast<std::uint32_t>(input.outputResolution.y)};
    const rhi::Extent2D renderSize{static_cast<std::uint32_t>(input.renderResolution.x),
                                   static_cast<std::uint32_t>(input.renderResolution.y)};
    const bool resized = historySize_.width != outputSize.width || historySize_.height != outputSize.height;
    if (auto made = ensureHistory(outputSize); !made)
    {
        return made;
    }
    if (lastRenderSize_.width != 0 && (lastRenderSize_.width != renderSize.width || lastRenderSize_.height != renderSize.height))
    {
        ++stats_.renderSizeChanges; // G1052 : l'historique (taille de sortie) est gardé
    }
    lastRenderSize_ = renderSize;

    // Profondeur lue seulement si elle est échantillonnable (`setDepthAsTextureEnabled`) ; sinon mouvement du pixel le plus proche.
    bool depthUsable = false;
    if (!input.depth.isNull())
    {
        if (auto depthDesc = device_.textureDesc(input.depth))
        {
            depthUsable = rhi::hasFlag(depthDesc->usage, rhi::TextureUsage::kSampled);
        }
    }
    const bool reset = input.resetHistory || !historyValid_ || resized;
    const std::uint32_t previous = last_;
    const std::uint32_t next = last_ ^ 1u;
    historyValid_ = false; // seule une exécution réussie le revalide
    // Encodeur déjà en erreur : ses commandes seront abandonnées à la soumission, le tampon `next` ne serait jamais écrit. Publier
    // l'historique ferait lire à l'image suivante un tampon vide (revue CodeRabbit de #126).
    if (const auto &failed = context.encoder.error())
    {
        return std::unexpected(*failed);
    }

    const glm::vec2 offset = taauSampleOffset(input.jitter, input.renderResolution);
    const ResolvePush push{{offset.x, offset.y, kSmoothTaps, 0.0f},
                           {settings_.maxAccumulatedWeight, settings_.clipGamma, settings_.motionTolerancePixels, kSmoothWeight},
                           {reset ? 1.0f : 0.0f, depthUsable ? 1.0f : 0.0f, settings_.clampHistory ? 1.0f : 0.0f, 0.0f}};

    // G1431 : sans netteté, la résolution écrit aussi la destination ; pas d'autre passe. Le framebuffer de fenêtre d'OpenGL, qui n'est
    // pas échantillonnable, refuse d'autres cibles à côté de lui : copie.
    const rhi::Capabilities &capabilities = device_.capabilities();
    const bool toOutput = !settings_.sharpen && capabilities.maxColorAttachments >= 3 && output.output != input.color && // lue par la passe
                          destination->size.width == outputSize.width && destination->size.height == outputSize.height &&
                          (capabilities.backend != rhi::Backend::kOpenGL || rhi::hasFlag(destination->usage, rhi::TextureUsage::kSampled));
    const auto program = resolveProgram(toOutput);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    const ShaderProgram &resolve = **program;

    rhi::CommandEncoder &encoder = context.encoder;
    {
        GraphicsState state;
        state.raster.cull = rhi::CullMode::kNone;
        state.colorTargets = {rhi::ColorTargetState{.format = kHistoryFormat}, rhi::ColorTargetState{.format = kInfoFormat}};
        if (toOutput)
        {
            state.colorTargets.push_back(rhi::ColorTargetState{.format = destination->format});
        }
        state.debugName = resolve.name();
        auto pipeline = pipelines_.graphics(resolve, state);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        rhi::BindGroupDesc desc;
        desc.entries.push_back({.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = input.color, .sampler = nearest_});
        desc.entries.push_back(
            {.binding = 1, .type = rhi::BindingType::kSampledTexture, .texture = input.motionVectors, .sampler = nearest_});
        desc.entries.push_back({.binding = 2,
                                .type = rhi::BindingType::kSampledTexture,
                                .texture = depthUsable ? input.depth : input.motionVectors, // non lue sans profondeur (flags.y)
                                .sampler = nearest_});
        desc.entries.push_back({.binding = 3, .type = rhi::BindingType::kSampledTexture, .texture = color_[previous], .sampler = linear_});
        desc.entries.push_back({.binding = 4, .type = rhi::BindingType::kSampledTexture, .texture = info_[previous], .sampler = nearest_});
        desc.debugName = "upscale.taau.resolve";
        auto group = makeGroup(desc);
        if (!group)
        {
            return std::unexpected(group.error());
        }
        rhi::RenderPassDesc pass;
        pass.colors.push_back({.texture = color_[next], .load = rhi::LoadOp::kDontCare});
        pass.colors.push_back({.texture = info_[next], .load = rhi::LoadOp::kDontCare});
        if (toOutput)
        {
            pass.colors.push_back({.texture = output.output, .load = rhi::LoadOp::kDontCare});
        }
        pass.debugName = "upscale.taau.resolve";
        encoder.beginRenderPass(pass);
        encoder.setPipeline(*pipeline);
        encoder.setBindGroup(1, *group);
        encoder.setPushConstants(asBytes(push));
        encoder.draw(3);
        encoder.endRenderPass();
    }
    if (encoder.error())
    {
        return std::unexpected(*encoder.error());
    }

    if (!settings_.sharpen && !toOutput)
    {
        if (auto copied = context.blit.copy(encoder, color_[next], nearest_, output.output, destination->format, "upscale.taau.copy");
            !copied)
        {
            return copied;
        }
    }
    else if (settings_.sharpen)
    {
        GraphicsState state;
        state.raster.cull = rhi::CullMode::kNone;
        state.colorTargets.assign(1, rhi::ColorTargetState{.format = destination->format});
        state.debugName = rcas_->name();
        auto pipeline = pipelines_.graphics(*rcas_, state);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        rhi::BindGroupDesc desc;
        desc.entries.push_back({.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = color_[next], .sampler = nearest_});
        desc.debugName = "upscale.taau.rcas";
        auto group = makeGroup(desc);
        if (!group)
        {
            return std::unexpected(group.error());
        }
        const glm::vec4 rcas(fsr1RcasSharpness(settings_.sharpness), 0.0f, 0.0f, 0.0f);
        rhi::RenderPassDesc pass;
        pass.colors.push_back({.texture = output.output, .load = rhi::LoadOp::kDontCare});
        pass.debugName = "upscale.taau.rcas";
        encoder.beginRenderPass(pass);
        encoder.setPipeline(*pipeline);
        encoder.setBindGroup(1, *group);
        encoder.setPushConstants(asBytes(rcas));
        encoder.draw(3);
        encoder.endRenderPass();
        if (encoder.error())
        {
            return std::unexpected(*encoder.error());
        }
    }
    output.newHistoryColor = color_[next];
    historyValid_ = true;
    last_ = next;
    lastReset_ = reset;
    ++stats_.frames;
    if (reset)
    {
        ++stats_.historyResets;
    }
    return {};
}

core::Result<std::vector<std::array<float, 4>>> TaauUpscaleMode::readHistoryInfo() const
{
    if (!historyValid_)
    {
        return makeError(ErrorCode::kNotFound, "TaauUpscaleMode::readHistoryInfo: no history yet");
    }
    auto raw = device_.readTexture(info_[last_]);
    if (!raw)
    {
        return std::unexpected(raw.error());
    }
    // RGBA16F : demi-flottants à convertir.
    const std::size_t texels = raw->size() / (4 * sizeof(std::uint16_t));
    std::vector<std::array<float, 4>> out(texels);
    for (std::size_t i = 0; i < texels; ++i)
    {
        for (std::size_t c = 0; c < 4; ++c)
        {
            std::uint16_t half = 0;
            std::memcpy(&half, raw->data() + (i * 4 + c) * sizeof(std::uint16_t), sizeof(half));
            out[i][c] = glm::unpackHalf1x16(half);
        }
    }
    return out;
}

core::Result<TaauUpscaleMode *> enableTaau(SceneRenderer &renderer, rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                           const std::filesystem::path &shaderDirectory, const TaauSettings &settings)
{
    auto mode = TaauUpscaleMode::create(device, library, pipelines, shaderDirectory, settings);
    if (!mode)
    {
        return std::unexpected(mode.error());
    }
    TaauUpscaleMode *raw = mode->get();
    renderer.registerUpscaleMode(std::move(*mode));
    if (!renderer.setActiveUpscaleMode(TaauUpscaleMode::kName))
    {
        return makeError(ErrorCode::kUnsupported, "enableTaau: the renderer refused to activate the taau upscale mode");
    }
    renderer.setMotionVectorsEnabled(true);
    renderer.setDepthAsTextureEnabled(true);
    return raw;
}

core::Result<TaauUpscaleMode *> enableTaau(SceneRenderer &renderer, const RenderContext &context, const TaauSettings &settings)
{
    return enableTaau(renderer, context.device(), context.library(), context.pipelines(), context.shaderDirectory(), settings);
}

} // namespace orosmo::renderer
