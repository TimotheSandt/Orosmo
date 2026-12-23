#include "orosmo/anim/crowd.hpp"

#include "orosmo/core/hash.hpp"
#include "orosmo/core/log.hpp"
#include "orosmo/renderer/instance_renderer.hpp"
#include "orosmo/renderer/material.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>

namespace orosmo::anim
{

using core::ErrorCode;
using core::makeError;

namespace
{
struct GpuInfluence
{
    std::uint32_t joints[4];
    float weights[4];
};
static_assert(sizeof(GpuInfluence) == 32);

// Groupe des palettes : 2 (le 0 est l'image, le 1 le matériau PBR). Emplacement plat OpenGL : 2 × 8 + 0.
constexpr std::uint32_t kPaletteGroup = 2;
constexpr std::uint32_t kPaletteFlatBinding = kPaletteGroup * 8;

void hashMatrix(core::Fnv1a &hash, const core::Mat4 &m) noexcept
{
    for (int c = 0; c < 4; ++c)
    {
        for (int r = 0; r < 4; ++r)
        {
            hash.f32(m[c][r]);
        }
    }
}
} // namespace

bool CrowdRenderer::supportedBy(const rhi::Capabilities &capabilities) noexcept
{
    return capabilities.maxStorageBufferBindings > kPaletteFlatBinding;
}

CrowdRenderer::~CrowdRenderer() { device_.destroy(paletteGroup_); }

core::Result<std::unique_ptr<CrowdRenderer>> CrowdRenderer::create(rhi::Device &device, renderer::ShaderLibrary &library,
                                                                   renderer::PipelineCache &pipelines,
                                                                   const std::filesystem::path &shaderDirectory, const assets::Model &model,
                                                                   const assets::RenderModel &render, const CrowdOptions &options)
{
    if (!supportedBy(device.capabilities()))
    {
        return makeError(ErrorCode::kUnsupported, "CrowdRenderer: storage buffers read by the vertex shader at group 2 are required");
    }
    std::unique_ptr<CrowdRenderer> out(new CrowdRenderer(device, pipelines));
    out->library_ = &library;
    out->shaderDirectory_ = shaderDirectory;
    out->parents_ = nodeParents(model);
    out->skins_ = model.skins;
    for (const assets::SkinData &skin : model.skins)
    {
        out->skinOffsets_.push_back(out->jointCount_);
        out->jointCount_ += static_cast<std::uint32_t>(skin.joints.size());
    }
    out->jointBoxes_.assign(out->jointCount_, renderer::Aabb::empty());
    float minSum = std::numeric_limits<float>::infinity();
    float maxSum = -std::numeric_limits<float>::infinity();

    std::vector<char> seen(render.meshCount(), 0);
    bool warnedTextureLimit = false; // un seul avertissement par foule, comme PbrShaderCache
    for (const assets::RenderModel::Item &item : render.items())
    {
        const int skin = model.nodes[static_cast<std::size_t>(item.node)].skin;
        if (skin < 0 || seen[item.mesh] != 0)
        {
            continue;
        }
        const assets::RenderModel::MeshSource &src = render.meshSource(item.mesh);
        const std::optional<assets::MeshPrimitive> flat = assets::flatShaded(model.meshes[src.mesh].primitives[src.primitive]);
        const assets::MeshPrimitive &prim = flat ? *flat : model.meshes[src.mesh].primitives[src.primitive]; // comme RenderModel
        if (prim.joints.empty())
        {
            continue;
        }
        seen[item.mesh] = 1;
        const assets::SkinData &skinData = model.skins[static_cast<std::size_t>(skin)];
        const std::string name = "crowd." + model.meshes[src.mesh].name + "." + std::to_string(src.primitive);
        std::vector<GpuInfluence> influences(prim.joints.size());
        for (std::size_t v = 0; v < prim.joints.size(); ++v)
        {
            for (int k = 0; k < 4; ++k)
            {
                if (prim.joints[v][k] >= skinData.joints.size())
                {
                    return makeError(ErrorCode::kInvalidArgument, "CrowdRenderer: " + name + " vertex " + std::to_string(v) +
                                                                      " uses joint " + std::to_string(prim.joints[v][k]) +
                                                                      " beyond its skin");
                }
                influences[v].joints[k] = out->skinOffsets_[static_cast<std::size_t>(skin)] + prim.joints[v][k];
                influences[v].weights[k] = prim.weights[v][k];
            }
            // M10 L8c : boîte au repos des sommets que chaque os influence (agentBounds), somme des poids (non divisée au skinning).
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
            {
                sum += prim.weights[v][k];
                if (prim.weights[v][k] != 0.0f && v < prim.positions.size())
                {
                    out->jointBoxes_[influences[v].joints[k]].merge({prim.positions[v], prim.positions[v]});
                }
            }
            minSum = std::min(minSum, sum);
            maxSum = std::max(maxSum, sum);
        }
        const auto &materials = render.materials();
        const auto &material = prim.material >= 0 ? materials[static_cast<std::size_t>(prim.material)] : materials.back();
        // M10 bis L8 (A139 Q4) : même budget de textures que PbrShaderCache (normale du vernis, puis parallaxe, retirées au-delà).
        const std::uint32_t limit = device.capabilities().maxSampledTexturesPerStage;
        const renderer::PbrTextureFit fit = renderer::fitPbrTextureLimit(material->features(), options.extraDefines, limit);
        if ((fit.removed != 0 || !fit.fits) && !warnedTextureLimit)
        {
            warnedTextureLimit = true;
            LOG_WARNING("Crowd '", name, "': ", renderer::pbrSampledTextureCount(material->features(), options.extraDefines),
                        " sampled textures for ", limit, " allowed per fragment stage (Capabilities::maxSampledTexturesPerStage)",
                        (fit.removed & renderer::kPbrClearcoatNormalMap) != 0 ? "; drawn without its clearcoat normal map" : "",
                        (fit.removed & renderer::kPbrParallax) != 0 ? "; drawn without parallax" : "",
                        fit.fits ? "" : "; still over the limit", " (warned once)");
        }
        // M10 bis L9 : une foule est dessinée dans la passe de scène, avant la copie de la scène : sans transmission (G1164).
        const std::uint32_t features =
            fit.features & ~(renderer::kPbrTransmission | renderer::kPbrTransmissionMap | renderer::kPbrThicknessMap);
        std::vector<renderer::Define> defines = renderer::pbrDefines(features);
        defines.insert(defines.end(), options.extraDefines.begin(), options.extraDefines.end());
        defines.emplace_back("OROSMO_OUTSIDE_PREPASS", "1"); // G1315 : jamais d'éclairage lu à demi-résolution sans son calcul entier
        auto program = library.loadGraphics(shaderDirectory / "mesh_pbr_crowd.vert", shaderDirectory / "mesh_pbr.frag", defines);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        rhi::BufferDesc d;
        d.size = influences.size() * sizeof(GpuInfluence);
        d.usage = rhi::BufferUsage::kVertex;
        d.debugName = name + ".influences";
        auto buffer = renderer::GpuBuffer::create(device, d, std::as_bytes(std::span(influences)));
        if (!buffer)
        {
            return std::unexpected(buffer.error());
        }
        Batch batch;
        batch.mesh = &render.mesh(item.mesh);
        batch.program = *program;
        batch.defines = std::move(defines);
        batch.material = material;
        batch.cull = material->doubleSided() ? rhi::CullMode::kNone : rhi::CullMode::kBack;
        batch.influences = std::move(*buffer);
        out->batches_.push_back(std::move(batch));
    }
    if (out->batches_.empty())
    {
        return makeError(ErrorCode::kInvalidArgument, "CrowdRenderer: the model draws no skinned primitive");
    }
    out->minWeightSum_ = std::isfinite(minSum) ? minSum : 1.0f;
    out->maxWeightSum_ = std::isfinite(maxSum) ? maxSum : 1.0f;
    return out;
}

core::Result<std::unique_ptr<CrowdRenderer>> CrowdRenderer::create(const renderer::RenderContext &context, const AnimatedModel &model,
                                                                   const CrowdOptions &options)
{
    if (!supportedBy(context.device().capabilities()))
    {
        return makeError(ErrorCode::kUnsupported, "CrowdRenderer: storage buffers read by the vertex shader at group 2 are required");
    }
    assets::RenderModelOptions renderOptions;
    renderOptions.sourceKey = model.options().render.sourceKey + ".crowd";
    renderOptions.extraDefines = options.extraDefines;
    auto created = model.loader().createRenderModel(model.model(), renderOptions);
    if (!created)
    {
        return makeError(created.error().code, "CrowdRenderer: " + created.error().message);
    }
    auto render = std::make_unique<assets::RenderModel>(std::move(*created));
    auto crowd = create(context, model.model(), *render, options);
    if (!crowd)
    {
        return crowd;
    }
    (*crowd)->ownedRender_ = std::move(render);
    (*crowd)->clips_ = model.clips();
    (*crowd)->rest_ = restPose(model.model());
    return crowd;
}

core::Result<> CrowdRenderer::agentPalette(const Pose &pose, std::span<core::Mat4> out) const
{
    std::vector<core::Mat4> nodes; // à cet appel seul : plusieurs fils peuvent calculer leurs palettes ensemble
    return agentPalette(pose, out, nodes);
}

core::Result<> CrowdRenderer::agentPalette(const Pose &pose, std::span<core::Mat4> out, std::vector<core::Mat4> &nodes) const
{
    if (out.size() != jointCount_)
    {
        return makeError(ErrorCode::kInvalidArgument, "CrowdRenderer::agentPalette: expected " + std::to_string(jointCount_) + " matrices");
    }
    if (auto r = worldMatrices(parents_, pose, nodes); !r)
    {
        return r;
    }
    for (std::size_t s = 0; s < skins_.size(); ++s)
    {
        const std::span<core::Mat4> palette = out.subspan(skinOffsets_[s], skins_[s].joints.size());
        jointPalette(skins_[s], nodes, -1, palette);
    }
    return {};
}

core::Result<> CrowdRenderer::setAgents(std::span<const core::Mat4> worlds, std::span<const std::uint32_t> clips,
                                        std::span<const float> times)
{
    if (clips_.empty())
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "CrowdRenderer::setAgents: the crowd was not created from an AnimatedModel (no clips)");
    }
    if (worlds.size() != clips.size() || worlds.size() != times.size())
    {
        return makeError(ErrorCode::kInvalidArgument, "CrowdRenderer::setAgents: one clip and one time per agent");
    }
    for (std::size_t a = 0; a < worlds.size(); ++a)
    {
        if (clips[a] >= clips_.size())
        {
            return makeError(ErrorCode::kOutOfRange, "CrowdRenderer::setAgents: agent " + std::to_string(a) + " plays clip " +
                                                         std::to_string(clips[a]) + " of " + std::to_string(clips_.size()));
        }
        if (!std::isfinite(times[a]))
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "CrowdRenderer::setAgents: agent " + std::to_string(a) + " has a non-finite time");
        }
    }
    palettes_.resize(worlds.size() * jointCount_);
    revisions_.clear();
    clipAgents_.resize(worlds.size());
    for (std::size_t a = 0; a < worlds.size(); ++a)
    {
        const Clip &clip = clips_[clips[a]];
        float t = clip.duration() > 0.0f ? std::fmod(times[a], clip.duration()) : 0.0f;
        if (t < 0.0f)
        {
            t += clip.duration();
        }
        clipAgents_[a] = {clips[a], t};
        pose_ = rest_;
        if (auto r = clip.sample(t, pose_); !r)
        {
            return r;
        }
        if (auto r = agentPalette(pose_, std::span(palettes_).subspan(a * jointCount_, jointCount_), nodes_); !r)
        {
            return r;
        }
    }
    return upload(worlds);
}

std::uint64_t CrowdRenderer::agentRevision(std::size_t agent) const noexcept
{
    if (agent < clipAgents_.size() && agent < worlds_.size())
    {
        core::Fnv1a hash; // M10 L8c : la pose est fixée par le clip et le temps (ramené dans le clip)
        hashMatrix(hash, worlds_[agent]);
        hash.u64(clipAgents_[agent].clip);
        hash.f32(clipAgents_[agent].time);
        return hash.value();
    }
    return agent < revisions_.size() ? revisions_[agent] : 0;
}

core::Result<> CrowdRenderer::setAgents(std::span<const core::Mat4> worlds, std::span<const Pose> poses)
{
    if (worlds.size() != poses.size())
    {
        return makeError(ErrorCode::kInvalidArgument, "CrowdRenderer::setAgents: one pose per agent");
    }
    clipAgents_.clear();
    revisions_.resize(worlds.size());
    for (std::size_t a = 0; a < worlds.size(); ++a)
    {
        core::Fnv1a hash;
        hashMatrix(hash, worlds[a]);
        for (const Transform &t : poses[a].nodes)
        {
            for (int i = 0; i < 3; ++i)
            {
                hash.f32(t.translation[i]);
                hash.f32(t.scale[i]);
            }
            for (int i = 0; i < 4; ++i)
            {
                hash.f32(t.rotation[i]);
            }
        }
        revisions_[a] = hash.value();
    }
    return setPoses(worlds, poses);
}

core::Result<> CrowdRenderer::setPoses(std::span<const core::Mat4> worlds, std::span<const Pose> poses)
{
    palettes_.resize(worlds.size() * jointCount_);
    for (std::size_t a = 0; a < worlds.size(); ++a)
    {
        if (auto r = agentPalette(poses[a], std::span(palettes_).subspan(a * jointCount_, jointCount_), nodes_); !r)
        {
            return r;
        }
    }
    return upload(worlds);
}

core::Result<> CrowdRenderer::ensureBuffer(renderer::GpuBuffer &buffer, std::uint64_t bytes, rhi::BufferUsage usage, const char *name,
                                           bool &recreated)
{
    recreated = false;
    if (buffer.valid() && buffer.size() >= bytes)
    {
        return {};
    }
    // Croissance par puissances de deux : pas de recréation à chaque image quand le nombre d'agents varie.
    rhi::BufferDesc desc;
    desc.size = std::bit_ceil(std::max<std::uint64_t>(bytes, 4096));
    desc.usage = usage | rhi::BufferUsage::kCopyDst;
    desc.debugName = name;
    auto created = renderer::GpuBuffer::create(device_, desc);
    if (!created)
    {
        return std::unexpected(created.error());
    }
    buffer = std::move(*created);
    recreated = true;
    return {};
}

core::Result<> CrowdRenderer::setAgentPalettes(std::span<const core::Mat4> worlds, std::span<const core::Mat4> palettes)
{
    if (palettes.size() != worlds.size() * jointCount_)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "CrowdRenderer::setAgentPalettes: expected " + std::to_string(worlds.size() * jointCount_) + " palette matrices");
    }
    clipAgents_.clear();
    revisions_.resize(worlds.size());
    for (std::size_t a = 0; a < worlds.size(); ++a)
    {
        core::Fnv1a hash;
        hashMatrix(hash, worlds[a]);
        for (std::size_t j = 0; j < jointCount_; ++j)
        {
            hashMatrix(hash, palettes[a * jointCount_ + j]);
        }
        revisions_[a] = hash.value();
    }
    if (palettes.data() != palettes_.data())
    {
        palettes_.assign(palettes.begin(), palettes.end()); // gardées sur le CPU : agentBounds
    }
    return upload(worlds);
}

core::Result<> CrowdRenderer::upload(std::span<const core::Mat4> worlds)
{
    const std::span<const core::Mat4> palettes = palettes_;
    agents_ = worlds.size();
    worlds_.assign(worlds.begin(), worlds.end());
    if (agents_ == 0)
    {
        return {};
    }
    bool recreated = false;
    if (auto r = ensureBuffer(paletteBuffer_, palettes.size_bytes(), rhi::BufferUsage::kStorage, "crowd.palettes", recreated); !r)
    {
        return r;
    }
    if (recreated || paletteGroup_.isNull())
    {
        device_.destroy(paletteGroup_);
        rhi::BindGroupDesc gd;
        gd.debugName = "crowd.palettes";
        gd.entries.push_back({.binding = 0, .type = rhi::BindingType::kStorageBuffer, .buffer = paletteBuffer_.handle()});
        auto group = device_.createBindGroup(gd);
        if (!group)
        {
            return std::unexpected(group.error());
        }
        paletteGroup_ = *group;
    }
    return paletteBuffer_.update(0, std::as_bytes(palettes));
}

core::Result<std::shared_ptr<renderer::ShaderProgram>> CrowdRenderer::batchProgram(Batch &batch, bool areaLights)
{
    if (areaLights || library_ == nullptr)
    {
        return batch.program;
    }
    if (batch.programWithoutAreaLights == nullptr)
    {
        std::vector<renderer::Define> defines = batch.defines;
        defines.emplace_back(renderer::kNoAreaLightsDefine, "1");
        auto program = library_->loadGraphics(shaderDirectory_ / "mesh_pbr_crowd.vert", shaderDirectory_ / "mesh_pbr.frag", defines);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        batch.programWithoutAreaLights = *program;
    }
    return batch.programWithoutAreaLights;
}

// Programme d'une foule qui est dans la pré-passe : le sien, plus la sortie des normales quand la pré-passe les écrit (elles servent à
// l'éclairage à demi-résolution du décor autour d'elle).
core::Result<std::shared_ptr<renderer::ShaderProgram>> CrowdRenderer::prepassProgram(Batch &batch, const renderer::SceneDrawInfo &info)
{
    std::vector<renderer::Define> added;
    for (const renderer::Define &define : info.defines)
    {
        if (define.first == renderer::kNoAreaLightsDefine ||
            (info.prepassFlag == 3 && define.first == renderer::aovInfo(renderer::Aov::kNormals).define))
        {
            added.push_back(define);
        }
    }
    std::shared_ptr<renderer::ShaderProgram> &program = batch.prepassPrograms[added];
    if (program == nullptr)
    {
        std::vector<renderer::Define> defines = batch.defines;
        defines.insert(defines.end(), added.begin(), added.end());
        auto loaded = library_->loadGraphics(shaderDirectory_ / "mesh_pbr_crowd.vert", shaderDirectory_ / "mesh_pbr.frag", defines);
        if (!loaded)
        {
            return std::unexpected(loaded.error());
        }
        program = *loaded;
    }
    return program;
}

core::Result<CrowdDrawStats> CrowdRenderer::draw(renderer::SceneRenderer &scene, bool wireframe)
{
    CrowdDrawStats stats;
    auto info = scene.sceneDrawInfo();
    if (!info)
    {
        return std::unexpected(info.error());
    }
    if (agents_ == 0)
    {
        return stats;
    }
    // Instances : matrices relatives à la caméra (REN-02), premier os de la palette de chaque agent.
    scratch_.resize(agents_);
    for (std::size_t a = 0; a < agents_; ++a)
    {
        core::Mat4 m = worlds_[a];
        m[3] -= glm::vec4(info->cameraOrigin, 0.0f);
        for (int c = 0; c < 4; ++c)
        {
            scratch_[a].model[c] = m[c];
        }
        scratch_[a].info = glm::uvec4(static_cast<std::uint32_t>(a) * jointCount_, 0, 0, 0);
    }
    bool recreated = false;
    if (auto r = ensureBuffer(instanceBuffer_, scratch_.size() * sizeof(CrowdGpuInstance), rhi::BufferUsage::kVertex, "crowd.instances",
                              recreated);
        !r)
    {
        return std::unexpected(r.error());
    }
    if (auto r = instanceBuffer_.update(0, std::as_bytes(std::span(scratch_))); !r)
    {
        return std::unexpected(r.error());
    }
    stats.paletteBytes = static_cast<std::uint64_t>(agents_) * jointCount_ * sizeof(core::Mat4);

    struct Command
    {
        rhi::PipelineHandle pipeline;
        rhi::BindGroupHandle material;
        std::vector<std::byte> pushConstants;
        rhi::BufferHandle vertices;
        rhi::BufferHandle influences;
        rhi::BufferHandle indices;
        std::uint32_t indexCount = 0;
    };
    std::vector<Command> commands;
    std::vector<Command> prepassCommands; // les mêmes, dans la pré-passe de profondeur (G1484)
    const bool inPrepass = depthPrepass_ && library_ != nullptr && info->prepassFlag != 0;
    // G1420 : les définitions de l'image disent si la scène a (ou a eu) une lumière de surface.
    const bool areaLights =
        std::ranges::none_of(info->defines, [](const renderer::Define &define) { return define.first == renderer::kNoAreaLightsDefine; });
    for (int pass = 0; pass < (wireframe ? 2 : 1); ++pass)
    {
        const bool lines = pass == 1;
        for (Batch &batch : batches_)
        {
            const bool prepass = inPrepass && !lines;
            auto program = prepass ? prepassProgram(batch, *info) : batchProgram(batch, areaLights);
            if (!program)
            {
                return std::unexpected(program.error());
            }
            // Base commune avec le dessin instancié (cull, profondeur reverse-Z, cibles), puis nos trois liaisons de sommets.
            renderer::GraphicsState state = renderer::instancedGraphicsState(*batch.mesh, batch.cull, *info, lines);
            state.vertexBuffers = batch.mesh->vertexBuffers();
            state.vertexAttributes = batch.mesh->vertexAttributes();
            state.vertexBuffers.push_back({.binding = 1, .stride = sizeof(GpuInfluence), .stepRate = rhi::VertexStepRate::kVertex});
            state.vertexBuffers.push_back({.binding = 2, .stride = sizeof(CrowdGpuInstance), .stepRate = rhi::VertexStepRate::kInstance});
            state.vertexAttributes.push_back({.location = 5, .binding = 1, .format = rhi::VertexFormat::kUint4, .offset = 0});
            state.vertexAttributes.push_back({.location = 6, .binding = 1, .format = rhi::VertexFormat::kFloat4, .offset = 16});
            for (std::uint32_t c = 0; c < 4; ++c)
            {
                state.vertexAttributes.push_back({.location = 8 + c, .binding = 2, .format = rhi::VertexFormat::kFloat4, .offset = c * 16});
            }
            state.vertexAttributes.push_back({.location = 12, .binding = 2, .format = rhi::VertexFormat::kUint4, .offset = 64});
            state.debugName = (*program)->name() + ".crowd" + (lines ? ".lines" : "");
            if (prepass)
            {
                state.depth = renderer::kAfterPrepassDepth;
            }
            auto pipeline = pipelines_.graphics(**program, state);
            if (!pipeline)
            {
                return std::unexpected(pipeline.error());
            }
            Command c;
            c.pipeline = *pipeline;
            c.material = batch.material->group();
            c.pushConstants = renderer::instancedPushConstants(pipelines_, *pipeline, renderer::InstanceMaterial{}, lines);
            c.vertices = batch.mesh->vertexBuffer();
            c.influences = batch.influences.handle();
            c.indices = batch.mesh->indexBuffer();
            c.indexCount = batch.mesh->indexCount();
            if (prepass)
            {
                const renderer::AovLayout layout(info->aovs);
                renderer::GraphicsState early = state;
                renderer::aovColorTargets(early.colorTargets, layout, info->colorFormats.front(), {renderer::Aov::kNormals},
                                          (*program)->reflection().colorOutputs);
                early = renderer::depthPrepassState(std::move(early), info->prepassFlag, layout.index(renderer::Aov::kNormals));
                early.debugName += ".prepass";
                auto earlyPipeline = pipelines_.graphics(**program, early);
                if (!earlyPipeline)
                {
                    return std::unexpected(earlyPipeline.error());
                }
                Command first = c;
                first.pipeline = *earlyPipeline;
                if (first.pushConstants.size() >= sizeof(std::int32_t))
                {
                    std::memcpy(first.pushConstants.data(), &info->prepassFlag, sizeof(std::int32_t)); // comme SceneRenderer::playDraws
                }
                prepassCommands.push_back(std::move(first));
            }
            commands.push_back(std::move(c));
            ++stats.drawCalls;
            stats.instances += static_cast<std::uint32_t>(agents_);
        }
    }
    const rhi::BufferHandle instances = instanceBuffer_.handle();
    const rhi::BindGroupHandle palettes = paletteGroup_;
    const auto count = static_cast<std::uint32_t>(agents_);
    const auto play = [instances, palettes, count](std::vector<Command> list) -> renderer::SceneDrawCallback
    {
        return
            [list = std::move(list), instances, palettes, count](rhi::CommandEncoder &e, rhi::BindGroupHandle frameGroup) -> core::Result<>
        {
            for (const Command &c : list)
            {
                e.setPipeline(c.pipeline);
                e.setBindGroup(0, frameGroup);
                e.setBindGroup(1, c.material);
                e.setBindGroup(kPaletteGroup, palettes);
                if (!c.pushConstants.empty())
                {
                    e.setPushConstants(c.pushConstants);
                }
                e.setVertexBuffer(0, c.vertices);
                e.setVertexBuffer(1, c.influences);
                e.setVertexBuffer(2, instances);
                e.setIndexBuffer(c.indices, rhi::IndexType::kUint32);
                e.drawIndexed(c.indexCount, count, 0, 0, 0);
            }
            return {};
        };
    };
    auto record = scene.drawCustom(play(std::move(commands)),
                                   prepassCommands.empty() ? renderer::SceneDrawCallback{} : play(std::move(prepassCommands)));
    if (!record)
    {
        return std::unexpected(record.error());
    }
    return stats;
}

// ── M10 L8c : source de casters d'ombre ───────────────────────────────────────────────────────────────────────────────

renderer::Aabb CrowdRenderer::agentBounds(std::size_t agent) const
{
    if (agent >= agents_ || palettes_.size() < (agent + 1) * jointCount_)
    {
        return renderer::Aabb::empty();
    }
    // Un sommet dessiné vaut s × Σ (wₖ / s) Pₖ v (s : somme de ses poids, non divisée par le skinning) : dans s fois l'enveloppe des
    // boîtes posées de ses os, donc dans la réunion des boîtes posées agrandie de [min s, max s] depuis l'origine du modèle.
    renderer::Aabb posed = renderer::Aabb::empty();
    for (std::size_t j = 0; j < jointCount_; ++j)
    {
        if (jointBoxes_[j].valid())
        {
            posed.merge(jointBoxes_[j].transformed(palettes_[agent * jointCount_ + j]));
        }
    }
    if (!posed.valid())
    {
        return posed;
    }
    if (minWeightSum_ != 1.0f || maxWeightSum_ != 1.0f)
    {
        renderer::Aabb scaled = renderer::Aabb::empty();
        for (const float sum : {minWeightSum_, maxWeightSum_})
        {
            const glm::vec3 a = posed.min * sum;
            const glm::vec3 b = posed.max * sum;
            scaled.merge({glm::min(a, b), glm::max(a, b)});
        }
        posed = scaled;
    }
    return posed.transformed(worlds_[agent]);
}

core::Result<> CrowdRenderer::prepareShadowDraws(std::span<const std::uint32_t> items)
{
    if (!shadowProgram_)
    {
        if (library_ == nullptr)
        {
            return makeError(ErrorCode::kInvalidArgument, "CrowdRenderer: no shader library for the shadow variant");
        }
        auto program = library_->loadGraphics(shaderDirectory_ / "mesh_pbr_crowd.vert", shaderDirectory_ / "shadow_caster.frag",
                                              {{"OROSMO_CROWD_SHADOW", "1"}});
        if (!program)
        {
            return std::unexpected(program.error());
        }
        shadowProgram_ = *program;
    }
    // Instances des vues d'ombre : matrice MONDE de l'agent (les vues d'ombre sont en monde) et début de sa palette.
    shadowScratch_.resize(items.size());
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        const std::uint32_t agent = items[i];
        if (agent >= agents_)
        {
            return makeError(ErrorCode::kOutOfRange,
                             "CrowdRenderer::prepareShadowDraws: agent " + std::to_string(agent) + " of " + std::to_string(agents_));
        }
        for (int c = 0; c < 4; ++c)
        {
            shadowScratch_[i].model[c] = worlds_[agent][c];
        }
        shadowScratch_[i].info = glm::uvec4(agent * jointCount_, 0, 0, 0);
    }
    if (shadowScratch_.empty())
    {
        return {};
    }
    bool recreated = false;
    if (auto r = ensureBuffer(shadowInstanceBuffer_, shadowScratch_.size() * sizeof(CrowdGpuInstance), rhi::BufferUsage::kVertex,
                              "crowd.shadow.instances", recreated);
        !r)
    {
        return r;
    }
    return shadowInstanceBuffer_.update(0, std::as_bytes(std::span(shadowScratch_)));
}

core::Result<std::uint32_t> CrowdRenderer::recordShadowDraws(rhi::CommandEncoder &encoder, const glm::mat4 &viewProjection,
                                                             std::uint32_t first, std::uint32_t count)
{
    if (!shadowProgram_ || paletteGroup_.isNull() || !shadowInstanceBuffer_.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "CrowdRenderer::recordShadowDraws: prepareShadowDraws was not called");
    }
    if (count == 0)
    {
        return 0u;
    }
    std::uint32_t draws = 0;
    for (const Batch &batch : batches_)
    {
        // Même skinning que la passe de scène, position seule : sommets au repos (emplacement 0), influences, instances.
        renderer::GraphicsState state = renderer::shadowCasterState();
        for (const rhi::VertexBufferLayout &layout : batch.mesh->vertexBuffers())
        {
            if (layout.stepRate == rhi::VertexStepRate::kVertex)
            {
                state.vertexBuffers.push_back(layout);
            }
        }
        for (const rhi::VertexAttribute &attribute : batch.mesh->vertexAttributes())
        {
            if (attribute.location == 0)
            {
                state.vertexAttributes.push_back(attribute);
            }
        }
        state.vertexBuffers.push_back({.binding = 1, .stride = sizeof(GpuInfluence), .stepRate = rhi::VertexStepRate::kVertex});
        state.vertexBuffers.push_back({.binding = 2, .stride = sizeof(CrowdGpuInstance), .stepRate = rhi::VertexStepRate::kInstance});
        state.vertexAttributes.push_back({.location = 5, .binding = 1, .format = rhi::VertexFormat::kUint4, .offset = 0});
        state.vertexAttributes.push_back({.location = 6, .binding = 1, .format = rhi::VertexFormat::kFloat4, .offset = 16});
        for (std::uint32_t c = 0; c < 4; ++c)
        {
            state.vertexAttributes.push_back({.location = 8 + c, .binding = 2, .format = rhi::VertexFormat::kFloat4, .offset = c * 16});
        }
        state.vertexAttributes.push_back({.location = 12, .binding = 2, .format = rhi::VertexFormat::kUint4, .offset = 64});
        state.debugName = "shadow.caster.crowd";
        auto pipeline = pipelines_.graphics(*shadowProgram_, state);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        encoder.setPipeline(*pipeline);
        encoder.setBindGroup(kPaletteGroup, paletteGroup_);
        encoder.setPushConstants(std::as_bytes(std::span(&viewProjection, 1)));
        encoder.setVertexBuffer(0, batch.mesh->vertexBuffer());
        encoder.setVertexBuffer(1, batch.influences.handle());
        encoder.setVertexBuffer(2, shadowInstanceBuffer_.handle());
        encoder.setIndexBuffer(batch.mesh->indexBuffer(), rhi::IndexType::kUint32);
        encoder.drawIndexed(batch.mesh->indexCount(), count, 0, 0, first);
        ++draws;
    }
    return draws;
}

} // namespace orosmo::anim
