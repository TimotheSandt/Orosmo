#include "orosmo/renderer/gpu_driven.hpp"

#include "orosmo/renderer/scene_renderer.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

// Bloc `CullBlock` de gpu_cull.comp (std140).
struct GpuCullParams
{
    glm::vec4 planes[6];
    glm::mat4 occlusionViewProj;
    glm::vec4 eye;
    glm::vec4 origin;
    glm::vec4 view;
    glm::vec4 hiz;
    glm::vec4 forward;
    std::uint32_t counts[4];
    glm::vec4 previousOrigin; // M10 bis L10 : origine de l'image précédente (historique des instances)
    std::uint32_t motion[4];  // numéro d'image, suivi du mouvement, capacité de l'historique, réservé
};
static_assert(sizeof(GpuCullParams) == 288, "CullBlock std140 : 6 vec4, un mat4, 8 vec4");
constexpr std::uint32_t kHistoryCullBinding = 7; // liaison de l'historique dans le groupe du culling (gpu_cull.comp)

constexpr std::uint32_t kStatsWords = 16; // en-tête du tampon des compteurs (stats[16] de gpu_cull.comp)
constexpr std::uint32_t kCounterCount = 12;
constexpr std::uint32_t kHizWorkgroup = 8; // local_size de hiz_build.comp
constexpr std::uint32_t kMaxWorkgroups = 65535;
constexpr std::uint32_t kCommandStride = sizeof(rhi::DrawIndexedIndirectCommand);
static_assert(kCommandStride == 20, "DrawIndexedIndirectCommand : 5 mots serrés (std430 de DrawCommand)");

bool sameLayout(const Mesh &a, const Mesh &b)
{
    const auto &la = a.vertexBuffers();
    const auto &lb = b.vertexBuffers();
    const auto &aa = a.vertexAttributes();
    const auto &ab = b.vertexAttributes();
    if (la.size() != lb.size() || aa.size() != ab.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < la.size(); ++i)
    {
        if (la[i].binding != lb[i].binding || la[i].stride != lb[i].stride || la[i].stepRate != lb[i].stepRate)
        {
            return false;
        }
    }
    for (std::size_t i = 0; i < aa.size(); ++i)
    {
        if (aa[i].location != ab[i].location || aa[i].binding != ab[i].binding || aa[i].format != ab[i].format ||
            aa[i].offset != ab[i].offset)
        {
            return false;
        }
    }
    return true;
}

std::uint32_t groupsFor(std::uint32_t size, std::uint32_t local) { return (size + local - 1) / local; }

} // namespace

GpuDrivenView GpuDrivenView::fromMatrices(const glm::mat4 &view, const glm::mat4 &projection, float viewportHeight, bool orthographic)
{
    GpuDrivenView out;
    out.cull = CullView::fromMatrices(view, projection, viewportHeight, orthographic);
    out.viewProjection = projection * view;
    return out;
}

bool GpuDrivenFeature::supportedBy(const rhi::Capabilities &caps) noexcept
{
    // firstInstance : chaque commande lit sa plage du tampon d'instances (commandes indirectes à firstInstance non nul).
    return caps.compute && caps.indirectDraw && caps.drawIndirectFirstInstance &&
           caps.maxStorageBufferBindings >= kGpuCullStorageBindings && caps.maxComputeWorkGroupSize[0] >= kGpuCullWorkgroupSize &&
           caps.maxComputeInvocations >= kGpuCullWorkgroupSize;
}

core::Result<std::unique_ptr<GpuDrivenFeature>> GpuDrivenFeature::create(rhi::Device &device, ShaderLibrary &library,
                                                                         PipelineCache &pipelines,
                                                                         const std::filesystem::path &shaderDirectory,
                                                                         const InstanceRenderer &meshes)
{
    if (!supportedBy(device.capabilities()))
    {
        return makeError(ErrorCode::kUnsupported, "GpuDrivenFeature: compute shaders, indirect draws and " +
                                                      std::to_string(kGpuCullStorageBindings) + " storage buffer bindings are required");
    }
    std::unique_ptr<GpuDrivenFeature> feature(new GpuDrivenFeature(device, library, pipelines, shaderDirectory, meshes));
    auto cull = library.loadCompute(shaderDirectory / "gpu_cull.comp");
    if (!cull)
    {
        return std::unexpected(cull.error());
    }
    auto cullHiz = library.loadCompute(shaderDirectory / "gpu_cull.comp", {{"OROSMO_HIZ", "1"}});
    if (!cullHiz)
    {
        return std::unexpected(cullHiz.error());
    }
    auto fromDepth = library.loadCompute(shaderDirectory / "hiz_build.comp", {{"OROSMO_HIZ_FROM_DEPTH", "1"}});
    if (!fromDepth)
    {
        return std::unexpected(fromDepth.error());
    }
    auto reduce = library.loadCompute(shaderDirectory / "hiz_build.comp");
    if (!reduce)
    {
        return std::unexpected(reduce.error());
    }
    feature->cullProgram_ = *cull;
    feature->cullHizProgram_ = *cullHiz;
    feature->hizDepthProgram_ = *fromDepth;
    feature->hizReduceProgram_ = *reduce;
    return feature;
}

GpuDrivenFeature::~GpuDrivenFeature()
{
    releaseHiz();
    if (!cullGroup_.isNull())
    {
        device_.destroy(cullGroup_);
    }
    if (!historyGroup_.isNull())
    {
        device_.destroy(historyGroup_);
    }
    if (!nearest_.isNull())
    {
        device_.destroy(nearest_);
    }
}

void GpuDrivenFeature::setOcclusion(bool enabled) noexcept
{
    occlusion_ = enabled;
    if (!enabled)
    {
        hizValid_ = false;
    }
}

core::Result<> GpuDrivenFeature::ensureBuffer(GpuBuffer &buffer, std::uint64_t size, rhi::BufferUsage usage, const char *name, bool exact)
{
    size = std::max<std::uint64_t>(size, 16);
    if (buffer.valid() && buffer.size() >= size)
    {
        return {};
    }
    rhi::BufferDesc desc;
    desc.size = exact ? size : std::bit_ceil(size);
    desc.usage = usage;
    desc.debugName = name;
    auto created = GpuBuffer::create(device_, desc);
    if (!created)
    {
        return std::unexpected(created.error());
    }
    buffer = std::move(*created);
    return {};
}

core::Result<> GpuDrivenFeature::ensurePools()
{
    const auto meshCount = static_cast<std::uint32_t>(meshes_.meshCount());
    bool rebuild = meshCount != meshCount_ || meshSlots_.size() != meshCount;
    for (std::uint32_t id = 0; id < meshCount && !rebuild; ++id)
    {
        const Mesh *mesh = meshes_.mesh(id);
        rebuild =
            mesh == nullptr || mesh->vertexBuffer() != meshSlots_[id].vertexBuffer || mesh->indexBuffer() != meshSlots_[id].indexBuffer;
    }
    if (!rebuild)
    {
        return {};
    }
    // Tout est construit dans des temporaires et publié seulement si toutes les allocations réussissent : un échec laisse l'état
    // précédent cohérent (et l'appel suivant retente la reconstruction).
    std::vector<Pool> pools;
    std::vector<MeshSlot> slots(meshCount);
    std::vector<PendingCopy> copies;
    for (std::uint32_t id = 0; id < meshCount; ++id)
    {
        const Mesh *mesh = meshes_.mesh(id);
        if (mesh == nullptr || !mesh->valid() || mesh->vertexBuffers().empty())
        {
            return makeError(ErrorCode::kNotFound,
                             "GpuDrivenFeature: mesh " + std::to_string(id) + " of the InstanceRenderer was released");
        }
        auto pool = std::ranges::find_if(pools, [&](const Pool &p) { return sameLayout(*p.layout, *mesh); });
        if (pool == pools.end())
        {
            pools.push_back({mesh, {}, {}, {}});
            pool = pools.end() - 1;
        }
        pool->meshes.push_back(id);
        slots[id].pool = static_cast<std::uint32_t>(pool - pools.begin());
    }
    std::uint32_t rank = 0;
    for (Pool &pool : pools)
    {
        const std::uint32_t stride = pool.layout->vertexBuffers()[0].stride;
        std::uint64_t vertexBytes = 0;
        std::uint64_t indexCount = 0;
        for (const std::uint32_t id : pool.meshes)
        {
            const Mesh &mesh = *meshes_.mesh(id);
            MeshSlot &slot = slots[id];
            if (vertexBytes / stride > 0x7FFFFFFFull || indexCount > 0xFFFFFFFFull)
            {
                return makeError(ErrorCode::kOutOfRange, "GpuDrivenFeature: geometry pool exceeds the indirect command offsets");
            }
            slot.rank = rank++;
            slot.vertexOffset = static_cast<std::int32_t>(vertexBytes / stride);
            slot.firstIndex = static_cast<std::uint32_t>(indexCount);
            slot.vertexBuffer = mesh.vertexBuffer();
            slot.indexBuffer = mesh.indexBuffer();
            vertexBytes += mesh.vertexBufferSize();
            indexCount += mesh.indexCount();
        }
        rhi::BufferDesc vd;
        vd.size = std::max<std::uint64_t>(vertexBytes, 16);
        vd.usage = rhi::BufferUsage::kVertex | rhi::BufferUsage::kCopyDst;
        vd.debugName = "gpudriven.pool.vertices";
        auto vertices = GpuBuffer::create(device_, vd);
        if (!vertices)
        {
            return std::unexpected(vertices.error());
        }
        rhi::BufferDesc id;
        id.size = std::max<std::uint64_t>(indexCount * sizeof(std::uint32_t), 16);
        id.usage = rhi::BufferUsage::kIndex | rhi::BufferUsage::kCopyDst;
        id.debugName = "gpudriven.pool.indices";
        auto indices = GpuBuffer::create(device_, id);
        if (!indices)
        {
            return std::unexpected(indices.error());
        }
        pool.vertices = std::move(*vertices);
        pool.indices = std::move(*indices);
        // Copies GPU (les maillages ont l'usage CopySrc), jouées au début de la passe de culling, avant la scène.
        for (const std::uint32_t meshId : pool.meshes)
        {
            const Mesh &mesh = *meshes_.mesh(meshId);
            const MeshSlot &slot = slots[meshId];
            copies.push_back({mesh.vertexBuffer(),
                              pool.vertices.handle(),
                              {.srcOffset = static_cast<std::uint64_t>(mesh.vertexOffset()) * stride,
                               .dstOffset = std::uint64_t(slot.vertexOffset) * stride,
                               .size = mesh.vertexBufferSize()}});
            copies.push_back({mesh.indexBuffer(),
                              pool.indices.handle(),
                              {.srcOffset = 0,
                               .dstOffset = std::uint64_t{slot.firstIndex} * sizeof(std::uint32_t),
                               .size = std::uint64_t{mesh.indexCount()} * sizeof(std::uint32_t)}});
        }
    }
    pools_ = std::move(pools);
    meshSlots_ = std::move(slots);
    pendingCopies_ = std::move(copies);
    meshCount_ = meshCount;
    tablesDirty_ = true;
    return {};
}

core::Result<> GpuDrivenFeature::ensureTables()
{
    const auto materialCount = static_cast<std::uint32_t>(meshes_.materialCount());
    if (!tablesDirty_ && materialCount == materialCount_ && scene_.keyVersion() == tablesKeyVersion_)
    {
        return {};
    }
    // Invalide le cache AVANT toute opération qui peut échouer : un échec reconstruit les tables à l'appel suivant.
    tablesDirty_ = true;
    // Commandes (matériau × maillages) et table combinée (rangs + capacités) : indices 32 bits dans gpu_cull.comp.
    const std::uint64_t commandCount = std::uint64_t{materialCount} * meshCount_;
    if (commandCount > 0xFFFFFFFFull - meshCount_ || commandCount > 0xFFFFFFFFull / kCommandStride)
    {
        return makeError(ErrorCode::kOutOfRange,
                         "GpuDrivenFeature: too many (mesh, material) commands (" + std::to_string(commandCount) + ")");
    }
    materialCount_ = materialCount;
    commandCount_ = static_cast<std::uint32_t>(commandCount);
    commandKeys_.assign(commandCount_, InstanceKey{});
    commandCapacity_.assign(commandCount_, 0);
    std::vector<std::uint32_t> meshByRank(meshCount_);
    for (std::uint32_t id = 0; id < meshCount_; ++id)
    {
        meshByRank[meshSlots_[id].rank] = id;
    }
    std::vector<rhi::DrawIndexedIndirectCommand> commands(commandCount_);
    std::vector<std::uint32_t> tables(meshCount_ + commandCount_);
    std::uint64_t firstInstance = 0;
    const auto &refs = scene_.keyReferences();
    for (std::uint32_t command = 0; command < commandCount_; ++command)
    {
        const std::uint32_t material = command / meshCount_;
        const std::uint32_t mesh = meshByRank[command % meshCount_];
        const InstanceKey key{mesh, material};
        const auto it = refs.find(key);
        const std::uint32_t capacity = it != refs.end() ? it->second : 0;
        if (firstInstance + capacity > 0xFFFFFFFFull / sizeof(GpuInstance))
        {
            return makeError(ErrorCode::kOutOfRange, "GpuDrivenFeature: too many instances for one buffer");
        }
        commandKeys_[command] = key;
        commandCapacity_[command] = capacity;
        commands[command] = {meshes_.mesh(mesh)->indexCount(), 0, meshSlots_[mesh].firstIndex, meshSlots_[mesh].vertexOffset,
                             static_cast<std::uint32_t>(firstInstance)};
        tables[meshCount_ + command] = capacity;
        firstInstance += capacity;
    }
    for (std::uint32_t id = 0; id < meshCount_; ++id)
    {
        tables[id] = meshSlots_[id].rank;
    }
    const std::uint64_t commandBytes = std::uint64_t{std::max<std::uint32_t>(commandCount_, 1)} * kCommandStride;
    if (auto r = ensureBuffer(tables_, std::uint64_t{std::max<std::size_t>(tables.size(), 1)} * sizeof(std::uint32_t),
                              rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst, "gpudriven.tables");
        !r)
    {
        return r;
    }
    if (auto r = ensureBuffer(template_, commandBytes, rhi::BufferUsage::kCopySrc | rhi::BufferUsage::kCopyDst, "gpudriven.template"); !r)
    {
        return r;
    }
    if (auto r =
            ensureBuffer(args_, commandBytes,
                         rhi::BufferUsage::kIndirect | rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst | rhi::BufferUsage::kCopySrc,
                         "gpudriven.args");
        !r)
    {
        return r;
    }
    if (auto r = ensureBuffer(instances_, std::max<std::uint64_t>(firstInstance, 1) * sizeof(GpuInstance),
                              rhi::BufferUsage::kVertex | rhi::BufferUsage::kStorage, "gpudriven.instances");
        !r)
    {
        return r;
    }
    if (!tables.empty())
    {
        if (auto r = tables_.update(0, std::as_bytes(std::span(tables))); !r)
        {
            return r;
        }
    }
    if (!commands.empty())
    {
        if (auto r = template_.update(0, std::as_bytes(std::span(commands))); !r)
        {
            return r;
        }
    }
    tablesKeyVersion_ = scene_.keyVersion();
    tablesDirty_ = false;
    return {};
}

core::Result<> GpuDrivenFeature::ensureCullGroup()
{
    std::vector<rhi::BufferHandle> buffers{params_.handle(), scene_.objectBuffer(), scene_.lodBuffer(), tables_.handle(),
                                           args_.handle(),   instances_.handle(),   stats_.handle()};
    if (historyThisFrame_)
    {
        buffers.push_back(history_.handle()); // liaison 7 de la variante OROSMO_INSTANCE_HISTORY
    }
    if (!cullGroup_.isNull() && buffers == cullGroupBuffers_)
    {
        return {};
    }
    if (!cullGroup_.isNull())
    {
        device_.destroy(cullGroup_);
        cullGroup_ = {};
    }
    rhi::BindGroupDesc desc;
    desc.debugName = "gpudriven.cull";
    desc.entries.push_back({.binding = 0, .type = rhi::BindingType::kUniformBuffer, .buffer = buffers[0]});
    for (std::uint32_t binding = 1; binding < buffers.size(); ++binding)
    {
        desc.entries.push_back({.binding = binding, .type = rhi::BindingType::kStorageBuffer, .buffer = buffers[binding]});
    }
    auto group = device_.createBindGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    cullGroup_ = *group;
    cullGroupBuffers_ = buffers;
    return {};
}

core::Result<> GpuDrivenFeature::ensureHistory(std::uint32_t slots)
{
    // Capacité par puissances de deux : la seconde moitié (suivi) commence à la capacité ; une croissance oublie le suivi (une image
    // sans mouvement) et remet le tampon à zéro (aucune entrée « valide » au hasard).
    const std::uint32_t capacity = std::bit_ceil(std::max<std::uint32_t>(slots, 64));
    if (!history_.valid() || historySlots_ != capacity)
    {
        const std::vector<GpuInstanceHistory> zeros(std::size_t{capacity} * 2, GpuInstanceHistory{glm::mat4(0.0f), {}});
        rhi::BufferDesc desc;
        desc.size = std::uint64_t{capacity} * 2 * sizeof(GpuInstanceHistory);
        desc.usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst;
        desc.debugName = "gpudriven.history";
        auto created = GpuBuffer::create(device_, desc, std::as_bytes(std::span(zeros)));
        if (!created)
        {
            return std::unexpected(created.error());
        }
        history_ = std::move(*created);
        historySlots_ = capacity;
    }
    if (historyGroup_.isNull() || historyGroupBuffer_ != history_.handle())
    {
        rhi::BindGroupDesc desc;
        desc.entries.push_back({.binding = kInstanceHistoryBinding, .type = rhi::BindingType::kStorageBuffer, .buffer = history_.handle()});
        desc.debugName = "gpudriven.history";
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
        historyGroupBuffer_ = history_.handle();
    }
    if (!cullHistoryProgram_)
    {
        auto plain = library_.loadCompute(shaderDirectory_ / "gpu_cull.comp", {{"OROSMO_INSTANCE_HISTORY", "1"}});
        if (!plain)
        {
            return std::unexpected(plain.error());
        }
        auto hiz = library_.loadCompute(shaderDirectory_ / "gpu_cull.comp", {{"OROSMO_HIZ", "1"}, {"OROSMO_INSTANCE_HISTORY", "1"}});
        if (!hiz)
        {
            return std::unexpected(hiz.error());
        }
        cullHistoryProgram_ = *plain;
        cullHizHistoryProgram_ = *hiz;
    }
    return {};
}

void GpuDrivenFeature::releaseHiz() noexcept
{
    for (rhi::BindGroupHandle group : hizLevelGroups_)
    {
        device_.destroy(group);
    }
    hizLevelGroups_.clear();
    device_.destroy(hizSampleGroup_);
    hizSampleGroup_ = {};
    device_.destroy(hiz_);
    hiz_ = {};
    hizDepth_ = {};
    hizSize_ = {};
    hizLevels_ = 0;
    hizValid_ = false;
}

core::Result<> GpuDrivenFeature::ensureHiz(rhi::Extent2D size)
{
    if (!hiz_.isNull() && hizSize_.width == size.width && hizSize_.height == size.height)
    {
        return {};
    }
    releaseHiz();
    if (nearest_.isNull())
    {
        rhi::SamplerDesc sd;
        sd.minFilter = rhi::Filter::kNearest;
        sd.magFilter = rhi::Filter::kNearest;
        sd.mipFilter = rhi::Filter::kNearest;
        sd.addressU = rhi::AddressMode::kClampToEdge;
        sd.addressV = rhi::AddressMode::kClampToEdge;
        sd.addressW = rhi::AddressMode::kClampToEdge;
        auto sampler = device_.createSampler(sd);
        if (!sampler)
        {
            return std::unexpected(sampler.error());
        }
        nearest_ = *sampler;
    }
    rhi::TextureDesc td;
    td.format = rhi::Format::kR32Float;
    td.size = {size.width, size.height, 1};
    td.mipLevels = 0; // chaîne complète
    td.usage = rhi::TextureUsage::kStorage | rhi::TextureUsage::kSampled | rhi::TextureUsage::kCopySrc;
    td.debugName = "gpudriven.hiz";
    auto texture = device_.createTexture(td);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    hiz_ = *texture;
    // hizSize_ n'est mémorisée qu'une fois tous les groupes créés : un échec libère l'état partiel (l'appel suivant reconstruit).
    auto fail = [this](const core::Error &error) -> core::Result<>
    {
        releaseHiz();
        return std::unexpected(error);
    };
    auto real = device_.textureDesc(hiz_);
    if (!real)
    {
        return fail(real.error());
    }
    hizLevels_ = real->mipLevels;
    rhi::BindGroupDesc sample;
    sample.debugName = "gpudriven.hiz.sample";
    sample.entries.push_back({.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = hiz_, .sampler = nearest_});
    auto sampleGroup = device_.createBindGroup(sample);
    if (!sampleGroup)
    {
        return fail(sampleGroup.error());
    }
    hizSampleGroup_ = *sampleGroup;
    hizLevelGroups_.assign(hizLevels_, rhi::BindGroupHandle{});
    for (std::uint32_t level = 1; level < hizLevels_; ++level)
    {
        rhi::BindGroupDesc reduce;
        reduce.debugName = "gpudriven.hiz.level";
        reduce.entries.push_back({.binding = 0, .type = rhi::BindingType::kStorageImage, .texture = hiz_, .mipLevel = level - 1});
        reduce.entries.push_back({.binding = 1, .type = rhi::BindingType::kStorageImage, .texture = hiz_, .mipLevel = level});
        auto group = device_.createBindGroup(reduce);
        if (!group)
        {
            return fail(group.error());
        }
        hizLevelGroups_[level] = *group;
    }
    hizSize_ = size;
    return {};
}

core::Result<> GpuDrivenFeature::buildHiz(RenderPassContext &ctx, rhi::TextureHandle depth)
{
    auto depthDesc = device_.textureDesc(depth);
    if (!depthDesc || !rhi::hasFlag(depthDesc->usage, rhi::TextureUsage::kSampled))
    {
        // Profondeur non échantillonnable (SceneRenderer::setDepthAsTextureEnabled(false)) : pas de Hi-Z, pas d'occlusion.
        hizValid_ = false;
        return {};
    }
    if (depth != hizDepth_ || hizLevelGroups_[0].isNull())
    {
        if (!hizLevelGroups_[0].isNull())
        {
            device_.destroy(hizLevelGroups_[0]);
            hizLevelGroups_[0] = {};
        }
        rhi::BindGroupDesc first;
        first.debugName = "gpudriven.hiz.depth";
        first.entries.push_back({.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = depth, .sampler = nearest_});
        first.entries.push_back({.binding = 1, .type = rhi::BindingType::kStorageImage, .texture = hiz_, .mipLevel = 0});
        auto group = device_.createBindGroup(first);
        if (!group)
        {
            return std::unexpected(group.error());
        }
        hizLevelGroups_[0] = *group;
        hizDepth_ = depth;
    }
    auto fromDepth = pipelines_.compute(*hizDepthProgram_);
    if (!fromDepth)
    {
        return std::unexpected(fromDepth.error());
    }
    auto reduce = pipelines_.compute(*hizReduceProgram_);
    if (!reduce)
    {
        return std::unexpected(reduce.error());
    }
    rhi::CommandEncoder &e = ctx.encoder();
    for (std::uint32_t level = 0; level < hizLevels_; ++level)
    {
        const std::uint32_t w = std::max(hizSize_.width >> level, 1u);
        const std::uint32_t h = std::max(hizSize_.height >> level, 1u);
        e.bindComputePipeline(level == 0 ? *fromDepth : *reduce);
        e.setBindGroup(0, hizLevelGroups_[level]);
        e.dispatch(groupsFor(w, kHizWorkgroup), groupsFor(h, kHizWorkgroup), 1);
    }
    // Lue par le culling de l'image suivante, avec la vue-projection de CETTE image.
    hizValid_ = true;
    hizViewProj_ = frameViewProj_;
    return {};
}

core::Result<GpuDrawStats> GpuDrivenFeature::draw(SceneRenderer &scene, const ObjectSet &objects, const GpuDrivenView &view,
                                                  const GpuDrivenOptions &options)
{
    auto info = scene.sceneDrawInfo();
    if (!info)
    {
        return std::unexpected(info.error());
    }
    if (pending_ && lastDrawFrame_ == scene.frameSerial())
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "GpuDrivenFeature::draw: already called for this frame (the command buffers are reused)");
    }
    GpuDrawStats stats;
    auto synced = scene_.sync(device_, objects);
    if (!synced)
    {
        return std::unexpected(synced.error());
    }
    stats.sync = *synced;
    if (auto r = ensurePools(); !r)
    {
        return std::unexpected(r.error());
    }
    if (auto r = ensureTables(); !r)
    {
        return std::unexpected(r.error());
    }
    const std::uint32_t slots = scene_.slotCount();
    if (groupsFor(slots, kGpuCullWorkgroupSize) > std::min(kMaxWorkgroups, device_.capabilities().maxComputeWorkGroupCount[0]))
    {
        return makeError(ErrorCode::kOutOfRange,
                         "GpuDrivenFeature::draw: too many object slots for one dispatch (" + std::to_string(slots) + ")");
    }
    if (auto r = ensureBuffer(stats_, (std::uint64_t{kStatsWords} + std::max<std::uint32_t>(slots, 1)) * sizeof(std::uint32_t),
                              rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst | rhi::BufferUsage::kCopySrc, "gpudriven.stats");
        !r)
    {
        return std::unexpected(r.error());
    }
    if (!zeros_.valid())
    {
        const std::vector<std::byte> zero(kStatsWords * sizeof(std::uint32_t), std::byte{0});
        rhi::BufferDesc desc;
        desc.size = zero.size();
        desc.usage = rhi::BufferUsage::kCopySrc;
        desc.debugName = "gpudriven.zeros";
        auto created = GpuBuffer::create(device_, desc, zero);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        zeros_ = std::move(*created);
    }
    if (auto r =
            ensureBuffer(params_, sizeof(GpuCullParams), rhi::BufferUsage::kUniform | rhi::BufferUsage::kCopyDst, "gpudriven.params", true);
        !r)
    {
        return std::unexpected(r.error());
    }

    // M10 bis L10 : programmes des matériaux résolus comme InstanceRenderer::draw (définitions de l'image, mode de debug) ; l'historique
    // des instances n'est tenu que si l'un d'eux le lit.
    std::vector<std::shared_ptr<ShaderProgram>> programs(materialCount_);
    SceneDrawInfo programInfo = *info;
    if (std::ranges::any_of(info->defines, [](const Define &d) { return d.first == "OROSMO_HALF_FAST_EDGES"; }))
    {
        programInfo.defines.emplace_back("OROSMO_OUTSIDE_PREPASS", "1"); // G1315 : absents de la pré-passe, calcul entier gardé
    }
    bool history = false;
    for (std::uint32_t material = 0; material < materialCount_; ++material)
    {
        auto resolved = meshes_.resolveProgram(*meshes_.material(material), programInfo);
        if (!resolved)
        {
            return std::unexpected(resolved.error());
        }
        programs[material] = *resolved;
        history = history || readsInstanceHistory(**resolved);
    }
    if (history &&
        (!instanceHistorySupported(device_.capabilities()) || device_.capabilities().maxStorageBufferBindings <= kHistoryCullBinding))
    {
        return makeError(ErrorCode::kUnsupported, "GpuDrivenFeature::draw: a program reads the instance history and the device has too few "
                                                  "storage buffer bindings (Capabilities::maxStorageBufferBindings)");
    }
    if (history)
    {
        if (auto r = ensureHistory(slots); !r)
        {
            return std::unexpected(r.error());
        }
    }
    historyThisFrame_ = history;

    // Sans culling (frustumCulling faux : tout est visible), pas d'occlusion non plus.
    cullWithHiz_ = occlusion_ && options.frustumCulling && hizValid_ && !hiz_.isNull();
    GpuCullParams params{};
    const auto planes = view.cull.frustum.planes();
    for (std::size_t i = 0; i < planes.size(); ++i)
    {
        params.planes[i] = planes[i];
    }
    params.occlusionViewProj = hizViewProj_;
    params.eye = glm::vec4(view.cull.eye, static_cast<float>(planes.size()));
    params.origin = glm::vec4(info->cameraOrigin, 0.0f);
    params.view = glm::vec4(view.cull.projectionScale, view.cull.viewportHeight, view.cull.minScreenRadius, view.cull.maxDistance);
    params.forward = glm::vec4(view.cull.forward, 0.0f);
    params.hiz = glm::vec4(static_cast<float>(hizSize_.width), static_cast<float>(hizSize_.height), static_cast<float>(hizLevels_), 0.0f);
    params.counts[0] = slots;
    params.counts[1] = meshCount_;
    params.counts[2] = materialCount_;
    params.counts[3] = (view.cull.orthographic ? 1u : 0u) | (options.frustumCulling ? 2u : 0u) | (options.lod ? 4u : 0u);
    // Historique : même numéro d'image et même origine précédente que les maillages (SceneRenderer::motionHistory) ; sans suivi,
    // l'origine courante (modèle courant relatif à la caméra : aucun mouvement).
    const bool tracked = info->history.frame != 0;
    params.previousOrigin = glm::vec4(tracked ? info->history.previousOrigin : info->cameraOrigin, 0.0f);
    params.motion[0] = static_cast<std::uint32_t>(info->history.frame);
    params.motion[1] = tracked ? 1u : 0u;
    params.motion[2] = historySlots_;
    if (auto r = params_.update(0, std::as_bytes(std::span(&params, 1))); !r)
    {
        return std::unexpected(r.error());
    }
    if (auto r = ensureCullGroup(); !r)
    {
        return std::unexpected(r.error());
    }
    frameViewProj_ = view.viewProjection;

    // Un dessin indirect par (matériau, pool) dont une commande au moins peut recevoir des instances.
    struct Draw
    {
        rhi::PipelineHandle pipeline;
        rhi::BindGroupHandle textures;
        rhi::BindGroupHandle history; // M10 bis L10 : groupe 2 si le programme lit l'historique
        std::vector<std::byte> pushConstants;
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        std::uint32_t firstCommand = 0;
        std::uint32_t count = 0;
    };
    std::vector<Draw> draws;
    const bool wireframe = options.wireframe || info->debugView == DebugView::kWireframe; // REN-35 : comme les maillages
    for (int pass = 0; pass < (wireframe ? 2 : 1); ++pass)
    {
        const bool lines = pass == 1;
        for (std::uint32_t material = 0; material < materialCount_; ++material)
        {
            const InstanceMaterial &mat = *meshes_.material(material);
            const ShaderProgram &program = *programs[material];
            for (const Pool &pool : pools_)
            {
                const std::uint32_t firstCommand = material * meshCount_ + meshSlots_[pool.meshes.front()].rank;
                const auto count = static_cast<std::uint32_t>(pool.meshes.size());
                std::uint64_t capacity = 0;
                for (std::uint32_t c = firstCommand; c < firstCommand + count; ++c)
                {
                    capacity += commandCapacity_[c];
                }
                if (capacity == 0)
                {
                    continue;
                }
                GraphicsState state = instancedGraphicsState(*pool.layout, mat.cull, *info, lines, program);
                state.debugName = program.name() + ".gpudriven" + (lines ? ".lines" : "");
                auto pipeline = pipelines_.graphics(program, state);
                if (!pipeline)
                {
                    return std::unexpected(pipeline.error());
                }
                draws.push_back({*pipeline, mat.textures, readsInstanceHistory(program) ? historyGroup_ : rhi::BindGroupHandle{},
                                 instancedPushConstants(pipelines_, *pipeline, mat, lines), pool.vertices.handle(), pool.indices.handle(),
                                 firstCommand, count});
            }
        }
    }
    stats.commands = commandCount_;
    stats.indirectCalls = static_cast<std::uint32_t>(draws.size());
    stats.pools = static_cast<std::uint32_t>(pools_.size());
    if (!draws.empty())
    {
        auto recorded = scene.drawCustom(
            [draws = std::move(draws), args = args_.handle(),
             instances = instances_.handle()](rhi::CommandEncoder &e, rhi::BindGroupHandle frameGroup) -> core::Result<>
            {
                for (const Draw &d : draws)
                {
                    e.setPipeline(d.pipeline);
                    e.setBindGroup(0, frameGroup);
                    if (!d.textures.isNull())
                    {
                        e.setBindGroup(1, d.textures);
                    }
                    if (!d.history.isNull())
                    {
                        e.setBindGroup(kInstanceHistoryGroup, d.history);
                    }
                    if (!d.pushConstants.empty())
                    {
                        e.setPushConstants(d.pushConstants);
                    }
                    e.setVertexBuffer(0, d.vertices);
                    e.setVertexBuffer(1, instances);
                    e.setIndexBuffer(d.indices, rhi::IndexType::kUint32);
                    e.drawIndexedIndirect(args, std::uint64_t{d.firstCommand} * kCommandStride, d.count, kCommandStride);
                }
                return {};
            });
        if (!recorded)
        {
            return std::unexpected(recorded.error());
        }
    }
    pending_ = true;
    lastDrawFrame_ = scene.frameSerial();
    slotCount_ = slots;
    return stats;
}

core::Result<> GpuDrivenFeature::declarePasses(RenderGraphBuilder &builder)
{
    if (!pending_)
    {
        return {};
    }
    pending_ = false;
    RenderGraph &graph = builder.graph();
    const RenderGraphBuilder::Resources &known = builder.resources();
    const bool buildHizThisFrame = occlusion_ && known.sceneDepth.valid();
    if (buildHizThisFrame && (hizSize_.width != known.renderSize.width || hizSize_.height != known.renderSize.height))
    {
        // Nouvelle taille : la Hi-Z est recréée (l'ancienne n'est plus liée par le culling de cette image).
        cullWithHiz_ = false;
        if (auto r = ensureHiz(known.renderSize); !r)
        {
            return r;
        }
    }
    const bool useHiz = cullWithHiz_ && !hizSampleGroup_.isNull();

    const RgBuffer args = graph.importBuffer("gpudriven.args", args_.handle(), {.size = args_.size(), .usage = args_.desc().usage});
    const RgBuffer instances =
        graph.importBuffer("gpudriven.instances", instances_.handle(), {.size = instances_.size(), .usage = instances_.desc().usage});
    const RgBuffer stats = graph.importBuffer("gpudriven.stats", stats_.handle(), {.size = stats_.size(), .usage = stats_.desc().usage});
    const bool history = historyThisFrame_;
    const RgBuffer historyBuffer =
        history ? graph.importBuffer("gpudriven.history", history_.handle(), {.size = history_.size(), .usage = history_.desc().usage})
                : RgBuffer{};
    auto cull = graph.addPass("gpudriven.cull", PassType::kGeneric,
                              [this, useHiz, history, slots = slotCount_, commands = commandCount_,
                               hizGroup = hizSampleGroup_](RenderPassContext &ctx) -> core::Result<>
                              {
                                  rhi::CommandEncoder &e = ctx.encoder();
                                  // Copies des pools gardées jusqu'à leur enregistrement (une image avortée avant cette passe les rejoue).
                                  for (const PendingCopy &copy : pendingCopies_)
                                  {
                                      if (copy.region.size > 0)
                                      {
                                          e.copyBuffer(copy.source, copy.destination, copy.region);
                                      }
                                  }
                                  pendingCopies_.clear();
                                  e.copyBuffer(zeros_.handle(), stats_.handle(),
                                               {.srcOffset = 0, .dstOffset = 0, .size = kStatsWords * sizeof(std::uint32_t)});
                                  if (commands > 0)
                                  {
                                      e.copyBuffer(template_.handle(), args_.handle(),
                                                   {.srcOffset = 0, .dstOffset = 0, .size = std::uint64_t{commands} * kCommandStride});
                                  }
                                  // Sans commande (aucun maillage ou matériau), le culling tourne quand même : il écrit les drapeaux de
                                  // visibilité lus par readVisibility ; emit vérifie la clé avant tout accès aux tables (instance comptée
                                  // invalide).
                                  if (slots == 0)
                                  {
                                      return {};
                                  }
                                  const ShaderProgram &program = history ? (useHiz ? *cullHizHistoryProgram_ : *cullHistoryProgram_)
                                                                         : (useHiz ? *cullHizProgram_ : *cullProgram_);
                                  auto pipeline = pipelines_.compute(program);
                                  if (!pipeline)
                                  {
                                      return std::unexpected(pipeline.error());
                                  }
                                  e.bindComputePipeline(*pipeline);
                                  e.setBindGroup(0, cullGroup_);
                                  if (useHiz)
                                  {
                                      e.setBindGroup(1, hizGroup);
                                  }
                                  e.dispatch(groupsFor(slots, kGpuCullWorkgroupSize), 1, 1);
                                  return {};
                              });
    cull.write(args).write(instances).write(stats);
    // Les dessins indirects de la passe de scène lisent les commandes et les instances : le culling s'exécute avant elle.
    builder.addSceneInput(args);
    builder.addSceneInput(instances);
    if (history)
    {
        cull.write(historyBuffer); // lu (image précédente) et écrit par le culling, lu par les vertex shaders de la scène
        builder.addSceneInput(historyBuffer);
    }

    if (buildHizThisFrame)
    {
        if (auto r = ensureHiz(known.renderSize); !r)
        {
            return r;
        }
        const RgTexture hiz = graph.importTexture("gpudriven.hiz", hiz_,
                                                  {.format = rhi::Format::kR32Float,
                                                   .size = hizSize_,
                                                   .mipLevels = hizLevels_,
                                                   .usage = rhi::TextureUsage::kStorage | rhi::TextureUsage::kSampled});
        const RgTexture depth = known.sceneDepth;
        // Lit la profondeur laissée par la passe de scène (déclarée avant les plugins) : la pyramide sert au culling de l'image
        // suivante (le culling de cette image, avant la scène, ne déclare pas la Hi-Z : il lit celle de l'image précédente).
        graph
            .addPass("gpudriven.hiz", PassType::kGeneric,
                     [this, depth](RenderPassContext &ctx) { return buildHiz(ctx, ctx.texture(depth)); })
            .read(depth)
            .write(hiz);
    }
    return {};
}

core::Result<GpuCullStats> GpuDrivenFeature::readStats() const
{
    GpuCullStats out;
    if (!stats_.valid())
    {
        return out;
    }
    auto bytes = stats_.read(0, kCounterCount * sizeof(std::uint32_t));
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::uint32_t c[kCounterCount]{};
    std::memcpy(c, bytes->data(), sizeof c);
    out.objects = c[0];
    out.frustumCulled = c[1];
    out.distanceCulled = c[2];
    out.smallCulled = c[3];
    out.frustumVisible = c[4];
    out.occlusionCulled = c[5];
    out.visible = c[6];
    out.lodCulled = c[7];
    out.crossFades = c[8];
    out.instances = c[9];
    out.invalid = c[10];
    out.overflow = c[11];
    auto counts = readCommandCounts();
    if (!counts)
    {
        return std::unexpected(counts.error());
    }
    out.drawsWithInstances = static_cast<std::uint32_t>(counts->size());
    return out;
}

core::Result<std::vector<std::uint32_t>> GpuDrivenFeature::readVisibility() const
{
    std::vector<std::uint32_t> flags(slotCount_);
    if (!stats_.valid() || slotCount_ == 0)
    {
        return flags;
    }
    auto bytes = stats_.read(kStatsWords * sizeof(std::uint32_t), std::uint64_t{slotCount_} * sizeof(std::uint32_t));
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::memcpy(flags.data(), bytes->data(), flags.size() * sizeof(std::uint32_t));
    return flags;
}

core::Result<std::vector<GpuCommandCount>> GpuDrivenFeature::readCommandCounts() const
{
    std::vector<GpuCommandCount> out;
    if (!args_.valid() || commandCount_ == 0)
    {
        return out;
    }
    auto bytes = args_.read(0, std::uint64_t{commandCount_} * kCommandStride);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::vector<rhi::DrawIndexedIndirectCommand> commands(commandCount_);
    std::memcpy(commands.data(), bytes->data(), commands.size() * kCommandStride);
    for (std::uint32_t c = 0; c < commandCount_; ++c)
    {
        if (commands[c].instanceCount > 0)
        {
            out.push_back({commandKeys_[c], commands[c].instanceCount});
        }
    }
    return out;
}

core::Result<std::vector<float>> GpuDrivenFeature::readHiz(std::uint32_t level) const
{
    if (hiz_.isNull() || level >= hizLevels_)
    {
        return std::vector<float>{};
    }
    auto bytes = device_.readTexture(hiz_, {.mipLevel = level});
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::vector<float> texels(bytes->size() / sizeof(float));
    std::memcpy(texels.data(), bytes->data(), texels.size() * sizeof(float));
    return texels;
}

core::Result<GpuDrivenFeature *> enableGpuDriven(SceneRenderer &renderer, rhi::Device &device, ShaderLibrary &library,
                                                 PipelineCache &pipelines, const std::filesystem::path &shaderDirectory,
                                                 const InstanceRenderer &meshes)
{
    auto feature = GpuDrivenFeature::create(device, library, pipelines, shaderDirectory, meshes);
    if (!feature)
    {
        return std::unexpected(feature.error());
    }
    auto added = renderer.addFeature(std::move(*feature));
    if (!added)
    {
        return std::unexpected(added.error());
    }
    renderer.setDepthAsTextureEnabled(true); // la Hi-Z échantillonne la profondeur de la scène
    return static_cast<GpuDrivenFeature *>(*added);
}

void disableGpuDriven(SceneRenderer &renderer) { renderer.removeFeature(GpuDrivenFeature::kName); }

} // namespace orosmo::renderer
