#include "orosmo/renderer/instance_renderer.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

GraphicsState instancedGraphicsState(const Mesh &layoutOf, rhi::CullMode cull, const SceneDrawInfo &info, bool lines)
{
    GraphicsState state;
    state.vertexBuffers = layoutOf.vertexBuffers();
    state.vertexBuffers.push_back({.binding = 1, .stride = sizeof(GpuInstance), .stepRate = rhi::VertexStepRate::kInstance});
    state.vertexAttributes = layoutOf.vertexAttributes();
    for (std::uint32_t i = 0; i < kInstanceAttributeCount; ++i)
    {
        state.vertexAttributes.push_back(
            {.location = kInstanceFirstLocation + i, .binding = 1, .format = rhi::VertexFormat::kFloat4, .offset = i * 16});
    }
    state.raster.cull = cull;
    state.raster.fill = lines ? rhi::FillMode::kLine : rhi::FillMode::kFill;
    // Mêmes règles que SceneRenderer::drawMesh : reverse-Z, le fil de fer passe à profondeur égale.
    state.depth = {true, true, lines ? rhi::CompareOp::kGreaterEqual : rhi::CompareOp::kGreater};
    state.depthFormat = info.depthFormat;
    state.colorTargets.clear();
    for (std::size_t i = 0; i < info.colorFormats.size(); ++i)
    {
        rhi::ColorTargetState t;
        t.format = info.colorFormats[i];
        t.writeMask = i == 0 ? rhi::ColorWriteMask::kAll : rhi::ColorWriteMask::kNone;
        state.colorTargets.push_back(t);
    }
    return state;
}

GraphicsState instancedGraphicsState(const Mesh &layoutOf, rhi::CullMode cull, const SceneDrawInfo &info, bool lines,
                                     const ShaderProgram &program)
{
    GraphicsState state = instancedGraphicsState(layoutOf, cull, info, lines);
    if (!info.colorFormats.empty())
    {
        // Comme SceneRenderer::record : une instance est opaque, elle écrit tous les AOV actifs que son programme sort.
        aovColorTargets(state.colorTargets, AovLayout(info.aovs), info.colorFormats.front(), lines ? AovSet{} : info.aovs,
                        program.reflection().colorOutputs);
    }
    applyDebugViewState(state, info.debugView, lines);
    return state;
}

bool readsInstanceHistory(const ShaderProgram &program) noexcept
{
    return std::ranges::any_of(
        program.reflection().bindings, [](const rhi::ReflectedBinding &b)
        { return b.set == kInstanceHistoryGroup && b.binding == kInstanceHistoryBinding && b.type == rhi::BindingType::kStorageBuffer; });
}

bool instanceHistorySupported(const rhi::Capabilities &capabilities) noexcept
{
    return capabilities.maxStorageBufferBindings > rhi::flatBinding(kInstanceHistoryGroup, kInstanceHistoryBinding);
}

std::vector<std::byte> instancedPushConstants(PipelineCache &pipelines, rhi::PipelineHandle pipeline, const InstanceMaterial &material,
                                              bool lines)
{
    std::vector<std::byte> bytes;
    if (const std::uint32_t pushSize = pipelines.pushConstantSize(pipeline); pushSize > 0)
    {
        bytes.assign(pushSize, std::byte{0});
        if (const std::size_t n = std::min<std::size_t>(pushSize, material.pushConstants.size()); n > 0)
        {
            std::memcpy(bytes.data(), material.pushConstants.data(), n);
        }
        if (pushSize >= sizeof(std::int32_t))
        {
            const std::int32_t flag = lines ? 1 : 0; // convention mesh.frag : premier entier = fil de fer
            std::memcpy(bytes.data(), &flag, sizeof flag);
        }
    }
    return bytes;
}

core::Result<std::unique_ptr<InstanceRenderer>> InstanceRenderer::create(rhi::Device &device, ShaderLibrary &library,
                                                                         PipelineCache &pipelines,
                                                                         const std::filesystem::path &shaderDirectory)
{
    auto program =
        library.loadGraphics(shaderDirectory / "mesh_instanced.vert", shaderDirectory / "mesh.frag", {{"OROSMO_INSTANCED", "1"}});
    if (!program)
    {
        return std::unexpected(program.error());
    }
    std::unique_ptr<InstanceRenderer> renderer(new InstanceRenderer(device, library, pipelines, shaderDirectory));
    renderer->defaultProgram_ = *program;
    return renderer;
}

InstanceRenderer::~InstanceRenderer()
{
    if (!historyGroup_.isNull())
    {
        device_.destroy(historyGroup_);
    }
}

core::Result<std::shared_ptr<ShaderProgram>> InstanceRenderer::resolveProgram(const InstanceMaterial &material,
                                                                              const SceneDrawInfo &info) const
{
    if (debugViewReplacesProgram(info.debugView))
    {
        // REN-35 (G170) : variante instanciée du programme de debug (albédo, surdessin, filaire ; UV2 : pas d'UV2, le gris violet).
        if (auto found = debugPrograms_.find(info.debugView); found != debugPrograms_.end())
        {
            return found->second;
        }
        const char *mode = info.debugView == DebugView::kAlbedo      ? "1"
                           : info.debugView == DebugView::kOverdraw  ? "2"
                           : info.debugView == DebugView::kWireframe ? "3"
                                                                     : "4";
        auto program = library_.loadGraphics(shaderDirectory_ / "mesh_instanced.vert", shaderDirectory_ / "debug_view.frag",
                                             {{"OROSMO_DEBUG_VIEW", mode}, {"OROSMO_INSTANCED", "1"}});
        if (!program)
        {
            return std::unexpected(program.error());
        }
        debugPrograms_.emplace(info.debugView, *program);
        return *program;
    }
    if (material.program)
    {
        return material.program;
    }
    if (info.defines.empty())
    {
        return defaultProgram_; // aucune définition : le programme d'avant, au bit près
    }
    if (auto found = definedPrograms_.find(info.defines); found != definedPrograms_.end())
    {
        return found->second;
    }
    // Les définitions de l'image (comme le programme par défaut d'un maillage, SceneRenderer::resolveProgram), puis l'instanciation.
    std::vector<Define> defines = info.defines;
    defines.emplace_back("OROSMO_INSTANCED", "1");
    if (!instanceHistorySupported(device_.capabilities()))
    {
        defines.emplace_back("OROSMO_NO_INSTANCE_HISTORY", "1");
    }
    auto program = library_.loadGraphics(shaderDirectory_ / "mesh_instanced.vert", shaderDirectory_ / "mesh.frag", defines);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    definedPrograms_.emplace(info.defines, *program);
    return *program;
}

core::Result<std::uint32_t> InstanceRenderer::addMesh(const Mesh &mesh)
{
    if (!mesh.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "InstanceRenderer::addMesh: empty mesh");
    }
    if (mesh.instanced())
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "InstanceRenderer::addMesh: the mesh has its own instance data (binding 1 is the instance buffer)");
    }
    if (mesh.vertexAttributes().size() > kInstanceFirstLocation)
    {
        return makeError(ErrorCode::kInvalidArgument, "InstanceRenderer::addMesh: more than " + std::to_string(kInstanceFirstLocation) +
                                                          " vertex attributes (locations 8 to 15 hold the instance)");
    }
    meshes_.push_back(&mesh);
    return static_cast<std::uint32_t>(meshes_.size() - 1);
}

std::uint32_t InstanceRenderer::addMaterial(InstanceMaterial material)
{
    materials_.push_back(std::move(material));
    return static_cast<std::uint32_t>(materials_.size() - 1);
}

bool InstanceRenderer::setMaterial(std::uint32_t id, InstanceMaterial material)
{
    if (id >= materials_.size())
        return false;
    materials_[id] = std::move(material);
    return true;
}

core::Result<> InstanceRenderer::upload(const InstanceBatchBuilder &batches, const SceneDrawInfo &info, bool history,
                                        InstanceDrawStats &stats)
{
    std::span<const GpuInstance> instances = batches.instances();
    const glm::vec3 origin = info.cameraOrigin;
    if (history && instances.size() > kMaxInstanceHistoryIndex)
    {
        return makeError(ErrorCode::kOutOfRange,
                         "InstanceRenderer::draw: more than 2^24 instances in one frame with motion or object-id AOVs");
    }
    if (origin != glm::vec3(0.0f) || history)
    {
        // Rendu relatif à la caméra (REN-02) : translations par rapport à la caméra, calculées ici une fois par instance.
        // M10 bis L10 : le rang de l'instance (indice de son historique) voyage dans `normal[2].w`.
        scratch_.assign(instances.begin(), instances.end());
        for (std::size_t i = 0; i < scratch_.size(); ++i)
        {
            GpuInstance &instance = scratch_[i];
            instance.model[3] -= glm::vec4(origin, 0.0f);
            if (history)
            {
                instance.normal[2].w = static_cast<float>(i);
            }
        }
        instances = scratch_;
    }
    if (history)
    {
        // Modèle de l'image précédente, relatif à l'origine de l'image précédente (comme Mesh::prepareTransform) ; sans suivi de
        // mouvement (AOV kMotion absent), le modèle courant relatif à l'origine courante.
        const std::span<const GpuInstance> sorted = batches.instances();
        const std::span<const InstanceAovData> aov = batches.aovData();
        const bool tracked = info.history.frame != 0;
        const glm::vec3 previousOrigin = tracked ? info.history.previousOrigin : origin;
        historyScratch_.resize(sorted.size());
        for (std::size_t i = 0; i < sorted.size(); ++i)
        {
            GpuInstanceHistory &h = historyScratch_[i];
            const bool moved = tracked && i < aov.size() && aov[i].hasPrevious;
            h.previousModel =
                moved ? aov[i].previousModel : glm::mat4(sorted[i].model[0], sorted[i].model[1], sorted[i].model[2], sorted[i].model[3]);
            h.previousModel[3] -= glm::vec4(previousOrigin, 0.0f);
            h.info[0] = i < aov.size() ? aov[i].objectId : 0u;
        }
        const std::uint64_t historyBytes = std::uint64_t{historyScratch_.size()} * sizeof(GpuInstanceHistory);
        if (!historyBuffer_.valid() || historyBuffer_.size() < historyBytes)
        {
            const std::uint64_t size = std::bit_ceil(std::max<std::uint64_t>(historyBytes, 64 * sizeof(GpuInstanceHistory)));
            rhi::BufferDesc desc;
            desc.size = size;
            desc.usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst;
            desc.debugName = "instances.history";
            auto buffer = GpuBuffer::create(device_, desc);
            if (!buffer)
            {
                return std::unexpected(buffer.error());
            }
            historyBuffer_ = std::move(*buffer); // l'ancien est détruit (destruction retardée par le RHI)
        }
        if (historyGroup_.isNull() || historyGroupBuffer_ != historyBuffer_.handle())
        {
            rhi::BindGroupDesc desc;
            desc.entries.push_back(
                {.binding = kInstanceHistoryBinding, .type = rhi::BindingType::kStorageBuffer, .buffer = historyBuffer_.handle()});
            desc.debugName = "instances.history";
            auto group = device_.createBindGroup(desc);
            if (!group)
            {
                return std::unexpected(group.error());
            }
            if (!historyGroup_.isNull())
            {
                device_.destroy(historyGroup_);
            }
            historyGroup_ = *group;
            historyGroupBuffer_ = historyBuffer_.handle();
        }
        if (auto r = historyBuffer_.update(0, std::as_bytes(std::span<const GpuInstanceHistory>(historyScratch_))); !r)
        {
            return r;
        }
        stats.uploadedBytes += historyBytes;
    }
    const std::uint64_t bytes = instances.size_bytes();
    if (!instanceBuffer_.valid() || instanceBuffer_.size() < bytes)
    {
        // Croissance par puissances de deux (au moins 64 instances) : pas de recréation à chaque image quand le nombre varie.
        const std::uint64_t size = std::bit_ceil(std::max<std::uint64_t>(bytes, 64 * sizeof(GpuInstance)));
        if (instanceBuffer_.valid())
        {
            if (auto r = instanceBuffer_.resize(size, false); !r)
            {
                return r;
            }
        }
        else
        {
            rhi::BufferDesc desc;
            desc.size = size;
            desc.usage = rhi::BufferUsage::kVertex | rhi::BufferUsage::kCopyDst;
            desc.debugName = "instances";
            auto buffer = GpuBuffer::create(device_, desc);
            if (!buffer)
            {
                return std::unexpected(buffer.error());
            }
            instanceBuffer_ = std::move(*buffer);
        }
    }
    stats.uploadedBytes += bytes;
    return instanceBuffer_.update(0, std::as_bytes(instances));
}

core::Result<> InstanceRenderer::preparePipeline(const SceneDrawInfo &info, std::uint32_t mesh, std::uint32_t material)
{
    if (mesh >= meshes_.size() || !meshes_[mesh]->valid() || material >= materials_.size())
    {
        return makeError(ErrorCode::kNotFound, "InstanceRenderer::preparePipeline: unknown mesh or material");
    }
    auto program = resolveProgram(materials_[material], info);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    GraphicsState state = instancedGraphicsState(*meshes_[mesh], materials_[material].cull, info, false, **program);
    state.debugName = (*program)->name() + ".instanced"; // comme `draw` (le nom n'entre pas dans la clé du cache)
    if (info.prepassFlag != 0 && state.depth.write)
    {
        state.depth = kAfterPrepassDepth;
        if (auto prepass = prepassPipeline(**program, state, info); !prepass)
        {
            return std::unexpected(prepass.error());
        }
    }
    auto pipeline = pipelines_.graphics(**program, state);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    return {};
}

core::Result<rhi::PipelineHandle> InstanceRenderer::prepassPipeline(const ShaderProgram &program, const GraphicsState &scene,
                                                                    const SceneDrawInfo &info)
{
    GraphicsState state = depthPrepassState(scene, info.prepassFlag, AovLayout(info.aovs).index(Aov::kNormals));
    state.debugName += ".prepass";
    return pipelines_.graphics(program, state);
}

core::Result<InstanceDrawStats> InstanceRenderer::draw(SceneRenderer &scene, const InstanceBatchBuilder &batches, bool wireframe)
{
    InstanceDrawStats stats;
    if (!batches.built())
    {
        return makeError(ErrorCode::kInvalidArgument, "InstanceRenderer::draw: call InstanceBatchBuilder::build first");
    }
    // Clés vérifiées avant tout envoi ou dessin : un identifiant inconnu ne laisse pas de dessin partiel.
    for (const InstanceBatch &batch : batches.batches())
    {
        if (batch.key.mesh >= meshes_.size() || !meshes_[batch.key.mesh]->valid())
        {
            return makeError(ErrorCode::kNotFound, "InstanceRenderer::draw: unknown or released mesh " + std::to_string(batch.key.mesh));
        }
        if (batch.key.material >= materials_.size())
        {
            return makeError(ErrorCode::kNotFound, "InstanceRenderer::draw: unknown material " + std::to_string(batch.key.material));
        }
    }
    auto info = scene.sceneDrawInfo();
    if (!info)
    {
        return std::unexpected(info.error());
    }
    if (batches.batches().empty())
    {
        return stats;
    }
    // REN-35 : le mode filaire ajoute le passage des arêtes, comme pour un maillage.
    wireframe = wireframe || info->debugView == DebugView::kWireframe;
    // Programmes résolus d'abord : l'historique n'est envoyé que si l'un d'eux le lit.
    std::vector<std::shared_ptr<ShaderProgram>> programs(materials_.size());
    bool history = false;
    for (const InstanceBatch &batch : batches.batches())
    {
        std::shared_ptr<ShaderProgram> &program = programs[batch.key.material];
        if (program)
        {
            continue;
        }
        auto resolved = resolveProgram(materials_[batch.key.material], *info);
        if (!resolved)
        {
            return std::unexpected(resolved.error());
        }
        program = *resolved;
        history = history || readsInstanceHistory(*program);
    }
    if (history && !instanceHistorySupported(device_.capabilities()))
    {
        return makeError(ErrorCode::kUnsupported,
                         "InstanceRenderer::draw: a program reads the instance history (group 2, binding 0) and the device "
                         "has too few storage buffer bindings (Capabilities::maxStorageBufferBindings)");
    }
    if (auto r = upload(batches, *info, history, stats); !r)
    {
        return std::unexpected(r.error());
    }

    // Pipelines, constantes et tampons résolus maintenant ; le rappel les joue dans la passe « scene » (endFrame).
    struct Command
    {
        rhi::PipelineHandle pipeline; // nul : même pipeline que la commande précédente
        rhi::BindGroupHandle textures;
        rhi::BindGroupHandle history; // M10 bis L10 : groupe 2 (historique des instances) si le programme le lit
        std::vector<std::byte> pushConstants;
        rhi::BufferHandle vertexBuffer;
        rhi::BufferHandle indexBuffer;
        std::uint32_t indexCount = 0;
        std::int32_t baseVertex = 0; // Mesh::vertexOffset
        std::uint32_t instanceCount = 0;
        std::uint32_t firstInstance = 0;
    };
    std::vector<Command> commands;
    commands.reserve(batches.batches().size() * (wireframe ? 2 : 1));
    std::vector<Command> prepassCommands; // les mêmes, dans la pré-passe de profondeur s'il y en a une
    rhi::PipelineHandle current;
    rhi::PipelineHandle currentPrepass;
    for (int pass = 0; pass < (wireframe ? 2 : 1); ++pass)
    {
        const bool lines = pass == 1;
        for (const InstanceBatch &batch : batches.batches())
        {
            const Mesh &mesh = *meshes_[batch.key.mesh];
            const InstanceMaterial &material = materials_[batch.key.material];
            const ShaderProgram &program = *programs[batch.key.material];

            GraphicsState state = instancedGraphicsState(mesh, material.cull, *info, lines, program);
            state.debugName = program.name() + ".instanced" + (lines ? ".lines" : "");
            const bool prepass = info->prepassFlag != 0 && !lines && state.depth.write; // vue de debug sans profondeur : pas de pré-passe
            if (prepass)
            {
                state.depth = kAfterPrepassDepth;
            }
            auto pipeline = pipelines_.graphics(program, state);
            if (!pipeline)
            {
                return std::unexpected(pipeline.error());
            }
            Command command;
            if (*pipeline != current)
            {
                command.pipeline = *pipeline;
                current = *pipeline;
                ++stats.pipelineChanges;
            }
            command.textures = material.textures;
            command.history = readsInstanceHistory(program) ? historyGroup_ : rhi::BindGroupHandle{};
            command.pushConstants = instancedPushConstants(pipelines_, *pipeline, material, lines);
            command.vertexBuffer = mesh.vertexBuffer();
            command.indexBuffer = mesh.indexBuffer();
            command.indexCount = mesh.indexCount();
            command.baseVertex = mesh.vertexOffset();
            command.instanceCount = batch.instanceCount;
            command.firstInstance = batch.firstInstance;
            if (prepass)
            {
                auto depthOnly = prepassPipeline(program, state, *info);
                if (!depthOnly)
                {
                    return std::unexpected(depthOnly.error());
                }
                Command early = command;
                early.pipeline = *depthOnly != currentPrepass ? *depthOnly : rhi::PipelineHandle{};
                currentPrepass = *depthOnly;
                if (early.pushConstants.size() >= sizeof(std::int32_t))
                {
                    std::memcpy(early.pushConstants.data(), &info->prepassFlag, sizeof(std::int32_t)); // comme SceneRenderer::playDraws
                }
                prepassCommands.push_back(std::move(early));
                ++stats.prepassDrawCalls;
            }
            commands.push_back(std::move(command));
            ++stats.drawCalls;
            stats.instances += batch.instanceCount;
        }
    }

    const rhi::BufferHandle instances = instanceBuffer_.handle();
    const auto play = [instances](std::vector<Command> list) -> SceneDrawCallback
    {
        return [list = std::move(list), instances](rhi::CommandEncoder &e, rhi::BindGroupHandle frameGroup) -> core::Result<>
        {
            for (const Command &c : list)
            {
                if (!c.pipeline.isNull())
                {
                    e.setPipeline(c.pipeline);
                    e.setBindGroup(0, frameGroup);
                }
                if (!c.textures.isNull())
                {
                    e.setBindGroup(1, c.textures);
                }
                if (!c.history.isNull())
                {
                    e.setBindGroup(kInstanceHistoryGroup, c.history);
                }
                if (!c.pushConstants.empty())
                {
                    e.setPushConstants(c.pushConstants);
                }
                e.setVertexBuffer(0, c.vertexBuffer);
                e.setVertexBuffer(1, instances);
                e.setIndexBuffer(c.indexBuffer, rhi::IndexType::kUint32);
                e.drawIndexed(c.indexCount, c.instanceCount, 0, c.baseVertex, c.firstInstance);
            }
            return {};
        };
    };
    auto record =
        scene.drawCustom(play(std::move(commands)), prepassCommands.empty() ? SceneDrawCallback{} : play(std::move(prepassCommands)));
    if (!record)
    {
        return std::unexpected(record.error());
    }
    return stats;
}

} // namespace orosmo::renderer
