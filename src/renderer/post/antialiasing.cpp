// REN-19 : anticrénelage spatial (FXAA, SMAA 1x avec diagonales, coins et seuil prédiqué : M10 bis L6), noms des modes, enregistrement des
// plugins. Le TAA est dans taa.cpp.
#include "orosmo/renderer/antialiasing.hpp"

#include "orosmo/renderer/frame_data.hpp"
#include "orosmo/renderer/scene_renderer.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <span>
#include <tuple>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr rhi::Format kOutFormat = rhi::Format::kRGBA16Float; // sortie avant la recopie dans la scène (comme post_effects)
constexpr std::uint32_t kSmaaMarkSize = 8;                    // côté d'un carré marqué, en pixels (smaa_tiles.frag, smaa_tiles.vert)
constexpr std::uint32_t kSmaaDrawnMarks = 4;                  // carrés marqués par côté d'un carré dessiné (smaa_tiles.vert)

constexpr std::uint32_t roundedUp(std::uint32_t value, std::uint32_t divisor) noexcept { return (value + divisor - 1) / divisor; }

// Réglages de smaa_weights.frag et taille de la cible (smaa_tiles.vert).
struct SmaaPush
{
    glm::vec4 params;
    glm::vec4 target;
};

template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept
{
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
                      { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
}

glm::vec2 texelSize(rhi::Extent2D size)
{
    return {1.0f / static_cast<float>(std::max(size.width, 1u)), 1.0f / static_cast<float>(std::max(size.height, 1u))};
}

} // namespace

const char *toString(AntiAliasingMode mode) noexcept
{
    switch (mode)
    {
        case AntiAliasingMode::kNone:
            return "none";
        case AntiAliasingMode::kFxaa:
            return "fxaa";
        case AntiAliasingMode::kSmaa:
            return "smaa";
        case AntiAliasingMode::kTaa:
            return "taa";
    }
    return "none";
}

std::optional<AntiAliasingMode> parseAntiAliasingMode(std::string_view name) noexcept
{
    for (const AntiAliasingMode mode : {AntiAliasingMode::kNone, AntiAliasingMode::kFxaa, AntiAliasingMode::kSmaa, AntiAliasingMode::kTaa})
    {
        if (equalsIgnoreCase(name, toString(mode)))
        {
            return mode;
        }
    }
    return std::nullopt;
}

// ── FXAA ────────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<std::unique_ptr<FxaaFeature>> FxaaFeature::create(std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "FxaaFeature::create: null context");
    }
    std::unique_ptr<FxaaFeature> feature(new FxaaFeature(std::move(context)));
    auto program = feature->context_->fullscreenProgram("fxaa.frag");
    if (!program)
    {
        return std::unexpected(program.error());
    }
    feature->program_ = *program;
    return feature;
}

std::optional<std::uint64_t> FxaaFeature::declareSignature() const
{
    return mixPassSignature(0, {settings_.edgeThreshold, settings_.edgeThresholdMin, settings_.subpixel});
}

core::Result<> FxaaFeature::declare(RenderGraphBuilder &builder)
{
    scene_ = builder.resources().sceneColor;
    push_ = {{texelSize(builder.resources().renderSize), settings_.edgeThreshold, settings_.edgeThresholdMin},
             {settings_.subpixel, 0.0f, 0.0f, 0.0f}};
    if (auto present = builder.presentPass(*this)) // G1433 : droit dans la sortie, par `presentScene`
    {
        present->readFinal(scene_);
        return {};
    }
    const RgTexture out = sceneOutput(builder, "aa.fxaa.out");
    builder.graph()
        .addPass(kName, PassType::kRaster, [this](RenderPassContext &ctx) { return draw(ctx, kOutFormat); })
        .read(scene_)
        .writeColor(out, rhi::LoadOp::kDontCare);
    declareCopyToScene(builder, "aa.fxaa.copy", out);
    return {};
}

core::Result<> FxaaFeature::draw(RenderPassContext &ctx, rhi::Format format)
{
    auto pipeline = fullscreenPipeline(*program_, format);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    rhi::BindGroupDesc desc;
    desc.entries.push_back(
        {.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(scene_), .sampler = context_->linearSampler()});
    desc.debugName = "aa.fxaa";
    auto group = frameGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    ctx.encoder().setPipeline(*pipeline);
    ctx.encoder().setBindGroup(1, *group);
    ctx.encoder().setPushConstants(asBytes(push_));
    ctx.encoder().draw(3);
    return {};
}

// ── SMAA 1x ─────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<std::unique_ptr<SmaaFeature>> SmaaFeature::create(std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "SmaaFeature::create: null context");
    }
    std::unique_ptr<SmaaFeature> feature(new SmaaFeature(std::move(context)));
    const std::filesystem::path &dir = feature->context_->shaderDirectory();
    auto edges = feature->context_->fullscreenProgram("smaa_edges.frag");
    if (!edges)
    {
        return std::unexpected(edges.error());
    }
    feature->edges_ = *edges;
    // Variante du seuil prédiqué : profondeur de la scène en liaison 1.
    auto predicated =
        feature->context_->library().loadGraphics(dir / "blit.vert", dir / "post" / "smaa_edges.frag", {{"OROSMO_SMAA_PREDICATION", "1"}});
    if (!predicated)
    {
        return std::unexpected(predicated.error());
    }
    feature->edgesPredicated_ = *predicated;
    return feature;
}

core::Result<> SmaaFeature::prepare(const FrameData &frame)
{
    invProj_ = frame.invProj;
    return {};
}

std::optional<std::uint64_t> SmaaFeature::declareSignature() const
{
    // `invProj_` est lue à l'exécution.
    const std::uint64_t s =
        mixPassSignature(0, {settings_.threshold, settings_.localContrastFactor, settings_.cornerRounding, settings_.predicationThreshold,
                             settings_.predicationScale, settings_.predicationStrength});
    return mixPassSignature(mixPassSignature(s, (std::uint64_t{settings_.maxSearchSteps} << 32) | settings_.maxDiagonalSearchSteps),
                            std::uint64_t{settings_.predication ? 1u : 0u});
}

// Une passe : `inputs` (liaisons 0, 1...), `push` en constantes poussées (vide : aucune). `tiles` valide : seulement les carrés marqués
// (programme de smaa_tiles.vert), sinon toute la cible.
core::Result<> SmaaFeature::draw(RenderPassContext &ctx, const ShaderProgram &program, rhi::Format format,
                                 std::initializer_list<RgTexture> inputs, std::span<const std::byte> push, const char *name,
                                 RgTexture tiles, rhi::SamplerHandle sampler)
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
                                .sampler = sampler.isNull() ? context_->nearestSampler() : sampler});
    }
    std::uint32_t vertices = 3;
    if (tiles.valid())
    {
        const rhi::Extent2D marks = ctx.desc(tiles).size;
        vertices = 6 * roundedUp(marks.width, kSmaaDrawnMarks) * roundedUp(marks.height, kSmaaDrawnMarks);
        desc.entries.push_back({.binding = 3,
                                .type = rhi::BindingType::kSampledTexture,
                                .texture = ctx.texture(tiles),
                                .sampler = context_->nearestSampler()});
    }
    desc.debugName = name;
    auto group = frameGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    ctx.encoder().setPipeline(*pipeline);
    ctx.encoder().setBindGroup(1, *group);
    if (!push.empty())
    {
        ctx.encoder().setPushConstants(push);
    }
    ctx.encoder().draw(vertices);
    return {};
}

core::Result<> SmaaFeature::presentScene(RenderPassContext &ctx, rhi::Format format)
{
    return draw(ctx, *blendAll_, format, {sceneInput_, weightsInput_}, {}, "aa.smaa.blend");
}

core::Result<> SmaaFeature::declare(RenderGraphBuilder &builder)
{
    RenderGraph &graph = builder.graph();
    const RgTexture scene = builder.resources().sceneColor;
    const RgTexture depth = settings_.predication ? builder.resources().sceneDepth : RgTexture{};
    const rhi::Extent2D size = builder.resources().renderSize;
    const RgTexture edges = graph.createTexture(kEdgesTexture, {.format = rhi::Format::kRG8Unorm, .size = size});
    const RgTexture weights = graph.createTexture(kWeightsTexture, {.format = rhi::Format::kRGBA8Unorm, .size = size});
    sceneInput_ = scene;
    weightsInput_ = weights;
    auto present = builder.presentPass(*this); // G1433 : le mélange va droit dans la sortie, par `presentScene`
    const std::filesystem::path &dir = context_->shaderDirectory();
    const std::filesystem::path fullscreen = dir / "blit.vert";
    const std::filesystem::path squares = dir / "post" / "smaa_tiles.vert"; // les carrés qui ont un contour (G1434)
    const auto load = [this](std::shared_ptr<ShaderProgram> &slot, const std::filesystem::path &vertex,
                             const std::filesystem::path &fragment) -> core::Result<>
    {
        if (slot == nullptr)
        {
            auto program = context_->library().loadGraphics(vertex, fragment);
            if (!program)
            {
                return std::unexpected(program.error());
            }
            slot = *program;
        }
        return {};
    };
    for (const auto &[used, slot, vertex, fragment] :
         {std::tuple{present.has_value(), &weightsAll_, fullscreen, dir / "post" / "smaa_weights.frag"},
          std::tuple{present.has_value(), &blendAll_, fullscreen, dir / "post" / "smaa_blend.frag"},
          std::tuple{!present.has_value(), &tiles_, fullscreen, dir / "post" / "smaa_tiles.frag"},
          std::tuple{!present.has_value(), &weights_, squares, dir / "post" / "smaa_weights.frag"},
          std::tuple{!present.has_value(), &blend_, squares, dir / "post" / "smaa_blend.frag"},
          std::tuple{!present.has_value(), &copy_, squares, dir / "blit.frag"}})
    {
        if (auto r = used ? load(*slot, vertex, fragment) : core::Result<>{}; !r)
        {
            return r;
        }
    }
    struct EdgePush
    {
        glm::vec4 params;
        glm::vec4 predication;
        glm::mat4 invProj;
    };
    static_assert(sizeof(EdgePush) == 96, "smaa_edges.frag : bloc de constantes poussées de 96 octets");
    const glm::vec4 edgeParams(settings_.threshold, std::max(settings_.localContrastFactor, 1.0f), 0.0f, 0.0f);
    const glm::vec4 predicationParams(std::max(settings_.predicationThreshold, 0.0f), std::max(settings_.predicationScale, 0.0f),
                                      std::clamp(settings_.predicationStrength, 0.0f, 1.0f), 0.0f);
    const SmaaPush push{{static_cast<float>(std::clamp(settings_.maxSearchSteps, 1u, 64u)),
                         static_cast<float>(std::min(settings_.maxDiagonalSearchSteps, 20u)),
                         std::clamp(settings_.cornerRounding, 0.0f, 1.0f), 0.0f},
                        {texelSize(size), 0.0f, 0.0f}};
    SmaaPush blendPush = push; // les carrés du mélange comptent leurs voisins (smaa_tiles.vert)
    blendPush.params.w = 1.0f;
    lastFramePredicated_ = false;

    auto edgePass =
        graph.addPass("aa.smaa.edges", PassType::kRaster,
                      [this, scene, depth, edgeParams, predicationParams](RenderPassContext &ctx)
                      {
                          // Seuil prédiqué seulement si la profondeur se lit dans un shader (sinon : seuil simple, sans erreur).
                          bool predicated = false;
                          if (depth.valid())
                          {
                              auto desc = context_->device().textureDesc(ctx.texture(depth));
                              predicated = desc.has_value() && rhi::hasFlag(desc->usage, rhi::TextureUsage::kSampled);
                          }
                          lastFramePredicated_ = predicated;
                          const EdgePush push{edgeParams, predicationParams, invProj_};
                          return predicated
                                     ? draw(ctx, *edgesPredicated_, rhi::Format::kRG8Unorm, {scene, depth}, asBytes(push), "aa.smaa.edges")
                                     : draw(ctx, *edges_, rhi::Format::kRG8Unorm, {scene}, asBytes(push), "aa.smaa.edges");
                      });
    edgePass.read(scene).writeColor(edges, rhi::LoadOp::kDontCare);
    if (depth.valid())
    {
        edgePass.read(depth);
    }
    if (present)
    {
        // Le mélange réécrit toute l'image de toute façon : les carrés ne serviraient qu'aux poids, et coûteraient autant qu'ils
        // rapportent.
        graph
            .addPass("aa.smaa.weights", PassType::kRaster, [this, edges, push](RenderPassContext &ctx)
                     { return draw(ctx, *weightsAll_, rhi::Format::kRGBA8Unorm, {edges}, asBytes(push), "aa.smaa.weights"); })
            .read(edges)
            .writeColor(weights, rhi::LoadOp::kDontCare);
        present->readFinal(scene).readFinal(weights);
        return {};
    }
    const RgTexture tiles =
        graph.createTexture("aa.smaa.tiles", {.format = rhi::Format::kR8Unorm,
                                              .size = {roundedUp(size.width, kSmaaMarkSize), roundedUp(size.height, kSmaaMarkSize)}});
    graph
        .addPass("aa.smaa.tiles", PassType::kRaster, [this, edges](RenderPassContext &ctx)
                 { return draw(ctx, *tiles_, rhi::Format::kR8Unorm, {edges}, {}, "aa.smaa.tiles", {}, context_->linearSampler()); })
        .read(edges)
        .writeColor(tiles, rhi::LoadOp::kDontCare);
    graph
        .addPass("aa.smaa.weights", PassType::kRaster, [this, edges, tiles, push](RenderPassContext &ctx)
                 { return draw(ctx, *weights_, rhi::Format::kRGBA8Unorm, {edges}, asBytes(push), "aa.smaa.weights", tiles); })
        .read(edges)
        .read(tiles)
        .writeColor(weights, rhi::LoadOp::kClear, {0.0f, 0.0f, 0.0f, 0.0f}); // hors des carrés : aucun poids
    // Les carrés mélangés passent par une texture à part (le mélange lit les voisins de la scène), puis reviennent à leur place : le
    // reste de la scène n'est ni lu ni écrit.
    // G1491 : la scène est la sortie quand l'effet d'avant l'a écrite, ou quand il n'y en a pas ; quatre octets suffisent alors.
    const rhi::Format blendedFormat = builder.resources().sceneFormat == rhi::Format::kRGBA8Unorm ? rhi::Format::kRGBA8Unorm : kOutFormat;
    const RgTexture blended = graph.createTexture("aa.smaa.blended", {.format = blendedFormat, .size = size});
    graph
        .addPass("aa.smaa.blend", PassType::kRaster, [this, scene, weights, tiles, blendPush, blendedFormat](RenderPassContext &ctx)
                 { return draw(ctx, *blend_, blendedFormat, {scene, weights}, asBytes(blendPush), "aa.smaa.blend", tiles); })
        .read(scene)
        .read(weights)
        .read(tiles)
        .writeColor(blended, rhi::LoadOp::kDontCare);
    graph
        .addPass("aa.smaa.copy", PassType::kRaster, [this, scene, blended, tiles, blendPush](RenderPassContext &ctx)
                 { return draw(ctx, *copy_, ctx.desc(scene).format, {blended}, asBytes(blendPush), "aa.smaa.copy", tiles); })
        .read(blended)
        .read(tiles)
        .writeColor(scene, rhi::LoadOp::kLoad);
    return {};
}

// ── Sélection et enregistrement ─────────────────────────────────────────────────────────────────────────────────────

core::Result<> AntiAliasing::select(AntiAliasingMode wanted) noexcept
{
    const bool available = wanted == AntiAliasingMode::kNone || (wanted == AntiAliasingMode::kTaa && taa != nullptr) ||
                           (wanted == AntiAliasingMode::kFxaa && fxaa != nullptr) || (wanted == AntiAliasingMode::kSmaa && smaa != nullptr);
    if (!available)
    {
        return makeError(ErrorCode::kUnsupported, std::string("AntiAliasing::select: '") + toString(wanted) + "' is not registered");
    }
    if (taa != nullptr)
    {
        taa->setEnabled(wanted == AntiAliasingMode::kTaa);
    }
    if (fxaa != nullptr)
    {
        fxaa->setEnabled(wanted == AntiAliasingMode::kFxaa);
    }
    if (smaa != nullptr)
    {
        smaa->setEnabled(wanted == AntiAliasingMode::kSmaa);
    }
    return {};
}

AntiAliasingMode AntiAliasing::mode() const noexcept
{
    if (taa != nullptr && taa->enabled())
    {
        return AntiAliasingMode::kTaa;
    }
    if (smaa != nullptr && smaa->enabled())
    {
        return AntiAliasingMode::kSmaa;
    }
    if (fxaa != nullptr && fxaa->enabled())
    {
        return AntiAliasingMode::kFxaa;
    }
    return AntiAliasingMode::kNone;
}

core::Result<TaaFeature *> addTemporalAntiAliasing(SceneRenderer &renderer, std::shared_ptr<PostContext> context)
{
    auto taa = TaaFeature::create(std::move(context));
    if (!taa)
    {
        return std::unexpected(taa.error());
    }
    (*taa)->setEnabled(false);
    auto registered = renderer.addFeature(std::move(*taa));
    if (!registered)
    {
        return std::unexpected(registered.error());
    }
    return static_cast<TaaFeature *>(*registered);
}

core::Result<AntiAliasing> addEdgeAntiAliasing(SceneRenderer &renderer, std::shared_ptr<PostContext> context)
{
    // Tout est créé avant d'enregistrer : un échec ne laisse aucun plugin à moitié installé.
    auto fxaa = FxaaFeature::create(context);
    if (!fxaa)
    {
        return std::unexpected(fxaa.error());
    }
    auto smaa = SmaaFeature::create(std::move(context));
    if (!smaa)
    {
        return std::unexpected(smaa.error());
    }
    (*fxaa)->setEnabled(false);
    (*smaa)->setEnabled(false);
    AntiAliasing aa;
    auto fx = renderer.addFeature(std::move(*fxaa));
    if (!fx)
    {
        return std::unexpected(fx.error());
    }
    auto sm = renderer.addFeature(std::move(*smaa));
    if (!sm)
    {
        renderer.removeFeature(FxaaFeature::kName);
        return std::unexpected(sm.error());
    }
    aa.fxaa = static_cast<FxaaFeature *>(*fx);
    aa.smaa = static_cast<SmaaFeature *>(*sm);
    return aa;
}

} // namespace orosmo::renderer
