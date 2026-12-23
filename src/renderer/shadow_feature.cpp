#include "orosmo/renderer/shadow_feature.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/forward_plus.hpp"
#include "orosmo/renderer/frame_data.hpp"
#include "orosmo/renderer/half_lighting.hpp"
#include "orosmo/renderer/instance_renderer.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/object_set.hpp"

#include <orosmo/core/log.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <span>
#include <tuple>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{
constexpr rhi::Format kShadowFormat = rhi::Format::kD32Float;

bool sameShape(const Light &a, const Light &b) noexcept
{
    return a.type == b.type && a.position == b.position && a.direction == b.direction && a.outerCone == b.outerCone &&
           a.innerCone == b.innerCone;
}
bool sameColor(const Light &a, const Light &b) noexcept { return a.color == b.color && a.strength == b.strength; }

// G1317 : forme d'un caster : son tampon de sommets (un autre maillage au même endroit) et ses écritures.
void hashShape(ShadowHash &hash, const Mesh &mesh) noexcept
{
    hash.value(mesh.vertexBuffer());
    hash.value(mesh.vertexOffset()); // copies d'un personnage : même tampon, chacune sa place (G1461)
    hash.value(mesh.vertexRevision());
}

glm::vec4 tileRect(const AtlasTile &tile, std::uint32_t atlasSize) noexcept
{
    const float s = static_cast<float>(atlasSize);
    return {static_cast<float>(tile.x) / s, static_cast<float>(tile.y) / s, static_cast<float>(tile.x + tile.size) / s,
            static_cast<float>(tile.y + tile.size) / s};
}
} // namespace

GraphicsState shadowCasterState()
{
    GraphicsState state;
    state.vertexBuffers.clear();
    state.raster.cull = rhi::CullMode::kNone; // casters fines et faces des deux côtés
    state.depth = {true, true, rhi::CompareOp::kLess};
    state.depthFormat = kShadowFormat;
    state.colorTargets.clear();
    return state;
}

core::Result<std::unique_ptr<ShadowFeature>> ShadowFeature::create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                                   const std::filesystem::path &shaderDirectory,
                                                                   const ShadowSettings &settings)
{
    std::unique_ptr<ShadowFeature> f(new ShadowFeature(device, library, pipelines));
    f->shaderDirectory_ = shaderDirectory;
    const auto load = [&](std::shared_ptr<ShaderProgram> &out, const char *vert, const char *frag,
                          const std::vector<Define> &defines) -> core::Result<>
    {
        auto program = library.loadGraphics(shaderDirectory / vert, shaderDirectory / frag, defines);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        out = *program;
        return {};
    };
    for (auto r :
         {load(f->casterProgram_, "shadow_caster.vert", "shadow_caster.frag", {}),
          load(f->instancedCasterProgram_, "shadow_caster_instanced.vert", "shadow_caster.frag", {}),
          load(f->alphaCasterProgram_, "shadow_caster.vert", "shadow_caster.frag", {{"OROSMO_SHADOW_ALPHA", "1"}}),
          load(f->mergedCasterProgram_, "shadow_caster.vert", "shadow_caster.frag", {{"OROSMO_SHADOW_MERGED", "1"}}),
          load(f->clearProgram_, "shadow_tile.vert", "shadow_tile.frag", {}),
          load(f->copyProgram_, "shadow_tile.vert", "shadow_tile.frag", {{"OROSMO_SHADOW_COPY", "1"}}),
          load(f->receiverProgram_, "mesh.vert", "mesh.frag", {{"OROSMO_SHADOWS", "1"}}),
          load(f->instancedReceiverProgram_, "mesh_instanced.vert", "mesh.frag", {{"OROSMO_INSTANCED", "1"}, {"OROSMO_SHADOWS", "1"}})})
    {
        if (!r)
        {
            return std::unexpected(r.error());
        }
    }
    // Les deux programmes de base sont les variantes sans définition en plus.
    f->receiverVariants_.emplace(std::pair{std::vector<Define>{}, false}, f->receiverProgram_);
    f->receiverVariants_.emplace(std::pair{std::vector<Define>{}, true}, f->instancedReceiverProgram_);
    auto compare = device.createSampler({.minFilter = rhi::Filter::kLinear,
                                         .magFilter = rhi::Filter::kLinear,
                                         .mipFilter = std::nullopt,
                                         .addressU = rhi::AddressMode::kClampToEdge,
                                         .addressV = rhi::AddressMode::kClampToEdge,
                                         .addressW = rhi::AddressMode::kClampToEdge,
                                         .compare = rhi::CompareOp::kLessEqual,
                                         .debugName = "shadow.compare"});
    if (!compare)
    {
        return std::unexpected(compare.error());
    }
    f->compareSampler_ = *compare;
    auto point = device.createSampler({.minFilter = rhi::Filter::kNearest,
                                       .magFilter = rhi::Filter::kNearest,
                                       .mipFilter = std::nullopt,
                                       .addressU = rhi::AddressMode::kClampToEdge,
                                       .addressV = rhi::AddressMode::kClampToEdge,
                                       .addressW = rhi::AddressMode::kClampToEdge,
                                       .debugName = "shadow.point"});
    if (!point)
    {
        return std::unexpected(point.error());
    }
    f->pointSampler_ = *point;
    rhi::BufferDesc data;
    data.size = sizeof(ShadowReceiverData);
    data.usage = rhi::BufferUsage::kUniform | rhi::BufferUsage::kCopyDst;
    data.debugName = "shadow.data";
    auto buffer = GpuBuffer::create(device, data, std::as_bytes(std::span(&f->receiver_, 1)));
    if (!buffer)
    {
        return std::unexpected(buffer.error());
    }
    f->dataBuffer_ = std::move(*buffer);
    if (auto r = f->setSettings(settings); !r)
    {
        return std::unexpected(r.error());
    }
    return f;
}

ShadowFeature::~ShadowFeature()
{
    destroyAtlases();
    device_.destroy(contactSourceGroup_);
    device_.destroy(contactHistory_);
    device_.destroy(contactMask_);
    device_.destroy(contactTiles_);
    device_.destroy(contactReach_);
    device_.destroy(compareSampler_);
    device_.destroy(pointSampler_);
}

void ShadowFeature::destroyAtlases() noexcept
{
    device_.destroy(receiverGroup_);
    device_.destroy(copyGroup_);
    device_.destroy(atlas_);
    device_.destroy(cache_);
    receiverGroup_ = {};
    copyGroup_ = {};
    atlas_ = {};
    cache_ = {};
}

core::Result<> ShadowFeature::setSettings(const ShadowSettings &settings)
{
    ShadowSettings s = settings;
    s.atlasSize = nextPowerOfTwo(std::clamp(s.atlasSize, 64u, std::max(64u, device_.capabilities().maxTextureSize)));
    if (s.atlasSize > device_.capabilities().maxTextureSize && device_.capabilities().maxTextureSize > 0)
    {
        s.atlasSize = std::bit_floor(device_.capabilities().maxTextureSize);
    }
    s.minTileSize = std::min(nextPowerOfTwo(std::max(s.minTileSize, 16u)), s.atlasSize);
    s.cascadeCount = std::clamp(s.cascadeCount, 1u, kMaxShadowCascades);
    s.cascadeResolution = std::clamp(nextPowerOfTwo(s.cascadeResolution), s.minTileSize, s.atlasSize);
    s.spotResolution = std::clamp(nextPowerOfTwo(s.spotResolution), s.minTileSize, s.atlasSize);
    s.maxSpotShadows = std::min(s.maxSpotShadows, kMaxSpotShadows);
    s.pointResolution = std::clamp(nextPowerOfTwo(s.pointResolution), s.minTileSize, s.atlasSize);
    s.maxPointShadows = std::min(s.maxPointShadows, kMaxPointShadows);
    s.dedicatedResolution = std::clamp(nextPowerOfTwo(s.dedicatedResolution), s.minTileSize, s.atlasSize);
    s.pcfRadius = std::clamp(s.pcfRadius, 0, 3);
    s.softSamples = (std::clamp(s.softSamples, 4u, 64u) + 1u) / 2u * 2u; // lus deux par deux
    s.softSearchSamples = (std::clamp(s.softSearchSamples, 4u, 32u) + 1u) / 2u * 2u;
    s.softMaxRadius = std::isfinite(s.softMaxRadius) ? std::clamp(s.softMaxRadius, 1.0f, 32.0f) : 8.0f;
    for (std::uint32_t &interval : s.cascadeUpdateInterval)
    {
        interval = std::max(interval, 1u);
    }
    // M10 bis L11 : fondu entre cascades, cache des cascades, ombres de contact.
    s.cascadeBlend = std::isfinite(s.cascadeBlend) ? std::clamp(s.cascadeBlend, 0.0f, 0.5f) : 0.0f;
    s.cascadeCacheTexels = std::min(s.cascadeCacheTexels, 256u);
    s.contactLength = std::isfinite(s.contactLength) ? std::clamp(s.contactLength, 0.01f, 10.0f) : 0.25f;
    s.contactSteps = std::clamp(s.contactSteps, 2u, 64u);
    s.contactThickness = std::isfinite(s.contactThickness) ? std::clamp(s.contactThickness, 0.001f, 10.0f) : 0.15f;
    const bool recreate = atlas_.isNull() || s.atlasSize != settings_.atlasSize || s.minTileSize != settings_.minTileSize;
    if (recreate)
    {
        // Remplaçants construits d'abord ; en cas d'échec, réglages, atlas, cache et groupes actifs restent intacts.
        if (auto r = createAtlases(s); !r)
        {
            return r;
        }
    }
    // G1312 : la résolution de la lecture ne change ni les images d'ombre ni ce que voient les captures.
    ShadowSettings reading = s;
    reading.halfResolution = settings_.halfResolution;
    halfOverflow_ = false;
    contactOutside_ = false;
    if (!recreate && reading == settings_)
    {
        settings_ = s;
        return {};
    }
    // M10 L6b : révision avancée seulement si les réglages retenus (bornés) changent ; un échec plus haut n'a rien changé.
    if (recreate || s != settings_)
    {
        ++revision_;
    }
    settings_ = s;
    invalidate();
    return {};
}

core::Result<> ShadowFeature::createAtlases(const ShadowSettings &settings)
{
    rhi::TextureHandle atlas;
    rhi::TextureHandle cache;
    rhi::BindGroupHandle receiverGroup;
    rhi::BindGroupHandle copyGroup;
    const auto discard = [&]
    {
        device_.destroy(receiverGroup);
        device_.destroy(copyGroup);
        device_.destroy(atlas);
        device_.destroy(cache);
    };
    for (auto [texture, name] : {std::pair{&atlas, "shadow.atlas"}, std::pair{&cache, "shadow.cache"}})
    {
        rhi::TextureDesc desc;
        desc.format = kShadowFormat;
        desc.size = {settings.atlasSize, settings.atlasSize, 1};
        desc.usage = rhi::TextureUsage::kRenderTarget | rhi::TextureUsage::kSampled;
        desc.debugName = name;
        auto created = device_.createTexture(desc);
        if (!created)
        {
            discard();
            return std::unexpected(created.error());
        }
        *texture = *created;
    }
    rhi::BindGroupDesc receiver;
    appendReceiverBindings(receiver, atlas);
    receiver.debugName = "shadow.receiver";
    auto group = device_.createBindGroup(receiver);
    if (!group)
    {
        discard();
        return std::unexpected(group.error());
    }
    receiverGroup = *group;
    rhi::BindGroupDesc copy;
    copy.entries.push_back({.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = cache, .sampler = pointSampler_});
    copy.debugName = "shadow.copy";
    auto copyCreated = device_.createBindGroup(copy);
    if (!copyCreated)
    {
        discard();
        return std::unexpected(copyCreated.error());
    }
    copyGroup = *copyCreated;
    // Succès : les anciens sont détruits, les remplaçants publiés (le groupe récepteur change : à relire par les matériaux).
    destroyAtlases();
    atlas_ = atlas;
    cache_ = cache;
    receiverGroup_ = receiverGroup;
    copyGroup_ = copyGroup;
    allocator_.reset(settings.atlasSize, settings.minTileSize);
    views_.clear();
    atlasFresh_ = true;
    cacheFresh_ = true;
    return {};
}

void ShadowFeature::appendReceiverBindings(rhi::BindGroupDesc &desc) const { appendReceiverBindings(desc, atlas_); }

void ShadowFeature::appendReceiverBindings(rhi::BindGroupDesc &desc, rhi::TextureHandle atlas) const
{
    desc.entries.push_back(
        {.binding = kShadowAtlasBinding, .type = rhi::BindingType::kSampledTexture, .texture = atlas, .sampler = compareSampler_});
    desc.entries.push_back({.binding = kShadowDataBinding,
                            .type = rhi::BindingType::kUniformBuffer,
                            .buffer = dataBuffer_.handle(),
                            .size = sizeof(ShadowReceiverData)});
    // M10 L4b : même atlas, lu sans comparaison (échantillonneur au plus proche, celui de la recopie du cache).
    desc.entries.push_back(
        {.binding = kShadowDepthBinding, .type = rhi::BindingType::kSampledTexture, .texture = atlas, .sampler = pointSampler_});
}

core::Result<std::shared_ptr<ShaderProgram>> ShadowFeature::receiverProgramWith(const std::vector<Define> &extraDefines,
                                                                                bool instanced) const
{
    // API-26 : chaque appel créait un programme (étages compilés, surveillés, puis un pipeline à lui) : un gel et une fuite par forme.
    if (const auto found = receiverVariants_.find({extraDefines, instanced}); found != receiverVariants_.end())
    {
        return found->second;
    }
    std::vector<Define> defines = extraDefines;
    defines.emplace_back("OROSMO_SHADOWS", "1");
    if (instanced)
    {
        defines.emplace_back("OROSMO_INSTANCED", "1");
    }
    auto program = library_.loadGraphics(shaderDirectory_ / (instanced ? "mesh_instanced.vert" : "mesh.vert"),
                                         shaderDirectory_ / "mesh.frag", defines);
    if (program)
    {
        receiverVariants_.emplace(std::pair{extraDefines, instanced}, *program);
    }
    return program;
}

void ShadowFeature::setLightParams(std::size_t lightIndex, const LightShadowParams &params)
{
    if (paramsFor(lightIndex) != params) // M10 L6b : les mêmes réglages ne changent pas la révision
    {
        ++revision_;
    }
    params_[lightIndex] = params;
}

LightShadowParams ShadowFeature::paramsFor(std::size_t light) const
{
    const auto it = params_.find(light);
    return it != params_.end() ? it->second : LightShadowParams{};
}

ShadowStatus ShadowFeature::lightStatus(std::size_t lightIndex) const noexcept
{
    return lightIndex < statuses_.size() ? statuses_[lightIndex] : ShadowStatus::kNone;
}

void ShadowFeature::invalidate() noexcept
{
    for (auto &[key, state] : views_)
    {
        state.rendered = false;
        state.cacheValid = false;
    }
}

core::Result<ShadowFeature::CasterId> ShadowFeature::addMeshCaster(const Mesh &mesh, const Aabb &localBounds, CasterMobility mobility)
{
    if (!mesh.valid() || mesh.indexCount() == 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "ShadowFeature::addMeshCaster: empty mesh");
    }
    if (mesh.instanced())
    {
        return makeError(ErrorCode::kUnsupported,
                         "ShadowFeature::addMeshCaster: meshes with their own instance data are not supported (use an ObjectSet)");
    }
    Caster c;
    c.id = nextCaster_++;
    c.mesh = {&mesh, localBounds, mobility, {}};
    casters_.push_back(c);
    return c.id;
}

ShadowFeature::CasterId ShadowFeature::addObjectCasters(ObjectSet &objects, const InstanceRenderer &meshes, CasterMobility mobility)
{
    Caster c;
    c.id = nextCaster_++;
    c.object = true;
    c.objects = {&objects, &meshes, mobility, {}};
    casters_.push_back(c);
    return c.id;
}

ShadowFeature::Caster *ShadowFeature::findCaster(CasterId id) noexcept
{
    // Les réglages d'une image suivent l'ordre des casters : le même que la dernière fois, ou celui d'après.
    for (std::size_t k = lastCaster_; k < casters_.size() && k <= lastCaster_ + 1; ++k)
    {
        if (casters_[k].id == id)
        {
            lastCaster_ = k;
            return &casters_[k];
        }
    }
    const auto it = std::lower_bound(casters_.begin(), casters_.end(), id, [](const Caster &c, CasterId value) { return c.id < value; });
    if (it == casters_.end() || it->id != id)
    {
        return nullptr;
    }
    lastCaster_ = static_cast<std::size_t>(it - casters_.begin());
    return &*it;
}

core::Result<> ShadowFeature::setCasterTransparency(CasterId id, const TransparentShadow &shadow)
{
    if (Caster *found = findCaster(id))
    {
        Caster &c = *found;
        if (c.object || c.sourced)
        {
            return makeError(ErrorCode::kUnsupported,
                             "ShadowFeature::setCasterTransparency: ObjectSet and source casters only cast full shadows");
        }
        if (!std::isfinite(shadow.alpha) || !std::isfinite(shadow.cutoff))
        {
            return makeError(ErrorCode::kInvalidArgument, "ShadowFeature::setCasterTransparency: alpha and cutoff must be finite");
        }
        c.mesh.transparency = shadow;
        return {};
    }
    return makeError(ErrorCode::kNotFound, "ShadowFeature::setCasterTransparency: unknown caster");
}

core::Result<> ShadowFeature::setCasterPlacement(CasterId id, const glm::mat4 &model)
{
    if (Caster *c = findCaster(id); c != nullptr && !c->object && !c->sourced)
    {
        c->mesh.placement = model;
        return {};
    }
    return makeError(ErrorCode::kNotFound, "ShadowFeature::setCasterPlacement: unknown mesh caster");
}

core::Result<> ShadowFeature::setCasterDedicated(CasterId id, std::uint64_t group, const glm::vec3 &center, float radius)
{
    if (Caster *found = findCaster(id))
    {
        Caster &c = *found;
        if (c.object || c.sourced)
        {
            return makeError(ErrorCode::kUnsupported,
                             "ShadowFeature::setCasterDedicated: the objects of an ObjectSet (setObjectDedicated) and the "
                             "items of a source (setSourceItems) are set one by one");
        }
        if (group != 0 && (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) || !std::isfinite(radius) ||
                           !(radius > 0.0f)))
        {
            return makeError(ErrorCode::kInvalidArgument, "ShadowFeature::setCasterDedicated: the sphere must be finite and not empty");
        }
        c.mesh.group = group;
        c.mesh.center = center;
        c.mesh.radius = radius;
        return {};
    }
    return makeError(ErrorCode::kNotFound, "ShadowFeature::setCasterDedicated: unknown caster");
}

core::Result<> ShadowFeature::setObjectDedicated(CasterId id, ObjectId object, std::uint64_t group, const glm::vec3 &center, float radius)
{
    if (Caster *found = findCaster(id))
    {
        Caster &c = *found;
        if (!c.object)
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "ShadowFeature::setObjectDedicated: not the casters of an ObjectSet (use setCasterDedicated)");
        }
        if (c.objects.objects == nullptr || !c.objects.objects->contains(object))
        {
            return makeError(ErrorCode::kNotFound, "ShadowFeature::setObjectDedicated: unknown object");
        }
        if (group != 0 && (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) || !std::isfinite(radius) ||
                           !(radius > 0.0f)))
        {
            return makeError(ErrorCode::kInvalidArgument, "ShadowFeature::setObjectDedicated: the sphere must be finite and not empty");
        }
        std::vector<DedicatedObject> &list = c.objects.dedicated;
        const auto it = std::find_if(list.begin(), list.end(), [&](const DedicatedObject &d) { return d.object == object; });
        if (group == 0)
        {
            if (it != list.end())
            {
                list.erase(it);
            }
        }
        else if (it == list.end())
        {
            list.push_back({object, group, center, radius});
        }
        else
        {
            *it = {object, group, center, radius};
        }
        return {};
    }
    return makeError(ErrorCode::kNotFound, "ShadowFeature::setObjectDedicated: unknown caster");
}

core::Result<> ShadowFeature::setCasterRevision(CasterId id, std::uint64_t revision)
{
    if (Caster *c = findCaster(id); c != nullptr && !c->object && !c->sourced)
    {
        c->mesh.revision = revision;
        return {};
    }
    return makeError(ErrorCode::kNotFound, "ShadowFeature::setCasterRevision: unknown mesh caster");
}

ShadowFeature::CasterId ShadowFeature::addSourceCaster(ShadowCasterSource &source, CasterMobility mobility)
{
    Caster c;
    c.id = nextCaster_++;
    c.sourced = true;
    c.source.source = &source;
    c.source.mobility = mobility;
    casters_.push_back(std::move(c));
    return casters_.back().id;
}

core::Result<> ShadowFeature::setSourceItems(CasterId id, std::span<const ShadowSourceItem> items)
{
    if (Caster *found = findCaster(id); found != nullptr && found->sourced)
    {
        Caster &c = *found;
        for (const ShadowSourceItem &item : items)
        {
            if (item.group != 0 && (!std::isfinite(item.center.x) || !std::isfinite(item.center.y) || !std::isfinite(item.center.z) ||
                                    !std::isfinite(item.radius) || !(item.radius > 0.0f)))
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "ShadowFeature::setSourceItems: a dedicated item's sphere must be finite and not empty");
            }
        }
        c.source.items.assign(items.begin(), items.end());
        return {};
    }
    return makeError(ErrorCode::kNotFound, "ShadowFeature::setSourceItems: unknown source caster");
}

void ShadowFeature::removeCaster(CasterId id)
{
    if (Caster *c = findCaster(id))
    {
        casters_.erase(casters_.begin() + (c - casters_.data())); // l'ordre des identifiants est gardé
    }
}

core::Result<> ShadowFeature::prepareCasterPipelines(const Mesh &mesh)
{
    if (!mesh.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "ShadowFeature::prepareCasterPipelines: empty mesh");
    }
    for (const CasterKind kind : {CasterKind::kMerged, CasterKind::kInstanced, CasterKind::kSingle}) // seul : objet d'un ObjectSet
    {
        if (auto pipeline = casterPipeline(mesh, kind); !pipeline)
        {
            return std::unexpected(pipeline.error());
        }
    }
    return {};
}

// ── Préparation de l'image (CPU) ───────────────────────────────────────────────────────────────────────────────────

ShadowViewFit ShadowFeature::fitFor(const Request &request, std::uint32_t resolution) const
{
    if (request.key.group != 0)
    {
        // M10 L8 (G620) : sous un projecteur ou une ponctuelle, perspective depuis la lumière cadrée sur la sphère.
        return request.spot ? fitSphereFromPoint(request.light.position, request.center, request.radius, request.lightParams.spotNear,
                                                 request.lightParams.spotRange, resolution)
                            : fitSphere(request.center, request.radius, request.light.direction, resolution);
    }
    if (request.cube)
    {
        return fitPointFace(request.light.position, request.key.cascade, request.lightParams.spotNear, request.lightParams.spotRange,
                            resolution, pointGuardTexels());
    }
    if (request.spot)
    {
        return fitSpot(request.light.position, request.light.direction, request.halfAngle, request.lightParams.spotNear,
                       request.lightParams.spotRange, resolution);
    }
    return fitCascade(request.camera, request.sliceNear, request.sliceFar, request.light.direction, resolution, settings_.depthExtension);
}

void ShadowFeature::invalidatePending() noexcept
{
    for (const ViewKey &key : pending_)
    {
        const auto it = views_.find(key);
        if (it != views_.end())
        {
            it->second.rendered = false;
            it->second.cacheValid = false;
        }
    }
    pending_.clear();
}

void ShadowFeature::collectRequests(const FrameData &frame, std::vector<Request> &requests)
{
    const glm::dvec3 world = glm::dvec3(frame.cameraWorldHigh) + glm::dvec3(frame.cameraWorldLow);
    const glm::vec3 origin = glm::vec3(world - glm::dvec3(frame.cameraRelativeOrigin));
    const CameraShape camera = cameraShapeFrom(frame.view, frame.proj, origin);
    const std::vector<Light> &lights = lights_->lights();
    bool directional = false;
    bool split = false;
    std::optional<Request> sun; // la directionnelle ombrée : les ombres dédiées sont les siennes
    std::vector<Request> spots;
    std::vector<Request> cubes;  // REN-09 : une demande (face 0) par lumière, ses faces sont ajoutées après le tri
    std::vector<Request> locals; // M10 L8 : projecteurs et ombres omnidirectionnelles servis (leurs ombres dédiées)
    const auto localResolution = [this](const LightShadowParams &p, std::uint32_t fallback, float distance)
    {
        std::uint32_t resolution =
            p.maxResolution > 0 ? std::clamp(nextPowerOfTwo(p.maxResolution), settings_.minTileSize, settings_.atlasSize) : fallback;
        // Importance à l'écran : la résolution est divisée par deux à chaque doublement de la distance au-delà de la portée.
        for (float d = std::max(p.spotRange, 1.0f); distance > d && resolution > settings_.minTileSize; d *= 2.0f)
        {
            resolution /= 2;
        }
        return resolution;
    };
    const auto movingSize = [this](const LightShadowParams &p, std::uint32_t fallback)
    {
        return p.movingResolution > 0 ? std::clamp(nextPowerOfTwo(p.movingResolution), settings_.minTileSize, settings_.atlasSize)
                                      : fallback;
    };
    for (std::size_t i = 0; i < lights.size(); ++i)
    {
        const Light &light = lights[i];
        const ShadowBehavior behavior = resolveShadowBehavior(light.mobility, light.shadowMode, lights_->bakedLighting());
        statuses_[i] = behavior.status;
        if (behavior.status == ShadowStatus::kBakedFallback && lights_->bakedLighting() == BakedLightingState::kNone &&
            !bakedFallbackWarned_)
        {
            // M10 L7 : une seule fois par plugin (le statut reste lisible à chaque image : `status`).
            bakedFallbackWarned_ = true;
            LOG_WARNING("ShadowFeature: light ", i,
                        " is Baked but no baked lighting is loaded; it is lit and shadowed in real time "
                        "(bake the scene, then load its baked lighting)");
        }
        if (!behavior.realtime)
        {
            continue;
        }
        const LightShadowParams params = paramsFor(i);
        if (light.type == LightType::kDirectional)
        {
            if (directional)
            {
                statuses_[i] = ShadowStatus::kUnsupportedType; // une seule directionnelle ombrée (la première)
                continue;
            }
            directional = true;
            const std::uint32_t resolution =
                params.maxResolution > 0 ? std::clamp(nextPowerOfTwo(params.maxResolution), settings_.minTileSize, settings_.atlasSize)
                                         : settings_.cascadeResolution;
            const float farDistance = std::max(settings_.maxDistance, camera.nearPlane * 2.0f);
            const std::vector<float> splits = cascadeSplits(camera.nearPlane, farDistance, settings_.cascadeCount, settings_.splitLambda);
            float previous = camera.nearPlane;
            for (std::uint32_t c = 0; c < splits.size(); ++c)
            {
                Request r;
                r.key = {i, c};
                r.size = resolution;
                r.priority = params.priority;
                r.distance = static_cast<float>(c);
                r.camera = camera;
                r.light = light;
                r.sliceNear = previous;
                r.sliceFar = splits[c];
                r.fit = fitFor(r, resolution);
                r.behavior = behavior;
                r.interval = settings_.cascadeUpdateInterval[c];
                sun = r;
                r.split = params.splitMoving;
                if (params.splitMoving)
                {
                    split = true;
                    r.behavior.cacheStatic = true; // la géométrie fixe est toujours gardée
                    requests.push_back(r);
                    r.key.layer = 1;
                    r.size = movingSize(params, settings_.cascadeResolution);
                    r.fit = fitFor(r, r.size);
                    r.behavior.cacheStatic = false;
                }
                requests.push_back(r);
                previous = splits[c];
            }
        }
        else if (light.type == LightType::kSpot || light.type == LightType::kPoint ||
                 isAreaLight(light.type)) // REN-42 : surface = projecteur au centre (approché)
        {
            const float distance = glm::length(light.position - camera.position);
            if (distance >= params.fadeEnd)
            {
                statuses_[i] = ShadowStatus::kFaded;
                continue;
            }
            // `outerCone` : cosinus du demi-angle extérieur (convention de spotLight) ; -1 : 180° ; autres valeurs hors de (-1, 1) : 45°.
            const float halfAngle = light.type == LightType::kPoint                     ? glm::pi<float>()
                                    : isAreaLight(light.type)                           ? kAreaShadowHalfAngle
                                    : light.outerCone == -1.0f                          ? glm::pi<float>()
                                    : light.outerCone > -1.0f && light.outerCone < 1.0f ? std::acos(light.outerCone)
                                                                                        : glm::radians(45.0f);
            Request r;
            r.key = {i, 0};
            r.priority = params.priority;
            r.spot = true;
            r.distance = distance;
            r.light = light;
            r.halfAngle = halfAngle;
            r.lightParams = params;
            r.behavior = behavior;
            // REN-09 : une ponctuelle, ou un cône trop large pour une seule perspective (au-delà de 85 degrés, jamais tronqué), est
            // ombrée par les faces d'un cube.
            r.cube = light.type == LightType::kPoint || !(halfAngle <= kMaxSpotShadowHalfAngle);
            r.size = localResolution(params, r.cube ? settings_.pointResolution : settings_.spotResolution, distance);
            r.fit = fitFor(r, r.size);
            (r.cube ? cubes : spots).push_back(r);
        }
        else
        {
            statuses_[i] = ShadowStatus::kUnsupportedType; // ambiante
        }
    }
    // Projecteurs : les plus prioritaires puis les plus proches, au plus maxSpotShadows.
    std::stable_sort(spots.begin(), spots.end(), [](const Request &a, const Request &b)
                     { return a.priority != b.priority ? a.priority > b.priority : a.distance < b.distance; });
    for (std::size_t s = 0; s < spots.size(); ++s)
    {
        if (s < settings_.maxSpotShadows)
        {
            locals.push_back(spots[s]);
            Request r = spots[s];
            r.split = r.lightParams.splitMoving;
            if (r.split)
            {
                split = true;
                r.behavior.cacheStatic = true;
                requests.push_back(r);
                r.key.layer = 1;
                r.size = movingSize(r.lightParams, r.size);
                r.fit = fitFor(r, r.size);
                r.behavior.cacheStatic = false;
            }
            requests.push_back(r);
        }
        else
        {
            statuses_[spots[s].key.light] = ShadowStatus::kAtlasFull;
        }
    }
    // REN-09 : de même pour les ombres omnidirectionnelles, au plus maxPointShadows ; une demande par face utile (une seule image :
    // les deux résolutions ne s'appliquent pas, G922).
    std::stable_sort(cubes.begin(), cubes.end(), [](const Request &a, const Request &b)
                     { return a.priority != b.priority ? a.priority > b.priority : a.distance < b.distance; });
    for (std::size_t c = 0; c < cubes.size(); ++c)
    {
        if (c >= settings_.maxPointShadows)
        {
            statuses_[cubes[c].key.light] = ShadowStatus::kAtlasFull;
            continue;
        }
        const Request &base = cubes[c];
        locals.push_back(base);
        const std::uint32_t faces =
            base.light.type == LightType::kPoint ? kAllPointShadowFaces : pointShadowFacesForCone(base.light.direction, base.halfAngle);
        for (std::uint32_t face = 0; face < kPointShadowFaces; ++face)
        {
            if ((faces & (1u << face)) == 0)
            {
                continue;
            }
            Request r = base;
            r.key.cascade = face;
            r.key.layer = kCubeLayer; // jamais la clé d'un projecteur : passer d'un cône à l'autre rend les tuiles de l'ancien
            r.fit = fitFor(r, r.size);
            requests.push_back(r);
            ++stats_.pointFaces;
        }
    }
    // Ordre de service (atlas, budget) : priorité de la lumière, directionnelle avant projecteurs, cascades proches d'abord.
    std::stable_sort(requests.begin(), requests.end(),
                     [](const Request &a, const Request &b)
                     {
                         if (a.priority != b.priority)
                         {
                             return a.priority > b.priority;
                         }
                         if (a.spot != b.spot)
                         {
                             return !a.spot;
                         }
                         return a.distance < b.distance;
                     });
    for (Request &r : requests)
    {
        r.asked = r.size; // G623 : comparée à la tuile allouée (réduite ici ou faute de place)
    }
    // Deux résolutions ou faces de cubes (REN-09 : six tuiles par lumière) : les tailles sont réduites d'avance pour que tout tienne.
    if (split || stats_.pointFaces > 0)
    {
        fitRequestsInAtlas(requests);
    }
    collectDedicated(camera.position, sun, locals, requests); // après tout le reste : elles ne prennent la place de personne
}

void ShadowFeature::fitRequestsInAtlas(std::vector<Request> &requests) const
{
    const std::uint64_t room = std::uint64_t{settings_.atlasSize} * settings_.atlasSize;
    std::uint64_t area = 0;
    for (const Request &r : requests)
    {
        area += std::uint64_t{r.size} * r.size;
    }
    while (area > room)
    {
        Request *largest = nullptr;
        for (Request &r : requests) // à taille égale, la dernière servie (la plus loin)
        {
            if (r.size > settings_.minTileSize && (largest == nullptr || r.size >= largest->size))
            {
                largest = &r;
            }
        }
        if (largest == nullptr)
        {
            break;
        }
        area -= std::uint64_t{largest->size} * largest->size * 3 / 4;
        largest->size /= 2;
        largest->fit = fitFor(*largest, largest->size);
    }
    // Les grandes tuiles d'abord : l'atlas (buddy) les place toutes.
    std::stable_sort(requests.begin(), requests.end(), [](const Request &a, const Request &b)
                     { return a.priority != b.priority ? a.priority > b.priority : a.size > b.size; });
}

namespace
{
// G1453 : distance (m) au-delà de laquelle une lumière locale n'éclaire plus rien, donc où un objet ne peut plus priver de lumière que des
// points déjà sans elle ; infinie pour une directionnelle.
float shadowReach(const Light &light) noexcept
{
    if (light.type == LightType::kDirectional)
    {
        return std::numeric_limits<float>::infinity();
    }
    const float extent = isAreaLight(light.type) ? std::hypot(light.halfWidth, light.halfHeight) : 0.0f;
    return 1.001f * (lightRange(light) + extent);
}

// Clip d'une vue perspective pour choisir ses casters : plan lointain ramené à `reach` (l'image d'ombre garde le sien).
glm::mat4 casterClip(const ShadowViewFit &fit, float reach) noexcept
{
    if (!(reach < fit.farPlane))
    {
        return fit.viewProjection;
    }
    const float farPlane = std::max(reach, 1.01f * fit.nearPlane);
    glm::mat4 projection = fit.projection;
    projection[2][2] = farPlane / (fit.nearPlane - farPlane);
    projection[3][2] = -(farPlane * fit.nearPlane) / (farPlane - fit.nearPlane);
    return projection * fit.view;
}
} // namespace

void ShadowFeature::collectDedicated(const glm::vec3 &eye, const std::optional<Request> &sun, const std::vector<Request> &locals,
                                     std::vector<Request> &requests) const
{
    std::map<std::uint64_t, std::pair<glm::vec3, float>> groups;
    const auto addSphere = [&](std::uint64_t group, const glm::vec3 &center, float radius)
    {
        const auto [it, first] = groups.try_emplace(group, center, radius);
        if (!first)
        {
            it->second.second = std::max(it->second.second, glm::length(center - it->second.first) + radius);
        }
    };
    for (const Caster &c : casters_)
    {
        if (c.sourced)
        {
            for (const ShadowSourceItem &item : c.source.items) // M10 L8c : éléments d'une source (membres d'une foule)
            {
                if (item.group != 0)
                {
                    addSphere(item.group, item.center, item.radius);
                }
            }
            continue;
        }
        if (c.object)
        {
            for (const DedicatedObject &d : c.objects.dedicated) // M10 L8 : objets d'un ObjectSet
            {
                if (c.objects.objects != nullptr && c.objects.objects->contains(d.object))
                {
                    addSphere(d.group, d.center, d.radius);
                }
            }
            continue;
        }
        if (c.mesh.group == 0 || c.mesh.transparency.mode == TransparentShadowMode::kNone)
        {
            continue;
        }
        addSphere(c.mesh.group, c.mesh.center, c.mesh.radius);
    }
    std::vector<Request> dedicated;
    const auto add = [&](const Request &light, std::uint64_t group, const std::pair<glm::vec3, float> &sphere, bool local)
    {
        Request r = light;
        r.key = {light.key.light, 0, 0, group};
        r.size = settings_.dedicatedResolution;
        r.asked = r.size;
        r.spot = local;
        r.cube = false;
        r.center = sphere.first;
        r.radius = sphere.second;
        r.distance = glm::length(sphere.first - eye);
        r.interval = 1;
        r.split = false;
        r.behavior.cacheStatic = false; // gardée par ses empreintes (G622), pas par le cache des vues ordinaires
        r.fit = fitFor(r, r.size);
        if (r.fit.valid)
        {
            dedicated.push_back(r);
        }
    };
    for (const auto &[group, sphere] : groups)
    {
        if (sun)
        {
            add(*sun, group, sphere, false);
        }
        // M10 L8 (G620) : chaque projecteur ou ponctuelle ombré qui atteint l'objet (portée ; cône d'un projecteur).
        for (const Request &light : locals)
        {
            const glm::vec3 toObject = sphere.first - light.light.position;
            const float distance = glm::length(toObject);
            if (!(distance - sphere.second < std::min(light.lightParams.spotRange, shadowReach(light.light))))
            {
                continue;
            }
            if (light.halfAngle < glm::pi<float>() && distance > sphere.second && glm::length(light.light.direction) > 0.0f)
            {
                const float axis = glm::dot(toObject / distance, glm::normalize(light.light.direction));
                if (std::acos(std::clamp(axis, -1.0f, 1.0f)) - std::asin(sphere.second / distance) > light.halfAngle)
                {
                    continue; // hors du cône
                }
            }
            add(light, group, sphere, true);
        }
    }
    // De la plus proche de la caméra à la plus lointaine ; à distance égale (même objet), la directionnelle d'abord.
    std::stable_sort(dedicated.begin(), dedicated.end(), [](const Request &a, const Request &b) { return a.distance < b.distance; });
    requests.insert(requests.end(), dedicated.begin(), dedicated.end());
}

void ShadowFeature::allocateTiles(std::vector<Request> &requests)
{
    for (auto &[key, state] : views_)
    {
        state.requested = false;
    }
    for (const Request &r : requests)
    {
        ViewState &state = views_[r.key];
        state.requested = true;
        // Taille demandée changée : la tuile est rendue (une tuile réduite faute de place reste tant que la demande ne change pas).
        if (state.tile && state.requestedSize != r.size)
        {
            allocator_.release(*state.tile);
            state.tile.reset();
        }
        state.requestedSize = r.size;
    }
    for (auto it = views_.begin(); it != views_.end();)
    {
        if (!it->second.requested)
        {
            if (it->second.tile)
            {
                allocator_.release(*it->second.tile);
            }
            it = views_.erase(it);
        }
        else
        {
            ++it;
        }
    }
    // États des vues, une recherche par demande (jamais dans la boucle d'éviction : des milliers d'ombres dédiées possibles).
    std::vector<ViewState *> states(requests.size());
    for (std::size_t i = 0; i < requests.size(); ++i)
    {
        states[i] = &views_[requests[i].key];
    }
    // Ombres dédiées (toutes à la fin, même taille) : dès que l'une n'a ni place libre ni plus lointaine à qui prendre, aucune
    // suivante n'en trouvera (plus rien n'est rendu à l'atlas) : elles gardent l'ombre ordinaire sans autre recherche. Le travail
    // reste linéaire en nombre de demandes quand l'atlas est plein.
    bool dedicatedFull = false;
    for (std::size_t i = 0; i < requests.size(); ++i)
    {
        ViewState &state = *states[i];
        if (state.tile || (dedicatedFull && requests[i].key.group != 0))
        {
            continue;
        }
        std::uint32_t size = requests[i].size;
        while (true)
        {
            if (auto tile = allocator_.allocate(size))
            {
                state.tile = *tile;
                state.rendered = false;
                state.cacheValid = false;
                break;
            }
            // Place prise à une vue moins prioritaire (la dernière servie), qui retentera à son tour. Une ombre dédiée n'est jamais
            // réduite et ne prend qu'à une ombre dédiée plus lointaine (toutes à la fin, de la plus proche à la plus lointaine).
            bool evicted = false;
            for (std::size_t j = requests.size(); j-- > i + 1;)
            {
                ViewState &other = *states[j];
                if (other.tile && (requests[i].key.group == 0 || (requests[j].key.group != 0 && other.tile->size >= size)))
                {
                    allocator_.release(*other.tile);
                    other.tile.reset();
                    other.rendered = false;
                    other.cacheValid = false;
                    evicted = true;
                    break;
                }
            }
            if (evicted)
            {
                continue;
            }
            if (requests[i].key.group != 0)
            {
                dedicatedFull = true;
                break; // aucune plus lointaine à qui prendre : l'objet garde l'ombre ordinaire
            }
            if (size > settings_.minTileSize)
            {
                size /= 2;
                continue;
            }
            ++stats_.dropped;
            break;
        }
    }
    // Une lumière dont AUCUNE vue n'a de tuile n'a pas d'ombre (kAtlasFull) ; une cascade manquante seule est comptée (dropped).
    served_.clear();
    const std::uint64_t capacity = std::min<std::uint64_t>(
        kMaxDedicatedShadows,
        device_.capabilities().maxUniformBufferSize > offsetof(ShadowReceiverData, views[kShadowReceiverOrdinaryViews])
            ? (device_.capabilities().maxUniformBufferSize - offsetof(ShadowReceiverData, views[kShadowReceiverOrdinaryViews])) /
                  sizeof(ShadowReceiverView)
            : 0);
    for (const Request &r : requests)
    {
        if (r.key.group == 0)
        {
            continue;
        }
        if (views_[r.key].tile && served_.size() < capacity)
        {
            served_.emplace_back(r.key.light, r.key.group);
        }
        else
        {
            ++stats_.dedicatedDropped;
        }
    }
    std::sort(served_.begin(), served_.end());
    stats_.dedicatedViews = static_cast<std::uint32_t>(served_.size());
    if (stats_.dedicatedDropped > 0 && !dedicatedWarned_)
    {
        dedicatedWarned_ = true;
        LOG_WARNING("ShadowFeature: no room in the shadow atlas for every dedicated shadow; the others keep the ordinary one");
    }
    warnShrunk(requests);
    for (const Request &r : requests)
    {
        if (r.key.group != 0)
        {
            continue;
        }
        bool any = false;
        for (const Request &other : requests)
        {
            if (other.key.group == 0 && other.key.light == r.key.light && views_[other.key].tile)
            {
                any = true;
            }
        }
        if (!any)
        {
            statuses_[r.key.light] = ShadowStatus::kAtlasFull;
        }
    }
}

bool ShadowFeature::servedFor(std::size_t light, std::uint64_t group) const noexcept
{
    return group != 0 && std::binary_search(served_.begin(), served_.end(), std::pair{light, group});
}

void ShadowFeature::warnShrunk(const std::vector<Request> &requests)
{
    // G623 : une vue plus petite que demandée (réduite par fitRequestsInAtlas, ou faute de place) ; signalée une fois par changement.
    // Signature indépendante de l'ordre des demandes (il suit la distance des lumières à la caméra) : (vue, taille demandée, taille
    // allouée) triés.
    std::vector<std::tuple<std::size_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>> shrunk;
    std::string detail;
    for (const Request &r : requests)
    {
        const auto it = views_.find(r.key);
        if (r.key.group != 0 || it == views_.end() || !it->second.tile || it->second.tile->size >= r.asked)
        {
            continue;
        }
        if (stats_.shrunkViews++ < 6)
        {
            const char *kind = r.cube ? " face " : r.spot ? " spot" : " cascade ";
            detail += std::string(detail.empty() ? "" : ", ") + "light " + std::to_string(r.key.light) + kind +
                      (r.spot && !r.cube ? std::string() : std::to_string(r.key.cascade)) + (r.key.layer == 1 ? " (moving)" : "") + " " +
                      std::to_string(r.asked) + " -> " + std::to_string(it->second.tile->size);
        }
        shrunk.emplace_back(r.key.light, r.key.cascade, r.key.layer, r.asked, it->second.tile->size);
    }
    std::sort(shrunk.begin(), shrunk.end());
    ShadowHash signature;
    for (const auto &[light, cascade, layer, asked, size] : shrunk)
    {
        signature.value(static_cast<std::uint64_t>(light));
        signature.value(cascade);
        signature.value(layer);
        signature.value(asked);
        signature.value(size);
    }
    const std::uint64_t now = stats_.shrunkViews > 0 ? signature.digest() : 0;
    if (now != shrinkSignature_ && stats_.shrunkViews > 0)
    {
        LOG_WARNING("ShadowFeature: the shadow atlas (", settings_.atlasSize, " pixels a side) is too small for the shadow sizes asked; ",
                    stats_.shrunkViews, " view(s) reduced to fit: ", detail, stats_.shrunkViews > 6 ? ", ..." : "",
                    " (ask smaller sizes or a larger ShadowSettings::atlasSize)");
    }
    shrinkSignature_ = now;
}

void ShadowFeature::ViewDraws::clear() noexcept
{
    meshes.clear();
    runs.clear();
    others.clear();
}

void ShadowFeature::ViewDraws::append(const ViewDraws &draws)
{
    meshes.insert(meshes.end(), draws.meshes.begin(), draws.meshes.end());
    others.insert(others.end(), draws.others.begin(), draws.others.end());
}

void ShadowFeature::ViewDraws::retarget(const glm::mat4 &clip)
{
    viewProjection = clip;
    for (CasterDraw &d : others)
    {
        d.matrix = d.mesh != nullptr && !d.instanced ? clip * d.model : clip;
    }
}

// Maillages de l'image : matrice, boîte, empreinte et état calculés une fois, quel que soit le nombre de vues.
void ShadowFeature::collectFrameMeshes()
{
    unsortedMeshes_.clear();
    frameStates_.clear();
    for (const Caster &caster : casters_)
    {
        const MeshCaster &c = caster.mesh;
        // REN-39 : kNone ne projette aucune ombre (ni dessin, ni empreinte).
        if (caster.sourced || caster.object || c.mesh == nullptr || !c.mesh->valid() || c.transparency.mode == TransparentShadowMode::kNone)
        {
            continue;
        }
        const Mesh &mesh = *c.mesh;
        FrameMesh &m = unsortedMeshes_.emplace_back();
        m.mesh = &mesh;
        m.mobility = c.mobility;
        m.group = c.group;
        m.transparency = c.transparency;
        m.model = c.placement ? *c.placement : mesh.modelMatrix();
        const Aabb &box = c.localBounds.valid() ? c.localBounds : mesh.vertexBounds();
        m.bounds = box.valid() ? box.around(m.model) : Aabb::empty();
        ShadowHash hash;
        hash.value(caster.id);
        hash.value(m.model);
        hash.value(c.revision); // G622 : sommets déformés sans changement de matrice
        hashShape(hash, mesh);
        const bool alphaTest =
            c.transparency.mode == TransparentShadowMode::kMasked || c.transparency.mode == TransparentShadowMode::kDithered;
        if (alphaTest)
        {
            // REN-39 : l'opacité animée d'un caster fait changer l'empreinte, donc invalide le cache (fixe) ou la recopie (mobile).
            hash.value(static_cast<std::uint32_t>(c.transparency.mode));
            hash.value(c.transparency.alpha);
            hash.value(c.transparency.cutoff);
        }
        m.digest = hash.digest();
        m.state = frameStates_.add({mesh.vertexBuffer(), mesh.indexBuffer(), mesh.layouts().get(), alphaTest});
    }
    frameStates_.arrange(unsortedMeshes_, frameMeshes_);
    framePipelines_.assign(frameStates_.size(), {});
    frameCulls_.resize(frameMeshes_.size());
    dedicatedMeshes_.clear();
    nearLight_.reset();
    for (std::uint32_t i = 0; i < frameMeshes_.size(); ++i)
    {
        const FrameMesh &m = frameMeshes_[i];
        frameCulls_[i] = {m.bounds, m.bounds.valid(), m.mobility == CasterMobility::kMovable, m.group != 0};
        if (m.group != 0)
        {
            dedicatedMeshes_.push_back(i);
        }
    }
}

const std::vector<std::uint32_t> &ShadowFeature::meshesNear(std::size_t light, float reach)
{
    if (nearLight_ == light)
    {
        return nearMeshes_; // les autres faces du cube
    }
    nearLight_ = light;
    nearMeshes_.clear();
    const glm::vec3 center = lights_->lights()[light].position;
    for (std::uint32_t i = 0; i < frameCulls_.size(); ++i)
    {
        const MeshCull &c = frameCulls_[i];
        const glm::vec3 away = center - glm::clamp(center, c.bounds.min, c.bounds.max); // au point le plus proche de la boîte
        if (!c.bounded || glm::dot(away, away) <= reach * reach)
        {
            nearMeshes_.push_back(i);
        }
    }
    return nearMeshes_;
}

void ShadowFeature::placeMeshes(ViewDraws &draws)
{
    draws.runs.clear();
    for (const std::uint32_t index : draws.meshes)
    {
        const FrameMesh &m = frameMeshes_[index];
        const auto place = static_cast<std::uint32_t>(frameMatrices_.size());
        frameMatrices_.push_back(draws.viewProjection * m.model);
        if (!draws.runs.empty() && !frameStates_[m.state].alphaTest)
        {
            MeshRun &run = draws.runs.back();
            const FrameMesh &before = frameMeshes_[run.mesh];
            if (before.state == m.state && before.mesh->vertexOffset() == m.mesh->vertexOffset() &&
                before.mesh->indexCount() == m.mesh->indexCount())
            {
                ++run.count;
                continue;
            }
        }
        draws.runs.push_back({index, place, 1});
    }
}

std::uint64_t ShadowFeature::gatherCasters(const ShadowViewFit &fit, const glm::vec3 &eye, CasterMobility mobility, ViewDraws &draws,
                                           std::uint64_t group, std::size_t light)
{
    ShadowHash hash;
    const float reach = lights_ != nullptr && light < lights_->lights().size() ? shadowReach(lights_->lights()[light])
                                                                               : std::numeric_limits<float>::infinity();
    const Frustum frustum = Frustum::fromMatrix(casterClip(fit, reach));
    draws.viewProjection = fit.viewProjection;
    const auto consider = [&](std::uint32_t i)
    {
        const MeshCull &c = frameCulls_[i];
        if (c.movable != (mobility == CasterMobility::kMovable) || (c.bounded && frustum.outside(c.bounds)))
        {
            return;
        }
        // Ombre dédiée : dans sa vue seulement (pour cette lumière).
        const FrameMesh &m = frameMeshes_[i];
        if (group != 0 ? m.group != group : c.dedicated && servedFor(light, m.group))
        {
            return;
        }
        draws.meshes.push_back(i);
        hash.value(m.digest);
    };
    if (group != 0)
    {
        std::ranges::for_each(dedicatedMeshes_, consider);
    }
    else if (std::isfinite(reach))
    {
        std::ranges::for_each(meshesNear(light, reach), consider); // au-delà de sa portée, une lumière n'éclaire rien
    }
    else
    {
        for (std::uint32_t i = 0; i < frameCulls_.size(); ++i)
        {
            consider(i);
        }
    }
    for (const Caster &caster : casters_)
    {
        if (caster.sourced)
        {
            // M10 L8c : éléments d'une source, rejetés par vue ; ceux d'une ombre dédiée dans sa vue seulement (pour cette lumière).
            // Un dessin (instancié) par vue : une tranche de la liste des éléments de l'image.
            if (caster.source.mobility != mobility || caster.source.source == nullptr)
            {
                continue;
            }
            const auto first = static_cast<std::uint32_t>(frameSourceItems_.size());
            for (const ShadowSourceItem &item : caster.source.items)
            {
                if (group != 0 ? item.group != group : servedFor(light, item.group))
                {
                    continue;
                }
                if (item.worldBounds.valid() && frustum.test(item.worldBounds) == CullResult::kOutside)
                {
                    continue;
                }
                frameSourceItems_.push_back(item.index);
                hash.value(caster.id);
                hash.value(item.index);
                hash.value(item.revision); // pose et place : une foule qui s'anime redessine les vues qu'elle touche
            }
            const auto count = static_cast<std::uint32_t>(frameSourceItems_.size()) - first;
            if (count > 0)
            {
                CasterDraw draw;
                draw.matrix = fit.viewProjection;
                draw.firstInstance = first;
                draw.instanceCount = count;
                draw.source = caster.source.source;
                draws.others.push_back(draw);
            }
            continue;
        }
        if (!caster.object)
        {
            continue; // maillage : ci-dessus
        }
        if (caster.objects.mobility != mobility || caster.objects.objects == nullptr || caster.objects.meshes == nullptr)
        {
            continue;
        }
        if (group != 0)
        {
            // M10 L8 (G620) : les objets de cette ombre dédiée, dessinés seuls (niveau 0).
            for (const DedicatedObject &d : caster.objects.dedicated)
            {
                if (d.group != group || !caster.objects.objects->contains(d.object))
                {
                    continue;
                }
                const std::optional<ObjectView> object = caster.objects.objects->objectAtSlot(d.object.index);
                const Mesh *mesh = object && !object->lodMeshes.empty() ? caster.objects.meshes->mesh(object->lodMeshes[0]) : nullptr;
                if (mesh == nullptr || !mesh->valid() || mesh->instanced() ||
                    (object->worldBounds.valid() && frustum.test(object->worldBounds) == CullResult::kOutside))
                {
                    continue;
                }
                draws.others.push_back({mesh, false, fit.viewProjection * object->transform, 0, 1});
                draws.others.back().model = object->transform;
                hash.value(caster.id);
                hash.value(d.object.index);
                hash.value(d.object.generation);  // un autre objet dans le même emplacement : autre empreinte
                hash.value(object->lodMeshes[0]); // maillage dessiné (niveau 0) : changé, l'image est refaite
                hashShape(hash, *mesh);
                hash.value(object->transform);
            }
            continue;
        }
        // Objets qui ont leur ombre dédiée pour cette lumière : écartés de la vue ordinaire.
        std::vector<std::uint32_t> skip;
        for (const DedicatedObject &d : caster.objects.dedicated)
        {
            // Emplacement repris par un autre objet (autre génération) : celui-ci n'est pas dédié, il reste dans la vue ordinaire.
            if (servedFor(light, d.group) && caster.objects.objects->contains(d.object))
            {
                skip.push_back(d.object.index);
            }
        }
        std::sort(skip.begin(), skip.end());
        CullView view;
        view.frustum = frustum;
        view.eye = eye; // LOD choisi depuis la caméra, comme la vue principale
        VisibilityOptions options;
        options.skipSlots = skip;
        caster.objects.objects->prepare(view, scratchBatches_, options);
        const std::span<const GpuInstance> instances = scratchBatches_.instances();
        for (const InstanceBatch &batch : scratchBatches_.batches())
        {
            const Mesh *mesh = caster.objects.meshes->mesh(batch.key.mesh);
            if (mesh == nullptr || !mesh->valid() || mesh->instanced())
            {
                continue;
            }
            const auto first = static_cast<std::uint32_t>(frameInstances_.size());
            hash.value(caster.id);
            hash.value(batch.key.mesh);
            hashShape(hash, *mesh);
            for (std::uint32_t k = 0; k < batch.instanceCount; ++k)
            {
                const GpuInstance &instance = instances[batch.firstInstance + k];
                frameInstances_.push_back(instance);
                hash.bytes(std::as_bytes(std::span(instance.model)));
            }
            draws.others.push_back({mesh, true, fit.viewProjection, first, batch.instanceCount});
        }
    }
    return hash.digest();
}

core::Result<> ShadowFeature::prepare(const FrameData &frame)
{
    ++frame_;
    stats_ = {};
    invalidatePending(); // l'image précédente n'a pas validé ses mises à jour (échec avant la fin de l'enregistrement) : à redessiner
    planned_.clear();
    frameInstances_.clear();
    frameMatrices_.clear();
    frameSourceItems_.clear();
    const std::vector<std::pair<std::size_t, std::uint64_t>> servedBefore = std::move(served_);
    served_.clear();
    // Inscriptions dédiées d'objets retirés de leur ObjectSet (emplacement libre ou repris, autre génération) : oubliées.
    for (Caster &c : casters_)
    {
        if (c.object)
        {
            std::erase_if(c.objects.dedicated,
                          [&](const DedicatedObject &d) { return c.objects.objects == nullptr || !c.objects.objects->contains(d.object); });
        }
    }
    const glm::dvec3 world = glm::dvec3(frame.cameraWorldHigh) + glm::dvec3(frame.cameraWorldLow);
    const glm::vec3 origin = glm::vec3(world - glm::dvec3(frame.cameraRelativeOrigin));
    const glm::vec3 eye = glm::vec3(world);

    std::vector<Request> requests;
    const std::size_t lightCount = lights_ != nullptr ? lights_->lights().size() : 0;
    statuses_.assign(lightCount, ShadowStatus::kNone);
    if (lights_ != nullptr)
    {
        // Mobilité (REN-06) : une lumière Static ou Stationary qui bouge est une violation (comptée, avertie) ; ses vues sont
        // redessinées. Une lumière dont l'index change de type (liste modifiée) repart de zéro.
        const std::vector<Light> &lights = lights_->lights();
        for (std::size_t i = 0; i < lights.size() && i < previousLights_.size(); ++i)
        {
            const Light &now = lights[i];
            const Light &before = previousLights_[i];
            const ShadowBehavior behavior = resolveShadowBehavior(now.mobility, now.shadowMode, lights_->bakedLighting());
            const bool moved = !sameShape(now, before);
            const bool recolored = !sameColor(now, before);
            // M10 L7d : une lumière sur un chemin cuit bouge par construction (pas de violation).
            if (now.type == before.type && ((moved && !behavior.mayMove && !now.bakedPath) || (recolored && !behavior.mayRecolor)))
            {
                ++mobilityViolations_;
                LOG_WARNING("ShadowFeature: light ", i, " is ", now.mobility == LightMobility::kStatic ? "Static" : "Stationary",
                            " but changed; its shadows are redrawn (use LightMobility::kDynamic for lights that move)");
            }
            if (now.type != before.type)
            {
                // Autre type de lumière au même index (setLight) : la tuile publiée appartient à l'ancien type, même si la mise à jour
                // est reportée (amortissement) ; la vue est redessinée tout de suite.
                for (auto &[key, state] : views_)
                {
                    if (key.light == i)
                    {
                        state.rendered = false;
                        state.cacheValid = false;
                    }
                }
            }
            else if (moved)
            {
                for (auto &[key, state] : views_)
                {
                    if (key.light == i)
                    {
                        state.cacheValid = false; // le contenu suit la nouvelle matrice (comparée plus bas)
                    }
                }
            }
        }
        previousLights_ = lights;
        collectRequests(frame, requests);
    }
    allocateTiles(requests);
    frameMeshes_.clear();
    if (!requests.empty())
    {
        collectFrameMeshes();
    }
    // Une ombre dédiée perdue : son objet revient dans les vues ordinaires de la lumière, redessinées dès cette image (ni
    // amortissement, ni budget), sinon il n'aurait aucune ombre de cette lumière jusqu'à leur échéance. Une ombre dédiée gagnée :
    // l'objet quitte celles de ces vues déjà dessinées la même image que sa vue dédiée est dessinée (hors budget elle aussi),
    // sinon une vue ordinaire différée garderait son ancienne silhouette en plus de la nouvelle (ombre double s'il a bougé).
    std::vector<std::size_t> lostLights;
    std::vector<std::size_t> gainedLights;
    for (const auto &pair : servedBefore)
    {
        if (!std::binary_search(served_.begin(), served_.end(), pair))
        {
            lostLights.push_back(pair.first);
        }
    }
    for (const auto &pair : served_)
    {
        if (!std::binary_search(servedBefore.begin(), servedBefore.end(), pair))
        {
            gainedLights.push_back(pair.first);
        }
    }
    const auto listed = [](const std::vector<std::size_t> &lights, std::size_t light)
    { return std::find(lights.begin(), lights.end(), light) != lights.end(); };

    // Vues à mettre à jour (et dues) : jamais dessinées d'abord, puis par priorité de la lumière, puis la plus ancienne (pas de
    // famine sous un budget serré) ; le budget coupe le reste, reporté à l'image suivante.
    struct Candidate
    {
        const Request *request = nullptr;
        ShadowViewFit fit; // à la résolution de la tuile réellement allouée
        Action action = Action::kNone;
        bool forced = false; // ni amortie, ni comptée dans le budget
        ViewDraws staticDraws;
        ViewDraws movableDraws;
        std::uint64_t staticHash = 0;
        std::uint64_t movableHash = 0;
        // M10 bis L11 (G156) : cascade en cache, décalage depuis l'ancre et bandes entrantes (kCopy).
        bool cascadeCache = false;
        glm::ivec3 shift{0};
        float depthBias = 0.0f;
        std::uint32_t stripCount = 0;
        std::array<TileRect, 2> strips{};
        std::array<ViewDraws, 2> stripDraws;
    };
    const auto cell = static_cast<int>(settings_.cascadeCacheTexels);
    std::vector<Candidate> candidates;
    for (const Request &r : requests)
    {
        ViewState &state = views_[r.key];
        ++stats_.views;
        const std::uint64_t group = r.key.group;
        if (!state.tile || (group != 0 && !servedFor(r.key.light, group)))
        {
            continue;
        }
        Candidate c;
        c.request = &r;
        // Vue recalculée à la taille de la tuile quand elle a été réduite faute de place (texels, biais et ancrage réels).
        c.fit = state.tile->size == r.size ? r.fit : fitFor(r, state.tile->size);
        const std::size_t mark = frameInstances_.size();
        const bool movingOnly = r.split && r.key.layer == 1;
        // M10 bis L11 (G156) : cascade d'une lumière en mode Cached : la géométrie fixe reste dans le cache tant que la vue reste dans la
        // cellule de l'ancre (et que la géométrie fixe de la cellule ne change pas).
        c.cascadeCache = cell > 0 && group == 0 && !r.spot && !r.cube && r.behavior.cacheStatic && !movingOnly;
        bool keepAnchor = false;
        if (c.cascadeCache && state.cacheValid && state.cacheAnchored)
        {
            const std::optional<glm::ivec3> offset = cascadeCacheOffset(state.cacheFit, c.fit);
            if (offset && std::abs(offset->x) <= cell && std::abs(offset->y) <= cell && std::abs(offset->z) <= cell)
            {
                keepAnchor = true;
                c.shift = *offset;
            }
        }
        const auto hashStatic = [&](const ShadowViewFit &anchor)
        {
            ShadowHash staticHash;
            if (c.cascadeCache)
            {
                // Empreinte de la cellule : sa matrice et ses casters fixes (rejet sur toute la cellule), stables tant que l'ancre l'est.
                const ShadowViewFit region = cascadeCacheCell(anchor, settings_.cascadeCacheTexels);
                staticHash.value(region.viewProjection);
                staticHash.value(*state.tile);
                staticHash.value(gatherCasters(region, eye, CasterMobility::kStatic, c.staticDraws, group, r.key.light));
                c.staticDraws.retarget(anchor.viewProjection); // rejet sur la cellule, dessin dans la vue de l'ancre
                return staticHash.digest();
            }
            staticHash.value(c.fit.viewProjection);
            staticHash.value(*state.tile);
            if (!movingOnly)
            {
                staticHash.value(gatherCasters(c.fit, eye, CasterMobility::kStatic, c.staticDraws, group, r.key.light));
            }
            return staticHash.digest();
        };
        c.staticHash = hashStatic(keepAnchor ? state.cacheFit : c.fit);
        if (keepAnchor && c.staticHash != state.staticHash)
        {
            // La géométrie fixe de la cellule a changé : nouvelle ancre, la vue de l'image (le cache est redessiné).
            keepAnchor = false;
            c.shift = glm::ivec3(0);
            c.staticDraws.clear();
            c.staticHash = hashStatic(c.fit);
        }
        if (!r.split || movingOnly)
        {
            c.movableHash = gatherCasters(c.fit, eye, CasterMobility::kMovable, c.movableDraws, group, r.key.light);
        }
        const bool matrixChanged = !state.rendered || c.fit.viewProjection != state.renderedFit.viewProjection;
        if (group != 0)
        {
            // G622 : une ombre dédiée n'est redessinée que si son cadre, la lumière (dans la matrice) ou ses casters ont changé.
            const bool same = !matrixChanged && c.staticHash == state.staticHash && c.movableHash == state.movableHash;
            c.action = same ? Action::kNone : Action::kFull;
        }
        else if (!r.behavior.cacheStatic)
        {
            // Dynamic : redessinée à chaque mise à jour, sauf si rien n'a changé et que le réglage le permet (G1317) ; l'image des casters
            // mobiles restée vide n'a rien à refaire.
            const bool same = !matrixChanged && c.staticHash == state.staticHash && c.movableHash == state.movableHash;
            const bool stillEmpty = movingOnly && c.movableDraws.empty() && !matrixChanged && c.movableHash == state.movableHash;
            c.action = stillEmpty || (same && settings_.keepUnchangedViews) ? Action::kNone : Action::kFull;
        }
        else if (c.cascadeCache)
        {
            if (!keepAnchor)
            {
                c.action = Action::kStaticCopy; // cache redessiné pour la vue de l'image (ancre), recopié sans décalage
            }
            else if (matrixChanged || c.movableHash != state.movableHash)
            {
                // Vue déplacée dans la cellule (ou casters mobiles changés) : recopie décalée du cache, bandes entrantes dessinées depuis
                // la géométrie fixe (rejet sur la bande, dessins dans la vue de l'image).
                c.action = Action::kCopy;
                c.depthBias = cascadeCacheDepthBias(state.cacheFit, c.shift.z);
                c.stripCount = cascadeCacheStrips(c.shift, state.tile->size, c.strips);
                for (std::uint32_t i = 0; i < c.stripCount; ++i)
                {
                    gatherCasters(cascadeStripView(c.fit, c.strips[i]), eye, CasterMobility::kStatic, c.stripDraws[i], group, r.key.light);
                    c.stripDraws[i].retarget(c.fit.viewProjection);
                }
            }
        }
        else if (!state.cacheValid || matrixChanged || c.staticHash != state.staticHash)
        {
            c.action = Action::kStaticCopy;
        }
        else if (!state.rendered || c.movableHash != state.movableHash)
        {
            c.action = Action::kCopy;
        }
        if (c.action == Action::kNone)
        {
            ++stats_.cacheHits;
            frameInstances_.resize(mark);
            continue;
        }
        // Une ombre dédiée jamais dessinée est hors budget (différée, son objet n'aurait aucune ombre de cette lumière) ; ses mises à
        // jour suivantes entrent dans le budget (G622 : elle garde l'image précédente en attendant).
        c.forced = group != 0 ? !state.rendered : listed(lostLights, r.key.light) || (state.rendered && listed(gainedLights, r.key.light));
        if (state.rendered && !c.forced && frame_ - state.lastUpdate < r.interval)
        {
            ++stats_.deferred; // amortissement : la vue garde son contenu et sa matrice précédents
            frameInstances_.resize(mark);
            continue;
        }
        candidates.push_back(std::move(c));
    }
    const auto serviceKey = [&](const Candidate &c)
    {
        const ViewState &state = views_[c.request->key];
        return ShadowServiceKey{state.rendered, c.request->priority, frame_ - state.lastUpdate};
    };
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&](const Candidate &a, const Candidate &b) { return shadowServiceBefore(serviceKey(a), serviceKey(b)); });
    std::uint32_t budget = settings_.maxViewUpdatesPerFrame;
    // REN-09 : les faces d'une ombre omnidirectionnelle à mettre à jour le sont toutes la même image (une seule pose par lumière pour le
    // récepteur) : la première prend sur le budget, les suivantes aussi tant qu'il en reste, puis le dépassent.
    std::vector<std::size_t> cubesServed;
    for (Candidate &c : candidates)
    {
        const Request &r = *c.request;
        ViewState &state = views_[r.key];
        const bool cubeServed = r.cube && std::find(cubesServed.begin(), cubesServed.end(), r.key.light) != cubesServed.end();
        if (!c.forced)
        {
            if (budget == 0 && !cubeServed)
            {
                ++stats_.deferred; // budget épuisé (ses instances restent dans le tampon de l'image, inutilisées)
                continue;
            }
            budget -= budget > 0 ? 1 : 0;
            if (r.cube && !cubeServed)
            {
                cubesServed.push_back(r.key.light);
            }
        }
        PlannedView planned;
        planned.key = r.key;
        planned.tile = *state.tile;
        planned.action = c.action;
        if (c.action == Action::kFull)
        {
            planned.staticDraws = std::move(c.staticDraws);
            planned.staticDraws.viewProjection = c.fit.viewProjection;
            planned.staticDraws.append(c.movableDraws);
            ++stats_.fullRedraws;
        }
        else
        {
            if (c.action == Action::kStaticCopy)
            {
                planned.staticDraws = std::move(c.staticDraws);
                ++stats_.staticRedraws;
            }
            if (!c.movableDraws.empty())
            {
                ++stats_.movableRedraws;
            }
            planned.movableDraws = std::move(c.movableDraws);
            ++stats_.cacheCopies;
            planned.cacheOffset = glm::ivec2(c.shift.x, c.shift.y);
            planned.cacheDepthBias = c.depthBias;
            planned.stripCount = c.stripCount;
            planned.strips = c.strips;
            planned.stripDraws = std::move(c.stripDraws);
            stats_.cacheShifts += c.action == Action::kCopy && c.shift != glm::ivec3(0) ? 1u : 0u;
            stats_.stripRedraws += c.stripCount > 0 ? 1u : 0u;
        }
        ++stats_.viewsUpdated;
        stats_.dedicatedUpdated += r.key.group != 0 ? 1u : 0u;
        planned_.push_back(std::move(planned));
        // Provisoire : validé à la fin de l'enregistrement de la passe de l'atlas (recordAtlas), invalidé sinon (invalidatePending).
        pending_.push_back(r.key);
        state.rendered = true;
        state.cacheValid = r.behavior.cacheStatic;
        if (c.action == Action::kStaticCopy || !c.cascadeCache)
        {
            state.cacheAnchored = c.cascadeCache; // G156 : la géométrie fixe du cache est celle de cette vue
            state.cacheFit = c.fit;
        }
        state.renderedFit = c.fit;
        state.staticHash = c.staticHash;
        state.movableHash = c.movableHash;
        state.lastUpdate = frame_;
        state.spot = r.spot;
        state.cube = r.cube;
        state.params = paramsFor(r.key.light);
    }
    // Seules les instances des dessins retenus sont envoyées (budget, amortissement, instances fixes des vues recopiées exclus).
    std::vector<GpuInstance> compact;
    std::vector<std::pair<ShadowCasterSource *, std::vector<std::uint32_t>>> sourceItems; // M10 L8c : éléments retenus, par source
    for (PlannedView &view : planned_)
    {
        for (ViewDraws *draws : {&view.staticDraws, &view.movableDraws, &view.stripDraws[0], &view.stripDraws[1]})
        {
            placeMeshes(*draws);
            for (CasterDraw &d : draws->others)
            {
                if (d.source != nullptr)
                {
                    auto it = std::find_if(sourceItems.begin(), sourceItems.end(), [&](const auto &s) { return s.first == d.source; });
                    if (it == sourceItems.end())
                    {
                        sourceItems.emplace_back(d.source, std::vector<std::uint32_t>{});
                        it = std::prev(sourceItems.end());
                    }
                    const auto first = static_cast<std::uint32_t>(it->second.size());
                    it->second.insert(it->second.end(), frameSourceItems_.begin() + d.firstInstance,
                                      frameSourceItems_.begin() + d.firstInstance + d.instanceCount);
                    d.firstInstance = first;
                    continue;
                }
                if (!d.instanced)
                {
                    continue;
                }
                const auto first = static_cast<std::uint32_t>(compact.size());
                compact.insert(compact.end(), frameInstances_.begin() + d.firstInstance,
                               frameInstances_.begin() + d.firstInstance + d.instanceCount);
                d.firstInstance = first;
            }
        }
    }
    frameInstances_ = std::move(compact);
    stats_.uploadedInstances = static_cast<std::uint32_t>(frameInstances_.size());
    stats_.mobilityViolations = mobilityViolations_;
    for (const auto &[source, items] : sourceItems)
    {
        if (auto r = source->prepareShadowDraws(items); !r)
        {
            planned_.clear(); // rien de cette image n'est dessiné : les vues seront refaites à la suivante
            invalidatePending();
            return r;
        }
    }
    updateContactView(frame);
    writeGpuData(origin);
    return uploadFrame();
}

std::vector<Define> ShadowFeature::shaderDefines() const
{
    std::vector<Define> defines;
    if (settings_.contactShadows)
    {
        defines.emplace_back("OROSMO_CONTACT_SHADOWS", "1");
        if (contactMaskWanted())
        {
            defines.emplace_back("OROSMO_CONTACT_MASK", "1"); // G1450
        }
    }
    if (lights_ != nullptr && !lights_->areaLightShadows())
    {
        defines.emplace_back("OROSMO_AREA_LIGHTS_UNSHADOWED", "1"); // G1364 : leur boucle est à part, sans ombre (area_lights.glsl)
    }
    if (halfLightingTiles() != 0)
    {
        defines.emplace_back("OROSMO_SHADOW_HALF", "1");
        if (!halfOverflow_ && halfChannelsSuffice())
        {
            defines.emplace_back("OROSMO_SHADOW_HALF_ALL", "1");
        }
    }
    return defines;
}

bool ShadowFeature::halfChannelsSuffice() const noexcept
{
    if (lights_ == nullptr)
    {
        return false;
    }
    // La directionnelle a toujours sa voie ; une locale qui demande une ombre en prend une, même si le budget ne la sert pas. Une
    // lumière cuite chargée n'a plus d'ombre en temps réel : elle n'en prend pas.
    std::uint32_t channels = 1;
    for (const Light &light : lights_->lights())
    {
        const bool local = light.type != LightType::kNone && light.type != LightType::kAmbient && light.type != LightType::kDirectional;
        if (local && resolveShadowBehavior(light.mobility, light.shadowMode, lights_->bakedLighting()).realtime &&
            ++channels > kHalfShadowLights)
        {
            return false; // une scène peut avoir des centaines de lumières : la cinquième suffit
        }
    }
    return true;
}

std::uint32_t ShadowFeature::halfLightingTiles() const noexcept
{
    return settings_.halfResolution && !atlas_.isNull() && device_.capabilities().compute ? halfTileBit(kHalfShadowTile) : 0;
}

void ShadowFeature::frameEnded() noexcept { halfGroups_.frameEnded(); }

bool ShadowFeature::contactMaskWanted() const noexcept { return settings_.contactShadows && halfLightingTiles() != 0 && !contactOutside_; }

void ShadowFeature::observePrepass(const PrepassContent &content) noexcept
{
    // Les programmes de cette image ont été choisis avant ses dessins : elle garde le masque, la suivante passe à la profondeur recopiée.
    contactMaskFrame_ = contactMaskWanted() && content.halfLighting;
    contactOutside_ = contactOutside_ || (settings_.contactShadows && content.halfLighting && !content.complete);
}

core::Result<> ShadowFeature::declareHalfLighting(RenderGraphBuilder &builder, const HalfLightingTargets &targets)
{
    if (halfProgram_ == nullptr)
    {
        auto program = library_.loadCompute(shaderDirectory_ / "shadow_half.comp");
        if (!program)
        {
            return std::unexpected(program.error());
        }
        halfProgram_ = *program;
    }
    // L'atlas (écrit par « shadow.atlas ») est déclaré lu dans declarePasses, qui l'importe.
    builder.graph()
        .addPass(kHalfPass, PassType::kGeneric,
                 [this, targets](RenderPassContext &ctx) -> core::Result<>
                 {
                     if (ctx.frame() == nullptr || ctx.frame()->group.isNull())
                     {
                         return makeError(ErrorCode::kInvalidArgument, "shadow.half: the frame has no group 0 (FrameData)");
                     }
                     auto pipeline = pipelines_.compute(*halfProgram_);
                     if (!pipeline)
                     {
                         return std::unexpected(pipeline.error());
                     }
                     rhi::BindGroupDesc desc;
                     desc.debugName = "shadow.half";
                     desc.entries = {{.binding = 0,
                                      .type = rhi::BindingType::kSampledTexture,
                                      .texture = ctx.texture(targets.depth),
                                      .sampler = targets.sampler},
                                     {.binding = 1,
                                      .type = rhi::BindingType::kSampledTexture,
                                      .texture = ctx.texture(targets.normals),
                                      .sampler = targets.sampler},
                                     {.binding = 2, .type = rhi::BindingType::kStorageImage, .texture = ctx.texture(targets.target)}};
                     appendReceiverBindings(desc);
                     auto group = halfGroups_.get(device_, desc);
                     if (!group)
                     {
                         return std::unexpected(group.error());
                     }
                     const HalfLightingPush push = halfLightingPush(targets.tileSize, kHalfShadowTile);
                     rhi::CommandEncoder &e = ctx.encoder();
                     e.bindComputePipeline(*pipeline);
                     e.setBindGroup(0, ctx.frame()->group);
                     e.setBindGroup(1, *group);
                     e.setPushConstants(std::as_bytes(std::span(&push, 1)));
                     e.dispatch((targets.tileSize.width + kHalfWorkgroup - 1) / kHalfWorkgroup,
                                (targets.tileSize.height + kHalfWorkgroup - 1) / kHalfWorkgroup, 1);
                     return {};
                 })
        .read(targets.depth)
        .read(targets.normals)
        .write(targets.target);
    return contactMaskFrame_ ? declareContactMask(builder, targets) : core::Result<>{};
}

core::Result<> ShadowFeature::ensureContactMask(rhi::Extent2D size)
{
    if (!contactMask_.isNull() && contactMaskSize_.width == size.width && contactMaskSize_.height == size.height)
    {
        return {};
    }
    const auto create = [this](const char *name, rhi::Format format, rhi::Extent2D extent)
    {
        rhi::TextureDesc desc;
        desc.format = format;
        desc.size = {extent.width, extent.height, 1};
        desc.usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kStorage;
        desc.debugName = name;
        return device_.createTexture(desc);
    };
    auto mask = create("shadow.contact.mask", rhi::Format::kR32Uint, halfTileSize(size));
    if (!mask)
    {
        return std::unexpected(mask.error());
    }
    const rhi::Extent2D groups{(size.width + kContactTile - 1) / kContactTile, (size.height + kContactTile - 1) / kContactTile};
    auto tiles = create("shadow.contact.tiles", rhi::Format::kRGBA32Float, groups);
    if (!tiles)
    {
        device_.destroy(*mask);
        return std::unexpected(tiles.error());
    }
    auto reach = create("shadow.contact.reach", rhi::Format::kR32Uint, groups);
    if (!reach)
    {
        device_.destroy(*mask);
        device_.destroy(*tiles);
        return std::unexpected(reach.error());
    }
    device_.destroy(contactMask_); // destruction différée par le RHI : une image en vol a pu les lire
    device_.destroy(contactTiles_);
    device_.destroy(contactReach_);
    contactMask_ = *mask;
    contactTiles_ = *tiles;
    contactReach_ = *reach;
    contactMaskSize_ = size;
    return {};
}

core::Result<> ShadowFeature::declareContactMask(RenderGraphBuilder &builder, const HalfLightingTargets &targets)
{
    for (auto [program, file] :
         {std::pair{&contactTilesProgram_, "shadow_contact_tiles.comp"}, std::pair{&contactReachProgram_, "shadow_contact_reach.comp"},
          std::pair{&contactProgram_, "shadow_contact.comp"}})
    {
        if (*program == nullptr)
        {
            auto loaded = library_.loadCompute(shaderDirectory_ / file);
            if (!loaded)
            {
                return std::unexpected(loaded.error());
            }
            *program = *loaded;
        }
    }
    const rhi::Extent2D size = builder.resources().renderSize;
    if (auto r = ensureContactMask(size); !r)
    {
        return r;
    }
    RenderGraph &graph = builder.graph();
    const rhi::Extent2D groups{(size.width + kContactTile - 1) / kContactTile, (size.height + kContactTile - 1) / kContactTile};
    const auto import = [&graph](const char *name, rhi::TextureHandle texture, rhi::Format format, rhi::Extent2D extent)
    {
        return graph.importTexture(name, texture,
                                   {.format = format, .size = extent, .usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kStorage});
    };
    const RgTexture mask = import("shadow.contact.mask", contactMask_, rhi::Format::kR32Uint, halfTileSize(size));
    const RgTexture tiles = import("shadow.contact.tiles", contactTiles_, rhi::Format::kRGBA32Float, groups);
    const RgTexture reach = import("shadow.contact.reach", contactReach_, rhi::Format::kR32Uint, groups);
    // Passe de calcul : `sampled` (liaisons du groupe 1 dans l'ordre), puis `target` en image de stockage à la liaison `binding`.
    struct Input
    {
        std::uint32_t binding = 0;
        RgTexture texture;
    };
    const auto pass = [&](const char *name, ShaderProgram &program, std::vector<Input> sampled, Input target, rhi::Extent2D dispatch)
    {
        auto declared = graph.addPass(
            name, PassType::kGeneric,
            [this, name, &program, sampled, target, dispatch, sampler = targets.sampler](RenderPassContext &ctx) -> core::Result<>
            {
                if (ctx.frame() == nullptr || ctx.frame()->group.isNull())
                {
                    return makeError(ErrorCode::kInvalidArgument, std::string(name) + ": the frame has no group 0 (FrameData)");
                }
                auto pipeline = pipelines_.compute(program);
                if (!pipeline)
                {
                    return std::unexpected(pipeline.error());
                }
                rhi::BindGroupDesc desc;
                desc.debugName = name;
                for (const Input &input : sampled)
                {
                    desc.entries.push_back({.binding = input.binding,
                                            .type = rhi::BindingType::kSampledTexture,
                                            .texture = ctx.texture(input.texture),
                                            .sampler = sampler});
                }
                desc.entries.push_back(
                    {.binding = target.binding, .type = rhi::BindingType::kStorageImage, .texture = ctx.texture(target.texture)});
                appendReceiverBindings(desc);
                auto group = halfGroups_.get(device_, desc);
                if (!group)
                {
                    return std::unexpected(group.error());
                }
                rhi::CommandEncoder &e = ctx.encoder();
                e.bindComputePipeline(*pipeline);
                e.setBindGroup(0, ctx.frame()->group);
                e.setBindGroup(1, *group);
                e.dispatch(dispatch.width, dispatch.height, 1);
                return {};
            });
        for (const Input &input : sampled)
        {
            declared.read(input.texture);
        }
        declared.write(target.texture);
    };
    pass(kContactTilesPass, *contactTilesProgram_, {{0, targets.depth}}, {1, tiles}, groups);
    pass(kContactReachPass, *contactReachProgram_, {{0, tiles}}, {1, reach},
         {(groups.width + kHalfWorkgroup - 1) / kHalfWorkgroup, (groups.height + kHalfWorkgroup - 1) / kHalfWorkgroup});
    pass(kContactPass, *contactProgram_, {{0, targets.depth}, {1, targets.normals}, {3, reach}}, {2, mask}, groups);
    contactMaskRead_ = mask; // la scène le lit : declarePasses
    return builder.addFrameBinding(
        {.binding = kContactMaskBinding, .type = rhi::BindingType::kSampledTexture, .texture = contactMask_, .sampler = targets.sampler});
}

void ShadowFeature::updateContactView(const FrameData &frame)
{
    const rhi::Extent2D size{static_cast<std::uint32_t>(frame.viewport.x), static_cast<std::uint32_t>(frame.viewport.y)};
    const glm::dvec3 world = glm::dvec3(frame.cameraWorldHigh) + glm::dvec3(frame.cameraWorldLow);
    const glm::dvec3 origin = world - glm::dvec3(frame.cameraRelativeOrigin); // monde = repère des shaders + origin
    // La profondeur recopiée à la fin de l'image précédente a été dessinée avec la vue retenue alors (contactView_).
    contactPrevious_ = contactView_;
    contactView_ = {frame.viewProj, frame.proj, origin, size, frame_};
    if (contactMaskFrame_) // G1450 : la profondeur lue est celle de cette image
    {
        contactPrevious_ = contactView_;
    }
    const ContactView &previous = contactPrevious_;
    const bool valid =
        contactMaskFrame_ || (settings_.contactShadows && contactWritten_ != 0 && contactWritten_ + 1 == frame_ &&
                              previous.frame + 1 == frame_ && previous.size.width == size.width && previous.size.height == size.height &&
                              contactSize_.width == size.width && contactSize_.height == size.height);
    stats_.contactShadows = valid;
    if (!valid)
    {
        gpu_.contactMatrix = glm::mat4(1.0f);
        gpu_.contact = glm::vec4(0.0f);
        gpu_.contactDepth = glm::vec4(0.0f);
        return;
    }
    // Point du repère des shaders de cette image -> repère des shaders de l'image précédente (l'origine a pu bouger : rendu relatif à
    // la caméra) -> clip de l'image précédente (jitter compris : celui de la profondeur relue).
    const glm::vec3 shift = glm::vec3(origin - previous.origin);
    gpu_.contactMatrix = previous.viewProj * glm::translate(glm::mat4(1.0f), shift);
    gpu_.contact = {settings_.contactLength, static_cast<float>(settings_.contactSteps), settings_.contactThickness,
                    contactMaskFrame_ ? 2.0f : 1.0f};
    // w : taille d'un pixel de la profondeur relue à 1 m (perspective) ou partout (orthographique), pour le biais du shader.
    gpu_.contactDepth = {previous.proj[2][2], previous.proj[3][2], previous.proj[2][3] == 0.0f ? 1.0f : 0.0f,
                         2.0f / (std::max(std::abs(previous.proj[1][1]), 1e-6f) * static_cast<float>(std::max(previous.size.height, 1u)))};
}

float pcssSourceRadius(const Light &light, float sourceRadius, float sourceAngle) noexcept
{
    const auto automatic = [](float v) { return !(v >= 0.0f) || !std::isfinite(v); };
    if (light.type == LightType::kDirectional)
    {
        const float degrees = automatic(sourceAngle) ? kDefaultSourceAngleDegrees : std::min(sourceAngle, 30.0f);
        return std::tan(glm::radians(0.5f * degrees));
    }
    if (!automatic(sourceRadius))
    {
        return sourceRadius;
    }
    if (light.type == LightType::kRect)
    {
        return std::sqrt(4.0f * light.halfWidth * light.halfHeight / glm::pi<float>()); // disque de même aire
    }
    if (light.type == LightType::kDisk)
    {
        return light.halfWidth;
    }
    return kDefaultSourceRadius;
}

void ShadowFeature::writeGpuData(const glm::vec3 &origin)
{
    ShadowGpuData g{};
    const glm::mat4 toWorld = glm::translate(glm::mat4(1.0f), origin); // repère des shaders -> monde
    g.directional = {-1.0f, 0.0f, 0.0f, 0.0f};
    g.filter = {static_cast<float>(settings_.pcfRadius), settings_.constantBias, settings_.slopeBias, settings_.normalOffset};
    g.atlas = {1.0f / static_cast<float>(settings_.atlasSize), static_cast<float>(settings_.atlasSize), 0.0f, 0.0f};
    if (settings_.softShadows)
    {
        g.soft = {static_cast<float>(settings_.softSamples), static_cast<float>(settings_.softSearchSamples), settings_.softMaxRadius,
                  settings_.softRotate ? 1.0f : 0.0f};
    }
    // M10 L4 : rayon de la source de la lumière `index` (PCSS), lu dans la lumière actuelle et ses réglages.
    const auto sourceOf = [this](std::size_t index)
    {
        if (!settings_.softShadows || lights_ == nullptr || index >= lights_->lights().size())
        {
            return 0.0f;
        }
        const LightShadowParams params = paramsFor(index);
        return pcssSourceRadius(lights_->lights()[index], params.sourceRadius, params.sourceAngle);
    };
    std::uint32_t spots = 0;
    std::uint32_t dedicated = 0;
    std::vector<std::pair<std::size_t, ShadowTileData>> localDedicated; // M10 L8 : (lumière, tuile), écrites après celles du soleil
    std::map<std::size_t, std::uint32_t> pointOfLight; // REN-09 : rang des ombres omnidirectionnelles (faces consécutives dans views_)
    std::map<std::size_t, std::uint32_t> spotOfLight;  // rang d'un projecteur (sa seconde image vient après dans views_)
    for (const auto &[key, state] : views_)
    {
        if (!state.tile || !state.rendered)
        {
            continue;
        }
        const glm::mat4 toAtlas = atlasTileMatrix(*state.tile, settings_.atlasSize);
        const glm::vec4 rect = tileRect(*state.tile, settings_.atlasSize);
        const ShadowViewFit &drawn = state.renderedFit;
        const float inverseDepth = 1.0f / std::max(drawn.depthRange, 1e-6f);
        if (key.group != 0)
        {
            if (!servedFor(key.light, key.group))
            {
                continue;
            }
            if (state.spot)
            {
                localDedicated.push_back({key.light,
                                          {toAtlas * drawn.viewProjection * toWorld,
                                           rect,
                                           {drawn.texelWorld, drawn.nearPlane, drawn.farPlane, static_cast<float>(key.light)}}});
            }
            else if (dedicated < kMaxDedicatedShadows)
            {
                g.dedicated[dedicated++] = {toAtlas * drawn.viewProjection * toWorld, rect, {drawn.texelWorld, inverseDepth, 1.0f, 0.0f}};
            }
        }
        else if (state.cube)
        {
            auto [slot, added] = pointOfLight.try_emplace(key.light, static_cast<std::uint32_t>(pointOfLight.size()));
            if (slot->second >= kMaxPointShadows || key.cascade >= kPointShadowFaces)
            {
                if (added)
                {
                    pointOfLight.erase(slot);
                }
                continue;
            }
            const std::uint32_t rank = slot->second;
            if (added)
            {
                g.pointPosition[rank] = glm::vec4(drawn.center - origin, state.params.fadeStart);
                g.pointParams[rank] = {static_cast<float>(key.light), drawn.nearPlane, drawn.farPlane, state.params.fadeEnd};
            }
            const std::uint32_t face = rank * kPointShadowFaces + key.cascade;
            g.pointFaceRect[face] = rect;
            // Tangente du demi-angle relue dans la projection dessinée (1 / P[1][1]) : le récepteur projette exactement comme elle.
            g.pointFaceParams[face] = {1.0f / drawn.projection[1][1], drawn.texelWorld, 1.0f, sourceOf(key.light)};
        }
        else if (key.layer == 1)
        {
            if (!state.spot && key.cascade < kMaxShadowCascades)
            {
                g.cascadeMoving[key.cascade] = {toAtlas * drawn.viewProjection * toWorld,
                                                rect,
                                                {drawn.texelWorld, inverseDepth, 1.0f, settings_.cascadeBlend * 0.5f * (rect.z - rect.x)}};
                g.softSun.x = sourceOf(key.light); // revue #88 : aussi sans vue de cascade ordinaire dans views_
            }
            else if (const auto spot = spotOfLight.find(key.light); state.spot && spot != spotOfLight.end())
            {
                g.spotMoving[spot->second] = {
                    toAtlas * drawn.viewProjection * toWorld, rect, {drawn.texelWorld, drawn.nearPlane, drawn.farPlane, 1.0f}};
            }
        }
        else if (!state.spot && key.cascade < kMaxShadowCascades)
        {
            g.directional.x = static_cast<float>(key.light);
            g.directional.y = static_cast<float>(settings_.cascadeCount);
            g.directional.z = settings_.maxDistance * (1.0f - std::clamp(settings_.fadeFraction, 0.0f, 1.0f));
            g.directional.w = settings_.maxDistance;
            g.cascadeMatrix[key.cascade] = toAtlas * state.renderedFit.viewProjection * toWorld;
            g.cascadeRect[key.cascade] = rect;
            // M10 bis L11 : w : largeur de la zone de fondu vers la cascade suivante (uv de l'atlas, 0 : pas de fondu).
            g.cascadeParams[key.cascade] = {state.renderedFit.texelWorld, 1.0f / std::max(state.renderedFit.depthRange, 1e-6f), 1.0f,
                                            settings_.cascadeBlend * 0.5f * (rect.z - rect.x)};
            g.softSun.x = sourceOf(key.light);
        }
        else if (state.spot && spots < kMaxSpotShadows)
        {
            const ShadowViewFit &fit = state.renderedFit;
            const glm::mat4 inverseView = glm::inverse(fit.view);
            const glm::vec3 position = glm::vec3(inverseView[3]);
            const glm::vec3 direction = -glm::normalize(glm::vec3(inverseView[2]));
            g.spotMatrix[spots] = toAtlas * fit.viewProjection * toWorld;
            g.spotRect[spots] = rect;
            g.spotParams[spots] = {static_cast<float>(key.light), fit.nearPlane, fit.farPlane,
                                   fit.texelWorld}; // plans de la vue réellement dessinée
            g.spotPosition[spots] = glm::vec4(position - origin, state.params.fadeStart);
            g.spotDirection[spots] = glm::vec4(direction, state.params.fadeEnd);
            g.spotSource[spots / 4][spots % 4] = sourceOf(key.light);
            spotOfLight[key.light] = spots;
            ++spots;
        }
    }
    // Ombres dédiées des lumières locales : seulement celles d'une lumière dont la vue ordinaire est publiée (le récepteur les lit
    // depuis la branche de cette lumière, avec son fondu).
    std::uint32_t local = 0;
    for (const auto &[light, tile] : localDedicated)
    {
        if (dedicated + local < kMaxDedicatedShadows && (spotOfLight.contains(light) || pointOfLight.contains(light)))
        {
            g.dedicated[dedicated + local++] = tile;
        }
    }
    g.atlas.z = static_cast<float>(spots);
    g.atlas.w = static_cast<float>(dedicated);
    g.contactMatrix = gpu_.contactMatrix; // M10 bis L11 : écrits par updateContactView
    g.contact = gpu_.contact;
    g.contactDepth = gpu_.contactDepth;
    g.points.x = static_cast<float>(pointOfLight.size());
    halfOverflow_ = halfOverflow_ || (lights_ != nullptr && !halfChannelsSuffice()); // sans lumières encore : rien à retenir
    g.points.y = static_cast<float>(local);
    gpu_ = g;
}

namespace
{
// Cylindre d'axe `axis` qui contient les tuiles orthographiques `views` (coins et décalage normal compris) : centre, rayon².
glm::vec4 orthoBound(std::span<const ShadowReceiverView> views, float normalOffset, glm::vec3 &axis) noexcept
{
    constexpr glm::vec4 kNone{0.0f, 0.0f, 0.0f, 1e30f};
    glm::vec3 low(0.0f);
    glm::vec3 high(0.0f);
    std::vector<glm::vec4> disks;
    for (const ShadowReceiverView &view : views)
    {
        const glm::vec3 u(view.u);
        const glm::vec3 v(view.v);
        const glm::vec3 forward(view.depth);
        if (view.params.x == 0.0f || !(glm::dot(forward, forward) > 0.0f))
        {
            continue; // pas dessinée : ne contient aucun point
        }
        const glm::vec3 direction = glm::normalize(forward);
        if (disks.empty())
        {
            axis = direction;
        }
        else if (glm::dot(axis, direction) < 0.99999f)
        {
            return kNone; // soleil qui tourne : vues dessinées sous des directions différentes
        }
        const glm::vec3 center = u * ((view.tile.x - view.u.w) / glm::dot(u, u)) + v * ((view.tile.y - view.v.w) / glm::dot(v, v)) +
                                 forward * ((0.5f - view.depth.w) / glm::dot(forward, forward));
        const float radius = 1.001f * std::numbers::sqrt2_v<float> * view.tile.z / glm::length(u) + normalOffset * view.params.x;
        low = disks.empty() ? center : glm::min(low, center);
        high = disks.empty() ? center : glm::max(high, center);
        disks.emplace_back(center, radius);
    }
    if (disks.empty())
    {
        return {0.0f, 0.0f, 0.0f, -1.0f};
    }
    const glm::vec3 middle = 0.5f * (low + high);
    float radius = 0.0f;
    for (const glm::vec4 &disk : disks)
    {
        radius = std::max(radius, glm::length(glm::vec3(disk) - middle) + disk.w);
    }
    return {middle, radius * radius};
}

// Cône depuis la lumière (`origin`) qui contient les tuiles perspectives `views` : axe, cos² du demi-angle ; négatif : pas de borne.
glm::vec4 coneBound(std::span<const ShadowReceiverView> views, float normalOffset, const glm::vec3 &origin, float atlasSize) noexcept
{
    constexpr glm::vec4 kNone{0.0f, 0.0f, 1.0f, -1.0f};
    glm::vec3 axis(0.0f);
    for (const ShadowReceiverView &view : views)
    {
        axis += glm::vec3(view.depth);
    }
    const float length = glm::length(axis);
    if (!(length > 1e-3f))
    {
        return kNone;
    }
    axis /= length;
    float halfAngle = 0.0f;
    for (const ShadowReceiverView &view : views)
    {
        // Vue dessinée avant que la lumière ne bouge (budget) : un autre sommet, la borne ne vaut plus.
        const glm::vec3 forward(view.depth);
        const auto at = [&origin](const glm::vec4 &row) { return glm::dot(glm::vec3(row), origin) + row.w; };
        if (std::abs(at(view.depth)) > 1e-3f || std::abs(at(view.u)) > 1e-3f || std::abs(at(view.v)) > 1e-3f)
        {
            return kNone;
        }
        const float tangent = view.params.x * (view.tile.z * atlasSize + normalOffset);
        halfAngle = std::max(halfAngle, std::acos(std::clamp(glm::dot(axis, forward), -1.0f, 1.0f)) +
                                            std::atan(std::numbers::sqrt2_v<float> * tangent) + 0.01f);
    }
    const float cosine = std::cos(halfAngle);
    return halfAngle < glm::radians(85.0f) ? glm::vec4(axis, cosine * cosine) : kNone;
}
} // namespace

std::uint32_t packShadowReceiver(const ShadowGpuData &data, ShadowReceiverData &out) noexcept
{
    out.filter = data.filter;
    out.atlas = {data.atlas.x, data.atlas.y, 0.0f, 0.0f};
    out.soft = data.soft;
    out.contactMatrix = data.contactMatrix;
    out.contact = data.contact;
    out.contactDepth = data.contactDepth;
    const auto disk = [&out](std::uint32_t first, std::uint32_t capacity, float count)
    {
        const auto samples = static_cast<std::uint32_t>(count);
        for (std::uint32_t i = 0; i < std::min(samples / 2, capacity); ++i)
        {
            out.disk[first + i] = glm::vec4(vogelDiskSample(2 * i, samples, 0.0f), vogelDiskSample(2 * i + 1, samples, 0.0f));
        }
    };
    disk(0, kShadowDiskSearch, data.soft.y);
    disk(kShadowDiskSearch, kShadowDiskFilter, data.soft.x);
    std::uint32_t views = 0;
    std::uint32_t slot = 0;
    const auto row = [](const glm::mat4 &m, int r) { return glm::vec4(m[0][r], m[1][r], m[2][r], m[3][r]); };
    const auto tile = [](const glm::vec4 &rect, float penumbra)
    { return glm::vec4(0.5f * (rect.x + rect.z), 0.5f * (rect.y + rect.w), 0.5f * (rect.z - rect.x), penumbra); };
    const auto rate = [](float source, float texel, float scale)
    { return source > 0.0f && texel > 0.0f && scale > 0.0f ? source / (texel * scale) : 0.0f; };
    const auto ortho = [&](const glm::mat4 &matrix, const glm::vec4 &rect, const glm::vec4 &params)
    {
        ShadowReceiverView &view = out.views[views++];
        view = {};
        if (params.z != 0.0f) // sinon pas dessinée : une vue à zéro ne contient aucun point
        {
            view = {row(matrix, 0),
                    row(matrix, 1),
                    row(matrix, 2),
                    tile(rect, rate(data.softSun.x, params.x, params.y)),
                    {params.x, params.w, 0.0f, params.y}};
        }
    };
    const auto perspective = [&](const glm::vec4 &u, const glm::vec4 &v, const glm::vec4 &distance, const glm::vec4 &rect, float texel,
                                 float nearPlane, float farPlane, float source)
    {
        const float a = farPlane / (farPlane - nearPlane);
        out.views[views++] = {u, v, distance, tile(rect, rate(source, texel, nearPlane * a)), {texel, 0.0f, a, nearPlane * a}};
    };
    const auto dedicatedOf = [&](std::size_t light)
    {
        const std::uint32_t first = static_cast<std::uint32_t>(data.atlas.w);
        for (std::uint32_t d = first; d < first + static_cast<std::uint32_t>(data.points.y); ++d)
        {
            const ShadowTileData &t = data.dedicated[d];
            if (static_cast<std::size_t>(t.params.w) == light)
            {
                perspective(row(t.matrix, 0), row(t.matrix, 1), row(t.matrix, 3), t.rect, t.params.x, t.params.y, t.params.z, 0.0f);
            }
        }
    };
    const auto light = [&](float owner, const glm::vec4 &position, const glm::vec4 &axis, const glm::vec4 &range, std::uint32_t first,
                           std::uint32_t ordinary, std::uint32_t group, bool cube, std::uint32_t firstDedicated)
    {
        const std::span<const ShadowReceiverView> dedicated(out.views + firstDedicated, views - firstDedicated);
        glm::vec3 direction(axis);
        const glm::vec4 bound = slot == 0 ? orthoBound(dedicated, data.filter.w, direction)
                                          : coneBound(dedicated, data.filter.w, glm::vec3(position), data.atlas.y);
        out.owners[slot / 4][slot % 4] = owner;
        out.lights[slot++] = {
            glm::vec4(glm::vec3(position), static_cast<float>(first)),
            glm::vec4(direction, static_cast<float>(ordinary)),
            range,
            {static_cast<float>(firstDedicated), static_cast<float>(dedicated.size()), static_cast<float>(group), cube ? 1.0f : 0.0f},
            bound};
    };
    for (glm::vec4 &owner : out.owners)
    {
        owner = glm::vec4(-1.0f);
    }
    // Directionnelle : cascades, casters mobiles (jusqu'à la dernière image dessinée), ombres dédiées.
    const std::uint32_t cascades = static_cast<std::uint32_t>(data.directional.y);
    for (std::uint32_t c = 0; c < cascades; ++c)
    {
        ortho(data.cascadeMatrix[c], data.cascadeRect[c], data.cascadeParams[c]);
    }
    std::uint32_t moving = cascades;
    while (moving > 0 && data.cascadeMoving[moving - 1].params.z == 0.0f)
    {
        --moving;
    }
    for (std::uint32_t c = 0; c < moving; ++c)
    {
        ortho(data.cascadeMoving[c].matrix, data.cascadeMoving[c].rect, data.cascadeMoving[c].params);
    }
    const std::uint32_t sunDedicated = views;
    for (std::uint32_t d = 0; d < static_cast<std::uint32_t>(data.atlas.w); ++d)
    {
        const ShadowTileData &t = data.dedicated[d];
        ortho(t.matrix, t.rect, {t.params.x, t.params.y, t.params.z, 0.0f});
    }
    light(data.directional.x, {}, {}, {data.directional.z, data.directional.w, 0.0f, 0.0f}, 0, cascades + moving, cascades, false,
          sunDedicated);
    for (std::uint32_t s = 0; s < static_cast<std::uint32_t>(data.atlas.z); ++s)
    {
        const std::uint32_t first = views;
        const glm::vec4 &params = data.spotParams[s];
        const float source = data.spotSource[s / 4][static_cast<int>(s % 4)];
        const glm::mat4 &m = data.spotMatrix[s];
        perspective(row(m, 0), row(m, 1), row(m, 3), data.spotRect[s], params.w, params.y, params.z, source);
        const ShadowTileData &t = data.spotMoving[s];
        if (t.params.w != 0.0f)
        {
            perspective(row(t.matrix, 0), row(t.matrix, 1), row(t.matrix, 3), t.rect, t.params.x, t.params.y, t.params.z, source);
        }
        const std::uint32_t dedicated = views;
        dedicatedOf(static_cast<std::size_t>(params.x));
        light(params.x, data.spotPosition[s], data.spotDirection[s], {data.spotPosition[s].w, data.spotDirection[s].w, params.y, params.z},
              first, dedicated - first, 1, false, dedicated);
    }
    for (std::uint32_t p = 0; p < static_cast<std::uint32_t>(data.points.x); ++p)
    {
        const glm::vec4 &params = data.pointParams[p];
        const std::uint32_t first = p * kPointShadowFaces;
        glm::vec3 faces(0.0f); // rayon de la source, plus grand texel
        for (std::uint32_t face = first; face < first + kPointShadowFaces; ++face)
        {
            const glm::vec4 &faceParams = data.pointFaceParams[face];
            // Pas encore dessinée, ou hors du cône d'un projecteur large : une tuile vide ne contient aucun point.
            const bool drawn = faceParams.z != 0.0f;
            out.faces[face] = drawn ? tile(data.pointFaceRect[face], faceParams.y) : glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            faces = drawn ? glm::vec3(faceParams.w, std::max(faces.y, faceParams.y), 0.0f) : faces;
        }
        const std::uint32_t dedicated = views;
        dedicatedOf(static_cast<std::size_t>(params.x));
        light(params.x, data.pointPosition[p], glm::vec4(faces, 0.0f), {data.pointPosition[p].w, params.w, params.y, params.z}, first, 1, 1,
              true, dedicated);
    }
    out.atlas.z = static_cast<float>(slot);
    return views;
}

namespace
{
// Sommets par instance de l'image, dans `buffer` agrandi par puissances de deux.
core::Result<> uploadStream(rhi::Device &device, GpuBuffer &buffer, std::span<const std::byte> bytes, const char *name)
{
    if (bytes.empty())
    {
        return {};
    }
    if (!buffer.valid() || buffer.size() < bytes.size())
    {
        rhi::BufferDesc desc;
        desc.size = std::bit_ceil(std::max<std::uint64_t>(bytes.size(), 4096));
        desc.usage = rhi::BufferUsage::kVertex | rhi::BufferUsage::kCopyDst;
        desc.debugName = name;
        auto made = GpuBuffer::create(device, desc);
        if (!made)
        {
            return std::unexpected(made.error());
        }
        buffer = std::move(*made);
    }
    return buffer.update(0, bytes);
}
} // namespace

core::Result<> ShadowFeature::uploadFrame()
{
    const std::uint32_t views = packShadowReceiver(gpu_, receiver_);
    const std::size_t used = offsetof(ShadowReceiverData, views) + views * sizeof(ShadowReceiverView);
    if (auto r = dataBuffer_.update(0, std::as_bytes(std::span(&receiver_, 1)).first(used)); !r)
    {
        return r;
    }
    if (auto r = uploadStream(device_, instanceBuffer_, std::as_bytes(std::span(frameInstances_)), "shadow.instances"); !r)
    {
        return r;
    }
    return uploadStream(device_, matrixBuffer_, std::as_bytes(std::span(frameMatrices_)), "shadow.matrices");
}

// ── Passes (GPU) ───────────────────────────────────────────────────────────────────────────────────────────────────

bool ShadowFeature::staticWorkPlanned() const noexcept
{
    return cacheFresh_ ||
           std::any_of(planned_.begin(), planned_.end(), [](const PlannedView &p) { return p.action == Action::kStaticCopy; });
}

bool ShadowFeature::copiesPlanned() const noexcept
{
    return std::any_of(planned_.begin(), planned_.end(),
                       [](const PlannedView &p) { return p.action == Action::kStaticCopy || p.action == Action::kCopy; });
}

std::optional<std::uint64_t> ShadowFeature::passSignature() const
{
    if (atlas_.isNull())
    {
        return 0;
    }
    std::uint64_t signature = mixPassSignature(1, atlas_);
    signature = mixPassSignature(signature, cache_);
    signature = mixPassSignature(signature, std::uint64_t{settings_.atlasSize});
    signature = mixPassSignature(signature, std::uint64_t{staticWorkPlanned()});
    signature = mixPassSignature(signature, std::uint64_t{copiesPlanned()});
    signature =
        mixPassSignature(signature, std::uint64_t{settings_.contactShadows}); // M10 bis L11 : passe et liaison des ombres de contact
    signature = mixPassSignature(signature, contactHistory_);
    signature = mixPassSignature(signature, std::uint64_t{contactMaskFrame_}); // G1450
    signature = mixPassSignature(signature, std::uint64_t{contactOutside_});
    signature = mixPassSignature(signature, contactMask_);
    signature = mixPassSignature(signature, std::uint64_t{halfLightingTiles()});
    return mixPassSignature(signature, std::uint64_t{atlasFresh_ || !planned_.empty()});
}

core::Result<> ShadowFeature::declarePasses(RenderGraphBuilder &builder)
{
    RenderGraph &graph = builder.graph();
    // M10 bis L11 : ombres de contact. La profondeur de la scène est recopiée APRÈS la passe de scène (sa lecture voit l'écriture de
    // la scène) dans une texture gardée, lue à l'image suivante par les récepteurs (liaison du groupe 0, non déclarée comme lecture de
    // la scène : elle lit le contenu de l'image précédente, écrit ensuite).
    contactCopyDeclared_ = false;
    if (contactMaskFrame_)
    {
        builder.addSceneInput(contactMaskRead_);
    }
    else if (settings_.contactShadows && (contactMaskWanted() || !contactMask_.isNull()))
    {
        // Les programmes de l'image la déclarent (`shaderDefines`), même si elle n'a pas pu calculer le masque ; un programme imposé avant
        // le passage à la profondeur recopiée aussi : ils la trouvent, et ne la lisent pas (`contact.w` < 2).
        if (contactMask_.isNull())
        {
            if (auto r = ensureContactMask(builder.resources().renderSize); !r)
            {
                return r;
            }
        }
        if (auto r = builder.addFrameBinding({.binding = kContactMaskBinding,
                                              .type = rhi::BindingType::kSampledTexture,
                                              .texture = contactMask_,
                                              .sampler = pointSampler_});
            !r)
        {
            return r;
        }
    }
    if (settings_.contactShadows && (!contactMaskFrame_ || contactOutside_)) // la seconde : l'image d'après la relira
    {
        if (auto r = ensureContactHistory(builder.resources().renderSize); !r)
        {
            return r;
        }
        const RgTexture depth = builder.resources().sceneDepth;
        if (depth.valid())
        {
            const RgTextureDesc historyDesc{
                .format = kShadowFormat, .size = contactSize_, .usage = rhi::TextureUsage::kRenderTarget | rhi::TextureUsage::kSampled};
            const RgTexture history = graph.importTexture("shadow.contact.history", contactHistory_, historyDesc);
            graph
                .addPass("shadow.contact.depth", PassType::kGeneric,
                         [this, depth](RenderPassContext &ctx) { return recordContactDepth(ctx, depth); })
                .read(depth)
                .write(history);
            contactCopyDeclared_ = true;
        }
        if (auto r = builder.addFrameBinding({.binding = kContactDepthBinding,
                                              .type = rhi::BindingType::kSampledTexture,
                                              .texture = contactHistory_,
                                              .sampler = pointSampler_});
            !r)
        {
            return r;
        }
    }
    else if (settings_.contactShadows && !(contactHistory_.isNull() && atlas_.isNull()))
    {
        // Un programme imposé, compilé avant le masque, déclare encore cette liaison : il la trouve, et ne la lit pas (`contact.w` à 2).
        // Sans profondeur recopiée jusqu'ici, l'atlas en tient lieu : une texture de profondeur aussi, sans rien allouer.
        if (auto r = builder.addFrameBinding({.binding = kContactDepthBinding,
                                              .type = rhi::BindingType::kSampledTexture,
                                              .texture = contactHistory_.isNull() ? atlas_ : contactHistory_,
                                              .sampler = pointSampler_});
            !r)
        {
            return r;
        }
    }
    if (atlas_.isNull())
    {
        return {};
    }
    const RgTextureDesc desc{.format = kShadowFormat,
                             .size = {settings_.atlasSize, settings_.atlasSize},
                             .usage = rhi::TextureUsage::kRenderTarget | rhi::TextureUsage::kSampled};
    const RgTexture atlas = graph.importTexture("shadow.atlas", atlas_, desc);
    const bool staticWork = staticWorkPlanned();
    const bool copies = copiesPlanned();
    RgTexture cache;
    if (staticWork || copies)
    {
        cache = graph.importTexture("shadow.cache", cache_, desc);
    }
    if (staticWork)
    {
        graph.addPass("shadow.cache", PassType::kGeneric, [this](RenderPassContext &ctx) { return recordStatic(ctx); }).write(cache);
    }
    if (atlasFresh_ || !planned_.empty())
    {
        auto pass = graph.addPass("shadow.atlas", PassType::kGeneric, [this](RenderPassContext &ctx) { return recordAtlas(ctx); });
        if (cache.valid())
        {
            pass.read(cache);
        }
        pass.write(atlas);
    }
    if (auto half = graph.pass(kHalfPass)) // G1312 : après les images d'ombre de cette image, comme la scène
    {
        half->readFinal(atlas);
    }
    builder.addSceneInput(atlas);
    return {};
}

core::Result<rhi::PipelineHandle> ShadowFeature::casterPipeline(const Mesh &mesh, CasterKind kind)
{
    GraphicsState state = shadowCasterState();
    for (const rhi::VertexBufferLayout &layout : mesh.vertexBuffers())
    {
        if (layout.stepRate == rhi::VertexStepRate::kVertex)
        {
            state.vertexBuffers.push_back(layout);
        }
    }
    for (const rhi::VertexAttribute &attribute : mesh.vertexAttributes())
    {
        if (attribute.location == 0)
        {
            state.vertexAttributes.push_back(attribute); // la position seule : les autres attributs ne sont pas lus
        }
    }
    if (kind == CasterKind::kInstanced || kind == CasterKind::kMerged)
    {
        // Quatre colonnes : le modèle d'une GpuInstance, ou clip × modèle.
        const std::uint32_t stride = kind == CasterKind::kMerged ? sizeof(glm::mat4) : sizeof(GpuInstance);
        state.vertexBuffers.push_back({.binding = 1, .stride = stride, .stepRate = rhi::VertexStepRate::kInstance});
        for (std::uint32_t i = 0; i < 4; ++i)
        {
            state.vertexAttributes.push_back(
                {.location = kInstanceFirstLocation + i, .binding = 1, .format = rhi::VertexFormat::kFloat4, .offset = i * 16});
        }
    }
    switch (kind)
    {
        case CasterKind::kInstanced:
            state.debugName = "shadow.caster.instanced";
            return pipelines_.graphics(*instancedCasterProgram_, state);
        case CasterKind::kMerged:
            state.debugName = "shadow.caster.merged";
            return pipelines_.graphics(*mergedCasterProgram_, state);
        case CasterKind::kAlphaTest:
            state.debugName = "shadow.caster.alpha";
            return pipelines_.graphics(*alphaCasterProgram_, state);
        case CasterKind::kSingle:
            break;
    }
    state.debugName = "shadow.caster";
    return pipelines_.graphics(*casterProgram_, state);
}

core::Result<> ShadowFeature::drawMeshRuns(rhi::CommandEncoder &e, const ViewDraws &draws)
{
    std::uint32_t bound = std::numeric_limits<std::uint32_t>::max(); // état lié
    for (const MeshRun &run : draws.runs)
    {
        const FrameMesh &m = frameMeshes_[run.mesh];
        const MeshState &state = frameStates_[m.state];
        if (m.state != bound)
        {
            rhi::PipelineHandle &pipeline = framePipelines_[m.state];
            if (pipeline.isNull())
            {
                auto found = casterPipeline(*m.mesh, state.alphaTest ? CasterKind::kAlphaTest : CasterKind::kMerged);
                if (!found)
                {
                    return std::unexpected(found.error());
                }
                pipeline = *found;
            }
            bound = m.state;
            e.setPipeline(pipeline);
            e.setVertexBuffer(0, state.vertices);
            if (!state.alphaTest)
            {
                e.setVertexBuffer(1, matrixBuffer_.handle());
            }
            e.setIndexBuffer(state.indices, rhi::IndexType::kUint32);
        }
        if (state.alphaTest)
        {
            // Bloc du shader : clip × modèle puis (alpha, seuil, mode, 0) ; mode comme TransparentShadowMode (2 masqué, 3 tramé).
            struct AlphaPush
            {
                glm::mat4 matrix;
                glm::vec4 params;
            } push{frameMatrices_[run.first],
                   {m.transparency.alpha, m.transparency.cutoff, static_cast<float>(static_cast<int>(m.transparency.mode)), 0.0f}};
            e.setPushConstants(std::as_bytes(std::span(&push, 1)));
        }
        e.drawIndexed(m.mesh->indexCount(), run.count, 0, m.mesh->vertexOffset(), state.alphaTest ? 0 : run.first);
        ++stats_.drawCalls;
        stats_.casterInstances += run.count;
    }
    return {};
}

core::Result<> ShadowFeature::drawCasters(rhi::CommandEncoder &e, const ViewDraws &draws)
{
    if (auto r = drawMeshRuns(e, draws); !r)
    {
        return r;
    }
    rhi::PipelineHandle current;
    for (const CasterDraw &d : draws.others)
    {
        if (d.source != nullptr)
        {
            // M10 L8c : la source lie son pipeline, ses groupes et ses tampons ; le suivant est relié ensuite.
            auto drawn = d.source->recordShadowDraws(e, d.matrix, d.firstInstance, d.instanceCount);
            if (!drawn)
            {
                return std::unexpected(drawn.error());
            }
            current = {};
            stats_.drawCalls += *drawn;
            stats_.casterInstances += d.instanceCount * *drawn;
            continue;
        }
        auto pipeline = casterPipeline(*d.mesh, d.instanced ? CasterKind::kInstanced : CasterKind::kSingle);
        if (!pipeline)
        {
            return std::unexpected(pipeline.error());
        }
        if (*pipeline != current)
        {
            e.setPipeline(*pipeline);
            current = *pipeline;
        }
        e.setPushConstants(std::as_bytes(std::span(&d.matrix, 1)));
        e.setVertexBuffer(0, d.mesh->vertexBuffer());
        if (d.instanced)
        {
            e.setVertexBuffer(1, instanceBuffer_.handle());
        }
        e.setIndexBuffer(d.mesh->indexBuffer(), rhi::IndexType::kUint32);
        e.drawIndexed(d.mesh->indexCount(), d.instanceCount, 0, d.mesh->vertexOffset(), d.instanced ? d.firstInstance : 0);
        ++stats_.drawCalls;
        stats_.casterInstances += d.instanceCount;
    }
    return {};
}

namespace
{
core::Result<rhi::PipelineHandle> tilePipeline(PipelineCache &pipelines, const ShaderProgram &program, const char *name)
{
    GraphicsState state;
    state.vertexBuffers.clear();
    state.raster.cull = rhi::CullMode::kNone;
    state.depth = {true, true, rhi::CompareOp::kAlways};
    state.depthFormat = kShadowFormat;
    state.colorTargets.clear();
    state.debugName = name;
    return pipelines.graphics(program, state);
}

void setTile(rhi::CommandEncoder &e, const AtlasTile &tile)
{
    e.setViewport({.x = static_cast<float>(tile.x),
                   .y = static_cast<float>(tile.y),
                   .width = static_cast<float>(tile.size),
                   .height = static_cast<float>(tile.size)});
    e.setScissor({.x = static_cast<std::int32_t>(tile.x), .y = static_cast<std::int32_t>(tile.y), .width = tile.size, .height = tile.size});
}

// Bloc de shadow_tile.frag (OROSMO_SHADOW_COPY) : rectangle source (pixels, [x0, x1) × [y0, y1)), décalage (source = pixel + décalage),
// profondeur ajoutée (M10 bis L11). Décalage et ajout nuls : copie exacte.
struct TileCopyPush
{
    glm::ivec4 rect{0};
    glm::ivec4 offset{0};
    glm::vec4 depth{0.0f};
};
static_assert(sizeof(TileCopyPush) == 48);

void pushCopy(rhi::CommandEncoder &e, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height, glm::ivec2 offset,
              float bias)
{
    TileCopyPush push;
    push.rect = glm::ivec4(static_cast<int>(x), static_cast<int>(y), static_cast<int>(x + width), static_cast<int>(y + height));
    push.offset = glm::ivec4(offset, 0, 0);
    push.depth = glm::vec4(bias, 0.0f, 0.0f, 0.0f);
    e.setPushConstants(std::as_bytes(std::span(&push, 1)));
}
} // namespace

core::Result<> ShadowFeature::recordStatic(RenderPassContext &ctx)
{
    rhi::CommandEncoder &e = ctx.encoder();
    auto clear = tilePipeline(pipelines_, *clearProgram_, "shadow.tile.clear");
    if (!clear)
    {
        return std::unexpected(clear.error());
    }
    rhi::RenderPassDesc pass;
    pass.depth =
        rhi::DepthAttachment{.texture = cache_, .load = cacheFresh_ ? rhi::LoadOp::kClear : rhi::LoadOp::kLoad, .clearDepth = 1.0f};
    pass.debugName = "shadow.cache";
    e.beginRenderPass(pass);
    ++stats_.renderPasses;
    for (const PlannedView &view : planned_)
    {
        if (view.action != Action::kStaticCopy)
        {
            continue;
        }
        setTile(e, view.tile);
        e.setPipeline(*clear);
        e.draw(3);
        if (auto r = drawCasters(e, view.staticDraws); !r)
        {
            e.endRenderPass();
            invalidatePending();
            return r;
        }
    }
    e.endRenderPass();
    cacheFresh_ = false;
    return {};
}

core::Result<> ShadowFeature::recordAtlas(RenderPassContext &ctx)
{
    rhi::CommandEncoder &e = ctx.encoder();
    auto clear = tilePipeline(pipelines_, *clearProgram_, "shadow.tile.clear");
    if (!clear)
    {
        return std::unexpected(clear.error());
    }
    auto copy = tilePipeline(pipelines_, *copyProgram_, "shadow.tile.copy");
    if (!copy)
    {
        return std::unexpected(copy.error());
    }
    rhi::RenderPassDesc pass;
    pass.depth =
        rhi::DepthAttachment{.texture = atlas_, .load = atlasFresh_ ? rhi::LoadOp::kClear : rhi::LoadOp::kLoad, .clearDepth = 1.0f};
    pass.debugName = "shadow.atlas";
    e.beginRenderPass(pass);
    ++stats_.renderPasses;
    for (const PlannedView &view : planned_)
    {
        setTile(e, view.tile);
        if (view.action == Action::kFull)
        {
            e.setPipeline(*clear);
            e.draw(3);
        }
        else
        {
            e.setPipeline(*copy);
            e.setBindGroup(0, copyGroup_);
            pushCopy(e, view.tile.x, view.tile.y, view.tile.size, view.tile.size, view.cacheOffset, view.cacheDepthBias);
            e.draw(3);
            // M10 bis L11 (G156) : bandes entrantes (sans source dans le cache décalé) dessinées depuis la géométrie fixe.
            for (std::uint32_t i = 0; i < view.stripCount; ++i)
            {
                const TileRect &strip = view.strips[i];
                e.setScissor({.x = static_cast<std::int32_t>(view.tile.x + strip.x),
                              .y = static_cast<std::int32_t>(view.tile.y + strip.y),
                              .width = strip.width,
                              .height = strip.height});
                if (auto r = drawCasters(e, view.stripDraws[i]); !r)
                {
                    e.endRenderPass();
                    invalidatePending();
                    return r;
                }
            }
            if (view.stripCount > 0)
            {
                setTile(e, view.tile);
            }
        }
        const ViewDraws &draws = view.action == Action::kFull ? view.staticDraws : view.movableDraws;
        if (auto r = drawCasters(e, draws); !r)
        {
            e.endRenderPass();
            invalidatePending();
            return r;
        }
    }
    e.endRenderPass();
    atlasFresh_ = false;
    pending_.clear(); // mises à jour enregistrées : le cache et les empreintes de ces vues sont maintenant valides
    return {};
}

core::Result<> ShadowFeature::ensureContactHistory(rhi::Extent2D size)
{
    size.width = std::max(size.width, 1u);
    size.height = std::max(size.height, 1u);
    if (!contactHistory_.isNull() && contactSize_.width == size.width && contactSize_.height == size.height)
    {
        return {};
    }
    rhi::TextureDesc desc;
    desc.format = kShadowFormat;
    desc.size = {size.width, size.height, 1};
    desc.usage = rhi::TextureUsage::kRenderTarget | rhi::TextureUsage::kSampled;
    desc.debugName = "shadow.contact.history";
    auto created = device_.createTexture(desc);
    if (!created)
    {
        return std::unexpected(created.error());
    }
    device_.destroy(contactHistory_); // destruction différée par le RHI : une image en vol a pu la lier
    contactHistory_ = *created;
    contactSize_ = size;
    contactWritten_ = 0; // contenu indéfini : rien à relire avant la prochaine recopie
    return {};
}

core::Result<> ShadowFeature::recordContactDepth(RenderPassContext &ctx, RgTexture sceneDepth)
{
    const rhi::TextureHandle source = ctx.texture(sceneDepth);
    const auto desc = device_.textureDesc(source);
    if (!desc || !rhi::hasFlag(desc->usage, rhi::TextureUsage::kSampled) || desc->size.width != contactSize_.width ||
        desc->size.height != contactSize_.height)
    {
        if (!contactWarned_)
        {
            contactWarned_ = true;
            LOG_WARNING("ShadowFeature: contact shadows need the scene depth as a texture (SceneRenderer::setDepthAsTextureEnabled(true)); "
                        "they stay off");
        }
        contactWritten_ = 0;
        return {};
    }
    if (source != contactSource_ || contactSourceGroup_.isNull())
    {
        rhi::BindGroupDesc group;
        group.entries.push_back({.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = source, .sampler = pointSampler_});
        group.debugName = "shadow.contact.source";
        auto created = device_.createBindGroup(group);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        device_.destroy(contactSourceGroup_);
        contactSourceGroup_ = *created;
        contactSource_ = source;
    }
    auto copy = tilePipeline(pipelines_, *copyProgram_, "shadow.contact.copy");
    if (!copy)
    {
        return std::unexpected(copy.error());
    }
    rhi::CommandEncoder &e = ctx.encoder();
    rhi::RenderPassDesc pass;
    pass.depth = rhi::DepthAttachment{.texture = contactHistory_, .load = rhi::LoadOp::kClear, .clearDepth = 0.0f};
    pass.debugName = "shadow.contact.depth";
    e.beginRenderPass(pass);
    e.setViewport(
        {.x = 0.0f, .y = 0.0f, .width = static_cast<float>(contactSize_.width), .height = static_cast<float>(contactSize_.height)});
    e.setScissor({.x = 0, .y = 0, .width = contactSize_.width, .height = contactSize_.height});
    e.setPipeline(*copy);
    e.setBindGroup(0, contactSourceGroup_);
    pushCopy(e, 0, 0, contactSize_.width, contactSize_.height, glm::ivec2(0), 0.0f);
    e.draw(3);
    e.endRenderPass();
    contactWritten_ = frame_;
    return {};
}

} // namespace orosmo::renderer
