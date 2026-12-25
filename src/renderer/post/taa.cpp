// REN-19 : anticrénelage temporel. Une passe raster `aa.taa.resolve` : couleur accumulée et information. L'historique (couleur RGBA16F +
// information RGBA16F, double tampon) appartient au plugin et est importé dans le graphe à chaque image ; il n'est « l'image
// précédente » que si la résolution a été exécutée à l'image précédente, à la même taille (sinon il est ignoré, comme après
// `resetHistory`).
// G1430 : la couleur accumulée devient la couleur de scène sans passe de copie. Si les effets suivants ne font que la lire, puis la
// remplacent (bloom et tonemapping), c'est l'historique lui-même ; sinon la même passe l'écrit aussi dans la couleur de rechange du
// renderer. La copie `aa.taa.copy` ne reste que sans couleur de rechange.
#include "orosmo/renderer/antialiasing.hpp"

#include "orosmo/renderer/ssr.hpp" // ssrDepthTerms

#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{
constexpr rhi::Format kHistoryFormat = rhi::Format::kRGBA16Float;
constexpr rhi::Format kInfoFormat = rhi::Format::kRGBA16Float;

// Profondeur gardée dans l'information. La profondeur linéaire (jusqu'au plan lointain) ne tient pas dans un demi-flottant (65504 au
// plus), son inverse si, avec une précision relative constante (2^-11) : fois 64, de 1 mm à 1000 km ; moins si le plan proche est encore
// plus près. En projection orthographique, la profondeur linéaire elle-même, divisée.
constexpr float kLeastDepthTolerance = 1.0f / 1024.0f; // précision d'un demi-flottant

struct PackedDepth
{
    glm::vec2 fromScene;  // x + y × profondeur de la scène (affine dans les deux projections)
    glm::vec2 fromLinear; // x / profondeur linéaire + y × profondeur linéaire
    glm::vec2 bounds;     // profondeurs à moins de `tolerance` (relatif) d'une autre : entre ces deux facteurs de sa valeur gardée
};
// Facteur de la valeur gardée : 64 (perspective, son maximum est au plan proche) ou 1/16 (orthographique, au plan lointain : profondeur de
// scène 0), divisé par deux tant que ce maximum n'y tient pas.
float packedDepthScale(const glm::mat4 &projection, bool orthographic) noexcept
{
    const glm::vec2 terms = ssrDepthTerms(projection);
    const float largest = orthographic ? -terms.x : terms.x + terms.y;
    float scale = orthographic ? 1.0f / 16.0f : 64.0f;
    while (largest * scale > 65504.0f && std::isfinite(largest))
    {
        scale *= 0.5f;
    }
    return scale;
}

PackedDepth packedDepth(const glm::mat4 &projection, bool orthographic, float scale, float tolerance)
{
    const glm::vec2 terms = ssrDepthTerms(projection);
    const float t = std::max(tolerance, kLeastDepthTolerance);
    if (orthographic)
    {
        return {-terms * scale, {0.0f, scale}, {std::max(1.0f - t, 1e-5f), 1.0f + t}}; // jamais 0 : le ciel n'est proche de rien
    }
    return {terms * scale, {scale, 0.0f}, {1.0f / (1.0f + t), 1.0f / std::max(1.0f - t, 1e-6f)}};
}

template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }
} // namespace

core::Result<std::unique_ptr<TaaFeature>> TaaFeature::create(std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "TaaFeature::create: null context");
    }
    std::unique_ptr<TaaFeature> feature(new TaaFeature(std::move(context)));
    if (auto program = feature->program(true, false); !program) // la variante la plus courante ; les autres à leur premier usage
    {
        return std::unexpected(program.error());
    }
    return feature;
}

core::Result<const ShaderProgram *> TaaFeature::program(bool linearDepth, bool withScene)
{
    std::shared_ptr<ShaderProgram> &slot = programs_[(linearDepth ? 1u : 0u) | (withScene ? 2u : 0u) | (settings_.stableClip ? 4u : 0u)];
    if (slot == nullptr)
    {
        std::vector<Define> defines;
        if (linearDepth)
        {
            defines.push_back({"OROSMO_TAA_LINEAR_DEPTH", "1"});
        }
        if (withScene)
        {
            defines.push_back({"OROSMO_TAA_SCENE_OUTPUT", "1"});
        }
        if (settings_.stableClip)
        {
            defines.push_back({"OROSMO_STABLE_CLIP", "1"});
        }
        auto loaded = context_->fullscreenProgram("taa_resolve.frag", defines);
        if (!loaded)
        {
            return std::unexpected(loaded.error());
        }
        slot = *loaded;
    }
    return slot.get();
}

TaaFeature::~TaaFeature() { destroyTargets(); }

void TaaFeature::destroyTargets() noexcept
{
    for (auto *set : {&color_, &info_})
    {
        for (rhi::TextureHandle &texture : *set)
        {
            if (!texture.isNull())
            {
                context_->device().destroy(texture);
            }
            texture = {};
        }
    }
    size_ = {};
    historyValid_ = false;
}

core::Result<> TaaFeature::ensureTargets(rhi::Extent2D size)
{
    if (size.width == size_.width && size.height == size_.height && !color_[0].isNull())
    {
        return {};
    }
    destroyTargets();
    rhi::TextureDesc desc;
    desc.size = {size.width, size.height, 1};
    desc.usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kRenderTarget | rhi::TextureUsage::kCopySrc;
    for (std::size_t i = 0; i < 2; ++i)
    {
        desc.format = kHistoryFormat;
        desc.debugName = i == 0 ? "aa.taa.history0" : "aa.taa.history1";
        auto color = context_->device().createTexture(desc);
        if (!color)
        {
            destroyTargets();
            return std::unexpected(color.error());
        }
        color_[i] = *color;
        desc.format = kInfoFormat;
        desc.debugName = i == 0 ? "aa.taa.info0" : "aa.taa.info1";
        auto info = context_->device().createTexture(desc);
        if (!info)
        {
            destroyTargets();
            return std::unexpected(info.error());
        }
        info_[i] = *info;
    }
    size_ = size;
    return {};
}

core::Result<> TaaFeature::prepare(const FrameData &frame)
{
    ++prepared_;
    proj_ = frame.proj;
    return {};
}

void TaaFeature::beginImage() noexcept
{
    // Historique utilisable : écrit à l'image précédente (aucune image sautée), à cette taille, sans demande de réinitialisation, avec le
    // même type de projection et la même échelle (sinon les profondeurs gardées ne se comparent plus).
    const bool continuous = !resetRequested_ && historyValid_ && lastResolved_ + 1 == prepared_;
    const bool orthographic = proj_[3][3] != 0.0f;
    const float depthScale = packedDepthScale(proj_, orthographic);
    reset_ = !continuous || orthographic != orthographic_ || depthScale != depthScale_;
    orthographic_ = orthographic;
    depthScale_ = depthScale;
    historyValid_ = false; // seule une résolution exécutée avec succès le revalide
}

core::Result<> TaaFeature::refreshPasses(RenderGraph &graph)
{
    if (!enabled())
    {
        return {};
    }
    beginImage();
    const std::uint32_t next = last_ ^ 1u;
    for (const auto &[texture, handle] : {std::pair{in_.previousColor, color_[last_]}, std::pair{in_.previousInfo, info_[last_]},
                                          std::pair{in_.nextColor, color_[next]}, std::pair{in_.nextInfo, info_[next]}})
    {
        if (auto r = graph.setImportedTexture(texture, handle); !r)
        {
            return r;
        }
    }
    return {};
}

core::Result<> TaaFeature::declare(RenderGraphBuilder &builder)
{
    in_ = {};
    in_.motion = builder.aov(Aov::kMotion);
    in_.sceneDepth = builder.resources().sceneDepth;
    in_.linearDepth = builder.aov(Aov::kLinearDepth);
    if (!in_.motion.valid() || (!in_.sceneDepth.valid() && !in_.linearDepth.valid()))
    {
        return makeError(ErrorCode::kUnsupported, "TaaFeature: the scene pass has no motion vectors or no depth (requiredAovs)");
    }
    const rhi::Extent2D size = builder.resources().renderSize;
    if (auto r = ensureTargets(size); !r)
    {
        return r;
    }
    beginImage();
    const std::uint32_t next = last_ ^ 1u;

    RenderGraph &graph = builder.graph();
    in_.scene = builder.resources().sceneColor;
    const RgTextureDesc historyDesc{.format = kHistoryFormat, .size = size};
    in_.previousColor = graph.importTexture(kHistoryTexture, color_[last_], historyDesc);
    const RgTextureDesc infoDesc{.format = kInfoFormat, .size = size};
    in_.previousInfo = graph.importTexture(kInfoTexture, info_[last_], infoDesc);
    in_.nextColor = graph.importTexture("aa.taa.history.next", color_[next], historyDesc);
    in_.nextInfo = graph.importTexture("aa.taa.info.next", info_[next], infoDesc);
    // G1430 : ce que lisent les effets suivants (voir en tête du fichier).
    const rhi::Format sceneFormat = builder.resources().sceneFormat;
    const auto present = builder.presentPass(*this); // G1492 : la sortie est déjà sa première cible
    const bool handOff = !present && sceneFormat == kHistoryFormat && builder.sceneColorHandOffAllowed();
    const RgTexture sceneOut =
        present || handOff || builder.capabilities().maxColorAttachments < 3 ? RgTexture{} : builder.nextSceneColor(sceneFormat);
    const rhi::Format extra = sceneOut.valid() ? sceneFormat : rhi::Format::kUndefined;
    auto pass =
        present ? *present
                : graph.addPass("aa.taa.resolve", PassType::kRaster, [this, extra](RenderPassContext &ctx) { return resolve(ctx, extra); });
    if (sceneOut.valid())
    {
        pass.writeColor(sceneOut, rhi::LoadOp::kDontCare);
    }
    pass.writeColor(in_.nextColor, rhi::LoadOp::kDontCare).writeColor(in_.nextInfo, rhi::LoadOp::kDontCare);
    for (const RgTexture input : {in_.scene, in_.motion, in_.previousColor, in_.previousInfo, in_.sceneDepth, in_.linearDepth})
    {
        if (input.valid()) // readFinal : la passe de sortie du renderer est déclarée avant les effets
        {
            (void)(present ? pass.readFinal(input) : pass.read(input));
        }
    }
    if (handOff)
    {
        (void)builder.handOffSceneColor(in_.nextColor); // permis : `handOff`
    }
    else if (sceneOut.valid())
    {
        builder.replaceSceneColor();
    }
    else if (!present)
    {
        declareCopyToScene(builder, "aa.taa.copy", in_.nextColor);
    }
    return {};
}

core::Result<> TaaFeature::resolve(RenderPassContext &ctx, rhi::Format extra)
{
    // Le réglage dit d'où vient la profondeur ; s'il a changé après `beginFrame`, celle que cette image a préparée.
    bool sceneSampled = false;
    if (in_.sceneDepth.valid())
    {
        const auto texture = context_->device().textureDesc(ctx.texture(in_.sceneDepth));
        sceneSampled = texture.has_value() && rhi::hasFlag(texture->usage, rhi::TextureUsage::kSampled);
    }
    const bool useLinear = in_.linearDepth.valid() && (!settings_.sceneDepth || !sceneSampled);
    if (!useLinear && !sceneSampled)
    {
        return makeError(ErrorCode::kUnsupported, "TaaFeature: no depth to sample this frame (TaaSettings::sceneDepth)");
    }
    const PackedDepth depths = packedDepth(proj_, orthographic_, depthScale_, settings_.depthTolerance);
    const glm::vec2 pixels(static_cast<float>(size_.width), static_cast<float>(size_.height));
    const struct Push
    {
        glm::vec4 params;
        glm::vec4 flags;
        glm::vec4 depth;
        glm::vec4 size;
    } push{{static_cast<float>(std::clamp(settings_.maxAccumulatedFrames, 2u, 64u)), std::max(settings_.clipGamma, 0.0f),
            1.0f / std::max(settings_.motionTolerancePixels, 1e-3f), 0.0f},
           {reset_ ? 1.0f : 0.0f, settings_.clampHistory ? 1.0f : 0.0f, 0.0f, 0.0f},
           {useLinear ? depths.fromLinear : depths.fromScene, depths.bounds},
           {pixels, 1.0f / pixels}};
    const auto resolved = program(useLinear, extra != rhi::Format::kUndefined);
    if (!resolved)
    {
        return std::unexpected(resolved.error());
    }
    GraphicsState state;
    state.raster.cull = rhi::CullMode::kNone;
    const rhi::ColorTargetState color{.format = kHistoryFormat};
    const rhi::ColorTargetState info{.format = kInfoFormat};
    if (extra == rhi::Format::kUndefined)
    {
        state.colorTargets = {color, info};
    }
    else
    {
        state.colorTargets = {rhi::ColorTargetState{.format = extra}, color, info};
    }
    state.debugName = (*resolved)->name();
    auto pipeline = context_->pipelines().graphics(**resolved, state);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    const rhi::SamplerHandle nearest = context_->nearestSampler();
    rhi::BindGroupDesc desc;
    std::uint32_t binding = 0;
    for (const RgTexture texture :
         {in_.scene, in_.motion, useLinear ? in_.linearDepth : in_.sceneDepth, in_.previousColor, in_.previousInfo})
    {
        desc.entries.push_back({.binding = binding++,
                                .type = rhi::BindingType::kSampledTexture,
                                .texture = ctx.texture(texture),
                                .sampler = texture == in_.previousColor ? context_->linearSampler() : nearest});
    }
    desc.debugName = "aa.taa.resolve";
    auto group = frameGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    ctx.encoder().setPipeline(*pipeline);
    ctx.encoder().setBindGroup(1, *group);
    ctx.encoder().setPushConstants(asBytes(push));
    ctx.encoder().draw(3);
    historyValid_ = true;
    last_ ^= 1u;
    lastResolved_ = prepared_;
    resetRequested_ = false; // transmise à cette image
    return {};
}

core::Result<std::vector<std::array<float, 4>>> TaaFeature::readHistoryInfo() const
{
    if (!historyValid_)
    {
        return makeError(ErrorCode::kNotFound, "TaaFeature::readHistoryInfo: no history yet");
    }
    auto raw = context_->device().readTexture(info_[last_]);
    if (!raw)
    {
        return std::unexpected(raw.error());
    }
    std::vector<std::array<float, 4>> out(raw->size() / (4 * sizeof(std::uint16_t)));
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        std::uint64_t texel = 0;
        std::memcpy(&texel, raw->data() + i * sizeof texel, sizeof texel);
        const glm::vec4 info = glm::unpackHalf4x16(texel);
        const float depth = orthographic_ ? info.r / depthScale_ : depthScale_ / info.r;
        out[i] = {info.r > 0.0f ? depth : 0.0f, info.g, info.b, info.a};
    }
    return out;
}

} // namespace orosmo::renderer
