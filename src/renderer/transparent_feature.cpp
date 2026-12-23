#include "orosmo/renderer/transparent_feature.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

// 0 : écrit la profondeur ; 1 : mélangé, trié ; 2 : additif.
int groupOf(BlendMode mode) noexcept
{
    if (mode == BlendMode::kAdditive)
    {
        return 2;
    }
    return isTransparent(mode) ? 1 : 0;
}

struct Push
{
    std::int32_t wireframe = 0;
    float alpha = 1.0f;
    float cutoff = 0.5f;
    std::int32_t mode = 0;
};

} // namespace

std::vector<std::uint32_t> sortTransparents(std::span<const TransparentFeature::Entry> entries, const glm::vec3 &camera)
{
    std::vector<std::uint32_t> order(entries.size());
    for (std::uint32_t i = 0; i < order.size(); ++i)
    {
        order[i] = i;
    }
    const auto distance = [&](std::uint32_t i) { return glm::dot(entries[i].center - camera, entries[i].center - camera); };
    std::ranges::stable_sort(order,
                             [&](std::uint32_t a, std::uint32_t b)
                             {
                                 const int ga = groupOf(entries[a].material.mode);
                                 const int gb = groupOf(entries[b].material.mode);
                                 if (ga != gb)
                                 {
                                     return ga < gb;
                                 }
                                 if (ga == 0)
                                 {
                                     return false; // profondeur écrite : l'ordre de dépôt suffit
                                 }
                                 if (entries[a].material.priority != entries[b].material.priority)
                                 {
                                     return entries[a].material.priority < entries[b].material.priority;
                                 }
                                 return distance(a) > distance(b); // l'arrière d'abord
                             });
    return order;
}

core::Result<std::unique_ptr<TransparentFeature>> TransparentFeature::create(rhi::Device &device, ShaderLibrary &library,
                                                                             PipelineCache &pipelines,
                                                                             const std::filesystem::path &shaderDirectory)
{
    auto program = library.loadGraphics(shaderDirectory / "mesh.vert", shaderDirectory / "mesh.frag", {{"OROSMO_TRANSPARENT", "1"}});
    if (!program)
    {
        return std::unexpected(program.error());
    }
    std::unique_ptr<TransparentFeature> feature(new TransparentFeature());
    feature->device_ = &device;
    feature->library_ = &library;
    feature->shaderDirectory_ = shaderDirectory;
    feature->pipelines_ = &pipelines;
    feature->program_ = *program;
    return feature;
}

TransparentFeature::~TransparentFeature()
{
    if (device_ == nullptr)
    {
        return;
    }
    for (const rhi::BindGroupHandle group : resolveGroups_)
    {
        device_->destroy(group);
    }
    if (!sampler_.isNull())
    {
        device_->destroy(sampler_);
    }
}

core::Result<std::shared_ptr<ShaderProgram>> TransparentFeature::oitProgram(int variant)
{
    std::shared_ptr<ShaderProgram> &slot = oitPrograms_[static_cast<std::size_t>(variant - 1)];
    if (slot == nullptr)
    {
        auto program = library_->loadGraphics(shaderDirectory_ / "mesh.vert", shaderDirectory_ / "mesh.frag",
                                              {{"OROSMO_TRANSPARENT", "1"}, {"OROSMO_OIT", std::to_string(variant)}});
        if (!program)
        {
            return std::unexpected(program.error());
        }
        slot = *program;
    }
    return slot;
}

std::optional<std::uint64_t> TransparentFeature::passSignature() const
{
    if (entries_.empty())
    {
        return 1u;
    }
    if (!frameWeighted_ || std::ranges::none_of(entries_, [](const Entry &e) { return e.weightedBlended; }))
    {
        return 2u; // mode trié : une passe, comme avant REN-40
    }
    // REN-40 : les passes déclarées dépendent de l'organisation et de la présence des groupes 1 et 3.
    const bool depthWriters = std::ranges::any_of(entries_, [](const Entry &e) { return groupOf(e.material.mode) == 0; });
    const bool additive = std::ranges::any_of(entries_, [](const Entry &e) { return groupOf(e.material.mode) == 2; });
    std::uint64_t signature = mixPassSignature(3u, static_cast<std::uint64_t>(frameOitPasses_));
    signature = mixPassSignature(signature, std::uint64_t{depthWriters});
    return mixPassSignature(signature, std::uint64_t{additive});
}

core::Result<> TransparentFeature::prepare(const FrameData &frame)
{
    cameraPosition_ = glm::vec3(frame.cameraWorldHigh) + glm::vec3(frame.cameraWorldLow);
    return {};
}

// M10 bis L20 (A153 point 4) : ce que `SceneRenderer::drawMesh` faisait après sa recherche par `dynamic_cast` (même dépôt).
core::Result<> TransparentFeature::receiveTransparent(SceneRenderer &scene, Mesh &mesh, BlendMode mode)
{
    auto submitted = submit(scene, mesh, TransparentMaterial{.mode = mode, .alpha = 1.0f});
    return submitted ? core::Result<>{} : core::Result<>{std::unexpected(submitted.error())};
}

core::Result<> TransparentFeature::choosePipelines(SceneRenderer &scene, const Mesh &mesh, BlendMode mode, Entry &e)
{
    const BlendModeState state = blendModeState(mode);
    // M10 bis L9 (G1101) : un matériau PBR garde son programme (variante de mesh_pbr.frag aux définitions de l'image).
    const std::shared_ptr<PbrMaterial> pbr = mesh.material();
    const auto pbrVariant = [&](const char *oit) -> core::Result<std::shared_ptr<ShaderProgram>>
    {
        std::vector<Define> extra;
        if (oit != nullptr)
        {
            extra.emplace_back("OROSMO_OIT", oit);
        }
        return scene.pbrProgram(pbr->features(), extra);
    };
    GraphicsState gs;
    gs.vertexBuffers = mesh.vertexBuffers();
    gs.vertexAttributes = mesh.vertexAttributes();
    gs.raster.cull = pbr != nullptr ? mesh.cullMode() : rhi::CullMode::kNone; // PBR : face arrière éliminée sauf double face
    gs.raster.frontFace = mesh.frontFace();                                   // gl_FrontFacing juste sous un miroir (matériaux double face)
    gs.depth = {true, state.depthWrite, rhi::CompareOp::kGreater};            // reverse-Z
    gs.depthFormat = frameInfo_.depthFormat;
    gs.colorTargets.clear(); // le défaut de GraphicsState contient déjà une cible
    if (frameWeighted_ && groupOf(mode) == 1)
    {
        // REN-40 : accumulation (RGBA16F, ONE + ONE) et révélation (R16F, produit des 1 − alpha), sans écriture de profondeur.
        const rhi::BlendState accumulate{.enabled = true,
                                         .srcColor = rhi::BlendFactor::kOne,
                                         .dstColor = rhi::BlendFactor::kOne,
                                         .srcAlpha = rhi::BlendFactor::kOne,
                                         .dstAlpha = rhi::BlendFactor::kOne};
        const rhi::BlendState reveal{.enabled = true,
                                     .srcColor = rhi::BlendFactor::kZero,
                                     .dstColor = rhi::BlendFactor::kOneMinusSrcColor,
                                     .srcAlpha = rhi::BlendFactor::kZero,
                                     .dstAlpha = rhi::BlendFactor::kOneMinusSrcAlpha};
        const rhi::ColorTargetState accumulationTarget{.format = kOitAccumulationFormat, .blend = accumulate};
        const rhi::ColorTargetState revealageTarget{.format = kOitRevealageFormat, .blend = reveal};
        const bool single = frameOitPasses_ == OitPasses::kSinglePass;
        auto program = pbr != nullptr ? pbrVariant(single ? "1" : "2") : oitProgram(single ? 1 : 2);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        gs.colorTargets.push_back(accumulationTarget);
        if (single)
        {
            gs.colorTargets.push_back(revealageTarget);
        }
        gs.debugName = "transparent.oit." + std::string(blendModeName(mode));
        auto pipeline = pipelines_->graphics(**program, gs);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        e.pipeline = *pipeline;
        if (!single)
        {
            auto revealProgram = pbr != nullptr ? pbrVariant("3") : oitProgram(3);
            if (!revealProgram)
            {
                return std::unexpected(revealProgram.error());
            }
            gs.colorTargets.assign(1, revealageTarget);
            gs.debugName = "transparent.oit.revealage." + std::string(blendModeName(mode));
            auto revealPipeline = pipelines_->graphics(**revealProgram, gs);
            if (!revealPipeline)
            {
                return std::unexpected(revealPipeline.error());
            }
            e.revealagePipeline = *revealPipeline;
        }
        e.weightedBlended = true;
    }
    else
    {
        for (std::size_t i = 0; i < frameInfo_.colorFormats.size(); ++i)
        {
            rhi::ColorTargetState t;
            t.format = frameInfo_.colorFormats[i];
            t.writeMask = i == 0 ? rhi::ColorWriteMask::kAll : rhi::ColorWriteMask::kNone; // vecteurs de mouvement intacts
            if (i == 0)
            {
                t.blend = state.blend;
            }
            gs.colorTargets.push_back(t);
        }
        gs.debugName = "transparent." + std::string(blendModeName(mode));
        auto program = pbr != nullptr ? pbrVariant(nullptr) : core::Result<std::shared_ptr<ShaderProgram>>(program_);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        auto pipeline = pipelines_->graphics(**program, gs);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        e.pipeline = *pipeline;
    }
    e.pushSize = pbr != nullptr
                     ? std::min<std::uint32_t>(static_cast<std::uint32_t>(sizeof(Push)), pipelines_->pushConstantSize(e.pipeline))
                     : static_cast<std::uint32_t>(sizeof(Push));
    return {};
}

core::Result<std::uint32_t> TransparentFeature::submit(SceneRenderer &scene, Mesh &mesh, const TransparentMaterial &material)
{
    if (!mesh.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "TransparentFeature::submit: empty mesh");
    }
    if (!frameStarted_ || frameScene_ != &scene) // lu une fois par image : sa copie (formats, définitions) coûtait plus que le dépôt
    {
        auto info = scene.sceneDrawInfo();
        if (!info)
        {
            return std::unexpected(info.error());
        }
        frameInfo_ = std::move(*info);
        frameScene_ = &scene;
        memos_.clear();
    }
    // Origine d'aujourd'hui (un setCamera a pu passer depuis le dépôt d'avant) ; la tranche de l'image porte le bloc au GPU (anneau).
    if (auto r = mesh.prepareTransform(scene.cameraOrigin()); !r)
    {
        return std::unexpected(r.error());
    }
    // Transformation de CE dépôt, copiée maintenant dans une tranche de l'image (groupe 2 à décalage dynamique) : elle reste celle
    // du dépôt jusqu'à l'exécution différée à endFrame, même si le maillage est déplacé ou redéposé entre-temps.
    auto slice = scene.recordModelSlice(mesh);
    if (!slice)
    {
        return std::unexpected(slice.error());
    }
    // REN-40 : mode et organisation de l'OIT lus au premier dépôt de l'image, gardés pour tous ses dépôts.
    if (!frameStarted_)
    {
        frameStarted_ = true;
        frameWeighted_ = scene.transparencyMode() == TransparencyMode::kWeightedBlended;
        frameOitPasses_ = oitPassesFor(device_->capabilities(), oitPassesRequested_);
    }
    Entry e;
    const std::uint32_t features = mesh.material() != nullptr ? mesh.material()->features() : kNoPbr;
    const std::uint64_t generation = scene.programGeneration(); // la première lumière de surface change les programmes PBR en pleine image
    const auto same = [&](const SubmitMemo &memo)
    {
        return memo.generation == generation && memo.mode == material.mode && memo.features == features && memo.cull == mesh.cullMode() &&
               memo.frontFace == mesh.frontFace() && sameVertexLayouts(memo.layouts, mesh);
    };
    const auto recent = memos_.size() > 8 ? memos_.end() - 8 : memos_.begin();
    if (const auto memo = std::find_if(recent, memos_.end(), same); memo != memos_.end())
    {
        e.pipeline = memo->pipeline;
        e.revealagePipeline = memo->revealagePipeline;
        e.weightedBlended = memo->weightedBlended;
        e.pushSize = memo->pushSize;
    }
    else
    {
        if (auto r = choosePipelines(scene, mesh, material.mode, e); !r)
        {
            return std::unexpected(r.error());
        }
        memos_.push_back({generation, material.mode, features, mesh.cullMode(), mesh.frontFace(), mesh.layouts(), e.pipeline,
                          e.revealagePipeline, e.weightedBlended, e.pushSize});
    }
    e.pbr = mesh.material();
    e.modelOffset = *slice;
    e.textureGroup = mesh.textureGroup();
    e.vertexBuffer = mesh.vertexBuffer();
    e.indexBuffer = mesh.indexBuffer();
    e.indexCount = mesh.indexCount();
    e.baseVertex = mesh.vertexOffset();
    e.material = material;
    e.center = mesh.position() + material.centerOffset;
    e.sequence = static_cast<std::uint32_t>(entries_.size());
    entries_.push_back(e);
    return e.sequence;
}

void TransparentFeature::declareScenePass(RenderGraphBuilder &builder, const char *name, Draws draws)
{
    // Mêmes cibles que la passe « scene » (couleur puis chaque AOV actif, dans l'ordre de l'énumération : AovLayout) : les AOV
    // sont chargés et laissés intacts (masque nul du pipeline). Toutes doivent y être, sinon le pipeline (construit sur
    // `sceneDrawInfo().colorFormats`) ne correspond plus à la passe (ex. TAA : mouvement + profondeur linéaire, REN-19).
    const RenderGraphBuilder::Resources &r = builder.resources();
    auto pass = builder.graph().addPass(name, PassType::kRaster, [this, draws](RenderPassContext &ctx) { return play(ctx, draws); });
    pass.writeColor(r.sceneColor, rhi::LoadOp::kLoad);
    for (const RgTexture aov : r.aovs)
    {
        if (aov.valid())
        {
            pass.writeColor(aov, rhi::LoadOp::kLoad);
        }
    }
    pass.writeDepth(r.sceneDepth, rhi::LoadOp::kLoad);
}

core::Result<> TransparentFeature::declarePasses(RenderGraphBuilder &builder)
{
    const RenderGraphBuilder::Resources &r = builder.resources();
    if (entries_.empty() || !r.sceneDepth.valid())
    {
        entries_.clear();
        lastOrder_.clear();
        stats_ = {};
        return {};
    }
    if (!frameWeighted_ || std::ranges::none_of(entries_, [](const Entry &e) { return e.weightedBlended; }))
    {
        declareScenePass(builder, kPassName, Draws::kAll); // mode trié : la passe d'avant REN-40, inchangée
        return {};
    }
    // REN-40 : OIT pondéré. Les objets qui écrivent la profondeur d'abord (les accumulés les testent), puis l'accumulation, la
    // composition sur la couleur de la scène, enfin les additifs.
    if (std::ranges::any_of(entries_, [](const Entry &e) { return groupOf(e.material.mode) == 0; }))
    {
        declareScenePass(builder, kPassName, Draws::kDepthWriters);
    }
    RenderGraph &graph = builder.graph();
    const RgTexture accumulation =
        graph.createTexture("transparents.oit.accumulation", {.format = kOitAccumulationFormat, .size = r.renderSize});
    const RgTexture revealage = graph.createTexture("transparents.oit.revealage", {.format = kOitRevealageFormat, .size = r.renderSize});
    constexpr std::array<float, 4> kNothing{0.0f, 0.0f, 0.0f, 0.0f};
    constexpr std::array<float, 4> kAllRevealed{1.0f, 1.0f, 1.0f, 1.0f};
    auto accumulate =
        graph.addPass(kOitAccumulatePass, PassType::kRaster, [this](RenderPassContext &ctx) { return play(ctx, Draws::kOitAccumulate); });
    accumulate.writeColor(accumulation, rhi::LoadOp::kClear, kNothing);
    if (frameOitPasses_ == OitPasses::kSinglePass)
    {
        accumulate.writeColor(revealage, rhi::LoadOp::kClear, kAllRevealed);
    }
    accumulate.writeDepth(r.sceneDepth, rhi::LoadOp::kLoad); // test seulement : les pipelines n'écrivent pas la profondeur
    if (frameOitPasses_ == OitPasses::kTwoPasses)
    {
        graph.addPass(kOitRevealagePass, PassType::kRaster, [this](RenderPassContext &ctx) { return play(ctx, Draws::kOitRevealage); })
            .writeColor(revealage, rhi::LoadOp::kClear, kAllRevealed)
            .writeDepth(r.sceneDepth, rhi::LoadOp::kLoad);
    }
    const RgTexture scene = r.sceneColor;
    graph
        .addPass(kOitResolvePass, PassType::kRaster,
                 [this, accumulation, revealage, scene](RenderPassContext &ctx) { return resolve(ctx, accumulation, revealage, scene); })
        .read(accumulation)
        .read(revealage)
        .writeColor(scene, rhi::LoadOp::kLoad);
    if (std::ranges::any_of(entries_, [](const Entry &e) { return groupOf(e.material.mode) == 2; }))
    {
        declareScenePass(builder, kAdditivePass, Draws::kAdditive);
    }
    return {};
}

void TransparentFeature::frameEnded() noexcept
{
    entries_.clear(); // dépôts d'une image qui a échoué avant la passe : jamais rejoués à l'image suivante
    frame_.clear();
    frameTaken_ = false;
    frameStarted_ = false;
    frameScene_ = nullptr;
    memos_.clear();
    frameWeighted_ = false;
}

void TransparentFeature::takeFrame()
{
    if (frameTaken_)
    {
        return;
    }
    frameTaken_ = true;
    frame_ = std::move(entries_);
    entries_.clear();
    lastOrder_ = sortTransparents(frame_, cameraPosition_);
    stats_ = {};
    stats_.submitted = static_cast<std::uint32_t>(frame_.size());
    for (const Entry &entry : frame_)
    {
        switch (groupOf(entry.material.mode))
        {
            case 0:
                ++stats_.opaque;
                break;
            case 1:
                ++stats_.blended;
                break;
            default:
                ++stats_.additive;
                break;
        }
        if (entry.weightedBlended)
        {
            ++stats_.weightedBlended;
            stats_.oitPasses = frameOitPasses_;
        }
    }
}

core::Result<> TransparentFeature::play(RenderPassContext &ctx, Draws draws)
{
    takeFrame();
    rhi::CommandEncoder &e = ctx.encoder();
    for (const std::uint32_t index : lastOrder_)
    {
        const Entry &entry = frame_[index];
        const int group = groupOf(entry.material.mode);
        bool drawn = false;
        switch (draws)
        {
            case Draws::kAll:
                drawn = true;
                break;
            case Draws::kDepthWriters:
                drawn = group == 0;
                break;
            case Draws::kOitAccumulate:
            case Draws::kOitRevealage:
                drawn = entry.weightedBlended;
                break;
            case Draws::kAdditive:
                drawn = group == 2;
                break;
        }
        if (!drawn)
        {
            continue;
        }
        Push push;
        push.alpha = entry.material.alpha;
        push.cutoff = entry.material.cutoff;
        push.mode = static_cast<std::int32_t>(entry.material.mode);
        e.setPipeline(draws == Draws::kOitRevealage ? entry.revealagePipeline : entry.pipeline);
        e.setBindGroup(0, ctx.frame()->group);
        if (!entry.textureGroup.isNull())
        {
            e.setBindGroup(1, entry.textureGroup);
        }
        const std::uint32_t modelOffset = entry.modelOffset;
        e.setBindGroup(2, ctx.frame()->modelGroup, std::span(&modelOffset, 1));
        if (entry.pushSize > 0)
        {
            e.setPushConstants(std::as_bytes(std::span(&push, 1)).first(entry.pushSize));
        }
        e.setVertexBuffer(0, entry.vertexBuffer);
        e.setIndexBuffer(entry.indexBuffer, rhi::IndexType::kUint32);
        e.drawIndexed(entry.indexCount, 1, 0, entry.baseVertex);
        ++stats_.drawCalls;
    }
    return {};
}

core::Result<> TransparentFeature::resolve(RenderPassContext &ctx, RgTexture accumulation, RgTexture revealage, RgTexture scene)
{
    takeFrame();
    if (resolveProgram_ == nullptr)
    {
        auto program = library_->loadGraphics(shaderDirectory_ / "blit.vert", shaderDirectory_ / "oit_resolve.frag");
        if (!program)
        {
            return std::unexpected(program.error());
        }
        resolveProgram_ = *program;
    }
    if (sampler_.isNull())
    {
        rhi::SamplerDesc sd;
        sd.minFilter = rhi::Filter::kNearest;
        sd.magFilter = rhi::Filter::kNearest;
        sd.mipFilter = std::nullopt;
        sd.addressU = rhi::AddressMode::kClampToEdge;
        sd.addressV = rhi::AddressMode::kClampToEdge;
        sd.debugName = "transparents.oit";
        auto sampler = device_->createSampler(sd);
        if (!sampler)
        {
            return std::unexpected(sampler.error());
        }
        sampler_ = *sampler;
    }
    // Moyenne pondérée posée avec l'opacité 1 − révélation ; l'alpha de la scène suit le mélange de kBlend.
    GraphicsState state;
    state.raster.cull = rhi::CullMode::kNone;
    state.colorTargets.assign(1, rhi::ColorTargetState{.format = ctx.desc(scene).format,
                                                       .blend = {.enabled = true,
                                                                 .srcColor = rhi::BlendFactor::kSrcAlpha,
                                                                 .dstColor = rhi::BlendFactor::kOneMinusSrcAlpha,
                                                                 .srcAlpha = rhi::BlendFactor::kOne,
                                                                 .dstAlpha = rhi::BlendFactor::kOneMinusSrcAlpha}});
    state.debugName = "transparents.oit.resolve";
    auto pipeline = pipelines_->graphics(*resolveProgram_, state);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    // Les groupes de la composition précédente ne servent plus (destruction différée par le RHI jusqu'à la fin de leur image).
    for (const rhi::BindGroupHandle group : resolveGroups_)
    {
        device_->destroy(group);
    }
    resolveGroups_.clear();
    rhi::BindGroupDesc desc;
    desc.debugName = "transparents.oit.resolve";
    desc.entries.push_back(
        {.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(accumulation), .sampler = sampler_});
    desc.entries.push_back(
        {.binding = 1, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(revealage), .sampler = sampler_});
    auto group = device_->createBindGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    resolveGroups_.push_back(*group);
    rhi::CommandEncoder &e = ctx.encoder();
    e.setPipeline(*pipeline);
    e.setBindGroup(0, *group);
    e.draw(3);
    return {};
}

} // namespace orosmo::renderer
