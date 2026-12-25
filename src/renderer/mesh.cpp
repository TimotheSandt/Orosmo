#include "orosmo/renderer/mesh.hpp"

#include "orosmo/renderer/material.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cstddef>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <numeric>
#include <string>

namespace orosmo::renderer
{

namespace
{
// Bloc ModelBlock de shaders/rhi/mesh.vert (std140) : trois mat4 de 64 octets (modèle, normales, modèle précédent), un uvec4 puis
// un vec4 (M10 L7c-6).
struct ModelBlock
{
    glm::mat4 model;
    glm::mat4 normalMatrix;
    glm::mat4 prevModel;
    // x : identifiant d'objet ; y : réglages d'ombre (kNoReceiveBit), surface (M10 L3), page de lightmap + 1 dans les bits 24 à 31
    // (M10 L7c-6) ; z, w : lueur (API-40, demi-flottants r g, b a)
    glm::uvec4 info;
    glm::vec4 lightmapScaleOffset; // M10 L7c-6 : UV de la page = UV2 × xy + zw
};
constexpr std::uint32_t kNoReceiveBit = 1u; // shadow_receiver.glsl : le dessin ne reçoit pas d'ombre (API-24)
constexpr std::uint32_t kSurfaceBit = 2u;   // M10 L3 : rugosité (bits 8 à 15) et métal (bits 16 à 23) réglés (mesh.frag, AOV)
static_assert(sizeof(glm::mat4) == 64);
static_assert(offsetof(ModelBlock, model) == 0);
static_assert(offsetof(ModelBlock, normalMatrix) == 64);
static_assert(offsetof(ModelBlock, prevModel) == 128 && offsetof(ModelBlock, info) == Mesh::kModelBlockInfoOffset);
constexpr std::uint32_t kLightmapPageShift = 24; // M10 L7c-6 : page + 1 sur 8 bits (lightmap.glsl)
static_assert(offsetof(ModelBlock, lightmapScaleOffset) == 208);
static_assert(sizeof(ModelBlock) == 224 && sizeof(ModelBlock) == Mesh::kModelBlockSize);
static_assert(Mesh::kMaxLightmapPages == 255, "page + 1 tient sur 8 bits");
} // namespace

using core::ErrorCode;
using core::makeError;

namespace
{
core::Result<rhi::VertexFormat> formatFor(std::uint32_t floats)
{
    switch (floats)
    {
        case 1:
            return rhi::VertexFormat::kFloat1;
        case 2:
            return rhi::VertexFormat::kFloat2;
        case 3:
            return rhi::VertexFormat::kFloat3;
        case 4:
            return rhi::VertexFormat::kFloat4;
    }
    return makeError(ErrorCode::kInvalidArgument,
                     "Mesh: an attribute has " + std::to_string(floats) + " floats; only 1 to 4 are supported");
}

core::Result<> addAttributes(const std::vector<std::uint32_t> &sizes, std::uint32_t binding, std::uint32_t firstLocation,
                             std::vector<rhi::VertexAttribute> &attributes, std::uint32_t &strideBytes)
{
    std::uint32_t offsetFloats = 0;
    for (std::size_t i = 0; i < sizes.size(); ++i)
    {
        auto format = formatFor(sizes[i]);
        if (!format)
        {
            return std::unexpected(format.error());
        }
        attributes.push_back(
            {.location = firstLocation + static_cast<std::uint32_t>(i), .binding = binding, .format = *format, .offset = offsetFloats * 4});
        offsetFloats += sizes[i];
    }
    strideBytes = offsetFloats * 4;
    return {};
}
} // namespace

core::Result<Mesh> Mesh::create(rhi::Device &device, const MeshData &data, const MeshPlacement *placement)
{
    if (data.vertices.empty() || data.indices.empty() || data.attributeSizes.empty())
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "Mesh::create: vertices, indices and attribute sizes are required (" + data.name + ")");
    }
    Mesh mesh;
    std::vector<rhi::VertexBufferLayout> layouts;
    std::vector<rhi::VertexAttribute> attributes;
    std::uint32_t vertexStride = 0;
    if (auto r = addAttributes(data.attributeSizes, 0, 0, attributes, vertexStride); !r)
    {
        return std::unexpected(r.error());
    }
    if (data.vertices.size() % (vertexStride / 4) != 0)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "Mesh::create: the vertex array is not a whole number of vertices (" + data.name + ")");
    }
    layouts.push_back({.binding = 0, .stride = vertexStride, .stepRate = rhi::VertexStepRate::kVertex});
    // Chaque index doit désigner un sommet existant : sinon le dessin lirait hors du tampon de sommets.
    const std::size_t vertexCount = data.vertices.size() / (vertexStride / 4);
    if (auto bad = std::ranges::find_if(data.indices, [&](std::uint32_t i) { return i >= vertexCount; }); bad != data.indices.end())
    {
        return makeError(ErrorCode::kOutOfRange, "Mesh::create: index " + std::to_string(*bad) + " refers to vertex " +
                                                     std::to_string(*bad) + " but there are only " + std::to_string(vertexCount) +
                                                     " vertices (" + data.name + ")");
    }

    std::uint32_t instanceStride = 0;
    if (!data.instanceAttributeSizes.empty())
    {
        if (auto r = addAttributes(data.instanceAttributeSizes, 1, static_cast<std::uint32_t>(data.attributeSizes.size()), attributes,
                                   instanceStride);
            !r)
        {
            return std::unexpected(r.error());
        }
        if (data.instances.empty() || data.instances.size() % (instanceStride / 4) != 0)
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "Mesh::create: instance data is empty or not a whole number of instances (" + data.name + ")");
        }
        layouts.push_back({.binding = 1, .stride = instanceStride, .stepRate = rhi::VertexStepRate::kInstance});
        mesh.instanceSizes_ = data.instanceAttributeSizes;
        mesh.instanceCount_ = static_cast<std::uint32_t>(data.instances.size() / (instanceStride / 4));
    }

    auto makeBuffer = [&](rhi::BufferUsage usage, std::span<const std::byte> bytes, const char *suffix) -> core::Result<GpuBuffer>
    {
        rhi::BufferDesc d;
        d.size = bytes.size();
        d.usage = usage | rhi::BufferUsage::kCopyDst | rhi::BufferUsage::kCopySrc;
        d.debugName = data.name + suffix;
        return GpuBuffer::create(device, d, bytes);
    };
    if (placement != nullptr)
    {
        mesh.vertexBuffer_ = placement->vertices;
        mesh.vertexOwner_ = placement->owner;
        mesh.firstVertex_ = placement->firstVertex;
        mesh.indexBuffer_ = placement->indices;
    }
    else
    {
        auto vb = makeBuffer(rhi::BufferUsage::kVertex | data.extraVertexUsage, std::as_bytes(std::span(data.vertices)), ".vertices");
        auto ib = makeBuffer(rhi::BufferUsage::kIndex, std::as_bytes(std::span(data.indices)), ".indices");
        if (!vb || !ib)
        {
            return std::unexpected(!vb ? vb.error() : ib.error());
        }
        mesh.vertexBuffer_ = std::make_shared<GpuBuffer>(std::move(*vb));
        mesh.indexBuffer_ = std::make_shared<GpuBuffer>(std::move(*ib));
    }
    mesh.vertexBytes_ = data.vertices.size() * sizeof(float);
    if (!data.instanceAttributeSizes.empty())
    {
        auto inst = makeBuffer(rhi::BufferUsage::kVertex, std::as_bytes(std::span(data.instances)), ".instances");
        if (!inst)
        {
            return std::unexpected(inst.error());
        }
        mesh.instanceBuffer_ = std::move(*inst);
    }
    if (!data.lightmapUvs.empty())
    {
        // M10 L7c-1 : second flux (UV2), une paire par sommet ; l'emplacement 11 ne doit pas être pris par un autre attribut.
        if (data.lightmapUvs.size() != vertexCount * 2)
        {
            return makeError(ErrorCode::kInvalidArgument, "Mesh::create: lightmapUvs needs 2 floats per vertex (" +
                                                              std::to_string(data.lightmapUvs.size()) + " for " +
                                                              std::to_string(vertexCount) + " vertices, " + data.name + ")");
        }
        if (std::ranges::any_of(attributes, [](const rhi::VertexAttribute &a) { return a.location == kLightmapUvLocation; }))
        {
            return makeError(ErrorCode::kInvalidArgument, "Mesh::create: location " + std::to_string(kLightmapUvLocation) +
                                                              " is used by an attribute and by lightmapUvs (" + data.name + ")");
        }
        auto uv2 = makeBuffer(rhi::BufferUsage::kVertex, std::as_bytes(std::span(data.lightmapUvs)), ".lightmapUvs");
        if (!uv2)
        {
            return std::unexpected(uv2.error());
        }
        mesh.lightmapUvBuffer_ = std::make_shared<GpuBuffer>(std::move(*uv2));
    }
    mesh.indexCount_ = static_cast<std::uint32_t>(data.indices.size());
    mesh.staticVertices_ = !rhi::hasFlag(data.extraVertexUsage, rhi::BufferUsage::kStorage);
    if (data.attributeSizes.front() >= 3) // position : attribut 0, au début de chaque sommet
    {
        const std::size_t floats = vertexStride / 4;
        for (std::size_t v = 0; v < vertexCount; ++v)
        {
            const float *p = data.vertices.data() + v * floats;
            mesh.localBounds_.merge(Aabb{{p[0], p[1], p[2]}, {p[0], p[1], p[2]}});
        }
        // M10 L5 : aire des triangles (indexés, sinon sommets pris trois par trois) ; un index hors limites est ignoré.
        const auto corner = [&](std::size_t v)
        {
            const float *q = data.vertices.data() + v * floats;
            return glm::dvec3(q[0], q[1], q[2]);
        };
        const std::size_t corners = data.indices.empty() ? vertexCount : data.indices.size();
        double area = 0.0;
        for (std::size_t t = 0; t + 2 < corners; t += 3)
        {
            const std::size_t a = data.indices.empty() ? t : data.indices[t];
            const std::size_t b = data.indices.empty() ? t + 1 : data.indices[t + 1];
            const std::size_t c = data.indices.empty() ? t + 2 : data.indices[t + 2];
            if (a < vertexCount && b < vertexCount && c < vertexCount)
            {
                area += 0.5 * glm::length(glm::cross(corner(b) - corner(a), corner(c) - corner(a)));
            }
        }
        mesh.localArea_ = static_cast<float>(area);
    }
    mesh.layouts_ = commonLayouts({std::move(layouts), std::move(attributes)});
    mesh.device_ = &device;
    if (auto r = mesh.createModelBlock(data.name); !r)
    {
        return std::unexpected(r.error());
    }
    return mesh;
}

// Bloc ModelBlock de mesh.vert (std140) : matrice du modèle puis matrice des normales (inverse transposée, en mat4).
core::Result<> Mesh::createModelBlock(const std::string &name)
{
    rhi::BufferDesc md;
    md.size = sizeof(ModelBlock);
    md.usage = rhi::BufferUsage::kUniform | rhi::BufferUsage::kCopyDst;
    md.debugName = name + ".model";
    auto model = GpuBuffer::create(*device_, md);
    if (!model)
    {
        return std::unexpected(model.error());
    }
    modelBuffer_ = std::move(*model);
    rhi::BindGroupDesc bg;
    bg.entries.push_back(
        {.binding = 0, .type = rhi::BindingType::kUniformBuffer, .buffer = modelBuffer_.handle(), .size = sizeof(ModelBlock)});
    bg.debugName = name + ".modelGroup";
    auto group = device_->createBindGroup(bg);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    modelGroup_ = *group;
    return uploadTransform();
}

// Le même objet pour toutes les dispositions égales : les comparer d'un dessin à l'autre revient à comparer deux adresses.
std::shared_ptr<const VertexLayouts> Mesh::commonLayouts(VertexLayouts &&layouts)
{
    static std::mutex mutex; // maillages créés par plusieurs fils (chargement)
    static std::vector<std::weak_ptr<const VertexLayouts>> known;
    const std::lock_guard lock(mutex);
    std::shared_ptr<const VertexLayouts> found;
    std::erase_if(known,
                  [&](const std::weak_ptr<const VertexLayouts> &held)
                  {
                      auto live = held.lock();
                      if (live != nullptr && found == nullptr && equalLayouts(*live, layouts))
                      {
                          found = std::move(live);
                          return false;
                      }
                      return live == nullptr;
                  });
    if (found == nullptr)
    {
        found = std::make_shared<const VertexLayouts>(std::move(layouts));
        known.push_back(found);
    }
    return found;
}

core::Result<Mesh> Mesh::share(const std::string &name) const
{
    if (!valid() || instanced())
    {
        return makeError(ErrorCode::kInvalidArgument, "Mesh::share: the mesh is empty or has instances (" + name + ")");
    }
    Mesh out;
    out.device_ = device_;
    out.vertexBuffer_ = vertexBuffer_;
    out.indexBuffer_ = indexBuffer_;
    out.lightmapUvBuffer_ = lightmapUvBuffer_;
    out.vertexOwner_ = vertexOwner_;
    out.firstVertex_ = firstVertex_;
    out.vertexBytes_ = vertexBytes_;
    out.layouts_ = layouts_;
    out.indexCount_ = indexCount_;
    out.vertexRevision_ = vertexRevision_;
    out.localBounds_ = localBounds_;
    // `deformedBounds_` reste inconnue : la suite d'un calcul des sommets n'est dite qu'à l'original.
    out.staticVertices_ = staticVertices_;
    out.localArea_ = localArea_;
    if (auto r = out.createModelBlock(name); !r)
    {
        return std::unexpected(r.error());
    }
    return out;
}

void Mesh::setVertexSource(std::shared_ptr<GpuBuffer> vertices, std::uint32_t firstVertex, std::shared_ptr<const void> owner) noexcept
{
    vertexBuffer_ = std::move(vertices);
    firstVertex_ = firstVertex;
    // Tenue par une poignée à ce maillage et à ses copies (`share`) : son nombre dit si la place est partagée entre maillages.
    vertexOwner_ = owner != nullptr ? std::make_shared<const std::shared_ptr<const void>>(std::move(owner)) : nullptr;
    staticVertices_ = false;
    deformedBounds_ = Aabb::empty();
    ++vertexRevision_;
}

const std::shared_ptr<const VertexLayouts> &Mesh::noLayouts()
{
    static const std::shared_ptr<const VertexLayouts> kNone = std::make_shared<const VertexLayouts>();
    return kNone;
}

bool sameVertexLayouts(const std::shared_ptr<const VertexLayouts> &layouts, const Mesh &mesh) noexcept
{
    if (layouts == mesh.layouts())
    {
        return true;
    }
    return layouts != nullptr && equalLayouts(*layouts, *mesh.layouts());
}

bool equalLayouts(const VertexLayouts &x, const VertexLayouts &y) noexcept
{
    return std::ranges::equal(x.buffers, y.buffers, [](const rhi::VertexBufferLayout &a, const rhi::VertexBufferLayout &b)
                              { return a.binding == b.binding && a.stride == b.stride && a.stepRate == b.stepRate; }) &&
           std::ranges::equal(
               x.attributes, y.attributes, [](const rhi::VertexAttribute &a, const rhi::VertexAttribute &b)
               { return a.location == b.location && a.binding == b.binding && a.format == b.format && a.offset == b.offset; });
}

rhi::VertexBufferLayout Mesh::lightmapUvLayout() noexcept
{
    return {.binding = kLightmapUvBinding, .stride = 2 * sizeof(float), .stepRate = rhi::VertexStepRate::kVertex};
}

rhi::VertexAttribute Mesh::lightmapUvAttribute() noexcept
{
    return {.location = kLightmapUvLocation, .binding = kLightmapUvBinding, .format = rhi::VertexFormat::kFloat2, .offset = 0};
}

glm::mat4 Mesh::modelMatrix() const
{
    if (hasMatrix_)
    {
        return matrix_;
    }
    glm::mat4 model(1.0f);
    model = glm::translate(model, position_);
    model = glm::rotate(model, glm::radians(rotation_.x), glm::vec3(1.0f, 0.0f, 0.0f));
    model = glm::rotate(model, glm::radians(rotation_.y), glm::vec3(0.0f, 1.0f, 0.0f));
    model = glm::rotate(model, glm::radians(rotation_.z), glm::vec3(0.0f, 0.0f, 1.0f));
    return glm::scale(model, scale_);
}

core::Result<> Mesh::uploadTransform(const glm::vec3 &origin, const TransformHistory &history)
{
    if (!valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "Mesh::uploadTransform: empty mesh");
    }
    if (auto r = prepareTransform(origin, history); !r)
    {
        return r;
    }
    if (!bufferStale_)
    {
        return {};
    }
    if (auto r = modelBuffer_.update(0, std::span<const std::byte>(modelBlock_)); !r) // une vue sur tout le bloc, pas sur une matrice
    {
        return r;
    }
    bufferStale_ = false;
    return {};
}

core::Result<> Mesh::prepareTransform(const glm::vec3 &origin, const TransformHistory &history)
{
    if (!valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "Mesh::prepareTransform: empty mesh");
    }
    // REN-21 : modèle de l'image précédente (vecteurs de mouvement). Sans historique demandé, il égale le modèle courant et rien
    // ne change pour l'appelant : un maillage immobile n'est renvoyé que si l'origine ou la transformation change.
    bool tracked = false;
    glm::mat4 world = modelMatrix();
    mirrored_ = glm::determinant(glm::mat3(world)) < 0.0f;
    TransformTrack &slot = history_[historySlot_];
    if (history.frame != 0)
    {
        // Le modèle suivi n'est « précédent » que pour l'image qui suit directement : après une interruption du suivi (maillage
        // non dessiné, AOV de mouvement retiré), le dernier vu est périmé et le modèle courant sert de repli (aucun mouvement).
        // Nouvelle image : le « précédent » change même si l'objet est immobile.
        tracked = slot.advance(world, history.frame);
        tracked = tracked || slot.previousWorld != uploadedPreviousWorld_ || history.previousOrigin != uploadedPreviousOrigin_;
    }
    const bool withHistory = history.frame != 0; // le bloc écrit avec historique a un prevModel distinct : à réécrire sans
    if (!transformDirty_ && origin == uploadedOrigin_ && !tracked && withHistory == uploadedWithHistory_)
    {
        return {};
    }
    // Les normales se transforment par l'inverse transposée de la partie 3x3 (juste aussi avec une échelle non uniforme) ; calculée
    // une fois par objet ici plutôt qu'à chaque sommet. Matrice non inversible (échelle nulle) : identité, la normale est inutile.
    ModelBlock block{world, glm::mat4(1.0f), world,
                     glm::uvec4(objectId_, (receivesShadows_ ? 0u : kNoReceiveBit) | surfaceBits_ | (lightmapPage_ << kLightmapPageShift),
                                glowPacked_[0], glowPacked_[1]),
                     lightmapScaleOffset_};
    block.model[3] -= glm::vec4(origin, 0.0f); // translation relative à `origin` (0 : repère monde)
    block.prevModel = block.model;
    if (history.frame != 0)
    {
        block.prevModel = slot.previousWorld;
        block.prevModel[3] -= glm::vec4(history.previousOrigin, 0.0f);
    }
    const glm::mat3 linear(block.model);
    if (glm::determinant(linear) != 0.0f)
    {
        block.normalMatrix = glm::mat4(glm::transpose(glm::inverse(linear)));
    }
    std::memcpy(modelBlock_.data(), &block, sizeof block);
    bufferStale_ = true;
    transformDirty_ = false;
    uploadedOrigin_ = origin;
    uploadedWithHistory_ = withHistory;
    uploadedPreviousWorld_ = history.frame != 0 ? slot.previousWorld : world;
    uploadedPreviousOrigin_ = history.previousOrigin;
    return {};
}

void Mesh::setLightmap(std::uint32_t page, const glm::vec4 &scaleOffset) noexcept
{
    const bool finite =
        std::isfinite(scaleOffset.x) && std::isfinite(scaleOffset.y) && std::isfinite(scaleOffset.z) && std::isfinite(scaleOffset.w);
    if (page >= kMaxLightmapPages || !finite)
    {
        clearLightmap();
        return;
    }
    if (lightmapPage_ != page + 1 || lightmapScaleOffset_ != scaleOffset)
    {
        lightmapPage_ = page + 1;
        lightmapScaleOffset_ = scaleOffset;
        transformDirty_ = true; // la lightmap voyage dans le bloc du modèle
    }
}

void Mesh::clearLightmap() noexcept
{
    if (lightmapPage_ != 0)
    {
        lightmapPage_ = 0;
        lightmapScaleOffset_ = glm::vec4(1.0f, 1.0f, 0.0f, 0.0f);
        transformDirty_ = true;
    }
}

void Mesh::setHistorySlot(std::uint32_t slot)
{
    if (slot >= history_.size())
    {
        history_.resize(std::size_t{slot} + 1);
    }
    historySlot_ = slot;
}

core::Result<> Mesh::setTextures(std::span<const TextureBinding> textures)
{
    if (device_ == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "Mesh::setTextures: empty mesh");
    }
    rhi::BindGroupHandle fresh;
    if (!textures.empty())
    {
        rhi::BindGroupDesc bg;
        for (std::size_t i = 0; i < textures.size(); ++i)
        {
            bg.entries.push_back({.binding = static_cast<std::uint32_t>(i),
                                  .type = rhi::BindingType::kSampledTexture,
                                  .texture = textures[i].texture,
                                  .sampler = textures[i].sampler});
        }
        bg.debugName = "mesh.textures";
        auto group = device_->createBindGroup(bg);
        if (!group)
        {
            return std::unexpected(group.error());
        }
        fresh = *group;
    }
    if (ownsTextureGroup_)
    {
        device_->destroy(textureGroup_);
    }
    textureGroup_ = fresh;
    ownsTextureGroup_ = true;
    return {};
}

void Mesh::setMaterialGroup(rhi::BindGroupHandle group) noexcept
{
    if (device_ != nullptr && ownsTextureGroup_)
    {
        device_->destroy(textureGroup_);
    }
    textureGroup_ = group;
    ownsTextureGroup_ = false;
}

core::Result<> Mesh::updateVertices(std::span<const float> data, std::size_t offsetFloats)
{
    if (!valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "Mesh::updateVertices: empty mesh");
    }
    // Décalage vérifié AVANT la conversion en octets (une multiplication qui déborde reviendrait au début du tampon).
    const std::uint64_t floats = vertexBytes_ / sizeof(float);
    if (offsetFloats > floats || data.size() > floats - offsetFloats)
    {
        return makeError(ErrorCode::kOutOfRange, "Mesh::updateVertices: offset beyond the vertex buffer");
    }
    const std::uint64_t stride = layouts_->buffers.front().stride;
    if (vertexOwner_ != nullptr ? vertexOwner_.use_count() > 1 : vertexBuffer_.use_count() > 1)
    {
        // Sommets partagés (`share`), tampon entier ou place dans un tampon commun : ce maillage reçoit d'abord les siens, les autres
        // gardent les leurs.
        auto bytes = vertexBuffer_->read(std::uint64_t{firstVertex_} * stride, vertexBytes_);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        rhi::BufferDesc desc = vertexBuffer_->desc();
        desc.size = vertexBytes_;
        auto own = GpuBuffer::create(*device_, desc, *bytes);
        if (!own)
        {
            return std::unexpected(own.error());
        }
        vertexBuffer_ = std::make_shared<GpuBuffer>(std::move(*own));
        firstVertex_ = 0;
        vertexOwner_.reset(); // la place reste à l'autre maillage
    }
    staticVertices_ = false;
    deformedBounds_ = Aabb::empty();
    const std::uint64_t first = std::uint64_t{firstVertex_} * stride;
    auto written = vertexBuffer_->update(first + offsetFloats * sizeof(float), std::as_bytes(data));
    vertexRevision_ += written ? 1u : 0u;
    return written;
}

core::Result<> Mesh::updateInstances(std::span<const float> data, std::size_t offsetFloats)
{
    if (!instanceBuffer_.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "Mesh::updateInstances: the mesh has no instance data");
    }
    if (offsetFloats > instanceBuffer_.size() / sizeof(float))
    {
        return makeError(ErrorCode::kOutOfRange, "Mesh::updateInstances: offset beyond the instance buffer");
    }
    return instanceBuffer_.update(offsetFloats * sizeof(float), std::as_bytes(data));
}

void Mesh::setGlow(const glm::vec4 &glow) noexcept
{
    const auto clean = [](float v) { return std::isfinite(v) && v > 0.0f ? std::min(v, 65504.0f) : 0.0f; };
    const glm::vec4 kept(clean(glow.r), clean(glow.g), clean(glow.b), clean(glow.a));
    if (kept == glow_)
        return;
    glow_ = kept;
    glowPacked_ = {glm::packHalf2x16(glm::vec2(kept.r, kept.g)), glm::packHalf2x16(glm::vec2(kept.b, kept.a))};
    transformDirty_ = true; // la lueur voyage dans le bloc du modèle
}

void Mesh::setSurface(float roughness, float metallic) noexcept
{
    const auto quantize = [](float v)
    { return static_cast<std::uint32_t>(std::lround(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 1.0f) * 255.0f)); };
    const std::uint32_t bits = kSurfaceBit | (quantize(roughness) << 8) | (quantize(metallic) << 16);
    if (bits != surfaceBits_)
    {
        surfaceBits_ = bits;
        transformDirty_ = true; // voyage dans le bloc du modèle
    }
}

void Mesh::clearSurface() noexcept
{
    if (surfaceBits_ != 0)
    {
        surfaceBits_ = 0;
        transformDirty_ = true;
    }
}

glm::vec2 Mesh::surface() const noexcept
{
    if (surfaceBits_ == 0)
    {
        return {0.5f, 0.0f};
    }
    return {static_cast<float>((surfaceBits_ >> 8) & 255u) / 255.0f, static_cast<float>((surfaceBits_ >> 16) & 255u) / 255.0f};
}

void Mesh::reset() noexcept
{
    if (device_ != nullptr)
    {
        device_->destroy(modelGroup_);
        if (ownsTextureGroup_)
        {
            device_->destroy(textureGroup_);
        }
    }
    vertexBuffer_.reset();
    vertexOwner_.reset();
    firstVertex_ = 0;
    vertexBytes_ = 0;
    indexBuffer_.reset();
    instanceBuffer_.reset();
    lightmapUvBuffer_.reset();
    modelBuffer_.reset();
    modelGroup_ = {};
    textureGroup_ = {};
    ownsTextureGroup_ = true;
    layouts_ = noLayouts();
    instanceSizes_.clear();
    indexCount_ = 0;
    instanceCount_ = 1;
    program_.reset();
    instancedProgram_.reset();
    lightmapProgram_.reset();
    localBounds_ = Aabb::empty();
    deformedBounds_ = Aabb::empty();
    staticVertices_ = true;
    localArea_ = 0.0f;
    material_.reset();
    pushConstants_.clear();
    device_ = nullptr;
}

void Mesh::setMaterial(std::shared_ptr<PbrMaterial> material)
{
    material_ = std::move(material);
    if (material_ != nullptr)
    {
        cull_ = material_->doubleSided() ? rhi::CullMode::kNone : rhi::CullMode::kBack; // A75.15 : contenu glTF
        aovMaterial_.blend = material_->blend();
    }
}

rhi::BindGroupHandle Mesh::textureGroup() const noexcept { return material_ != nullptr ? material_->group() : textureGroup_; }

void Mesh::swap(Mesh &other) noexcept
{
    std::swap(device_, other.device_);
    std::swap(vertexBuffer_, other.vertexBuffer_);
    std::swap(vertexOwner_, other.vertexOwner_);
    std::swap(firstVertex_, other.firstVertex_);
    std::swap(vertexBytes_, other.vertexBytes_);
    std::swap(vertexRevision_, other.vertexRevision_);
    std::swap(indexBuffer_, other.indexBuffer_);
    std::swap(instanceBuffer_, other.instanceBuffer_);
    std::swap(lightmapUvBuffer_, other.lightmapUvBuffer_);
    std::swap(modelBuffer_, other.modelBuffer_);
    std::swap(modelGroup_, other.modelGroup_);
    std::swap(textureGroup_, other.textureGroup_);
    std::swap(ownsTextureGroup_, other.ownsTextureGroup_);
    std::swap(layouts_, other.layouts_);
    std::swap(instanceSizes_, other.instanceSizes_);
    std::swap(indexCount_, other.indexCount_);
    std::swap(instanceCount_, other.instanceCount_);
    std::swap(program_, other.program_);
    std::swap(instancedProgram_, other.instancedProgram_);
    std::swap(lightmapProgram_, other.lightmapProgram_);
    std::swap(localBounds_, other.localBounds_);
    std::swap(deformedBounds_, other.deformedBounds_);
    std::swap(staticVertices_, other.staticVertices_);
    std::swap(localArea_, other.localArea_);
    std::swap(material_, other.material_);
    std::swap(pushConstants_, other.pushConstants_);
    std::swap(position_, other.position_);
    std::swap(rotation_, other.rotation_);
    std::swap(scale_, other.scale_);
    std::swap(matrix_, other.matrix_);
    std::swap(hasMatrix_, other.hasMatrix_);
    std::swap(cull_, other.cull_);
    std::swap(mirrored_, other.mirrored_);
    std::swap(transformDirty_, other.transformDirty_);
    std::swap(bufferStale_, other.bufferStale_);
    std::swap(uploadedOrigin_, other.uploadedOrigin_); // va avec modelBuffer_ : l'origine des matrices déjà envoyées
    std::swap(uploadedWithHistory_, other.uploadedWithHistory_);
    std::swap(uploadedPreviousWorld_, other.uploadedPreviousWorld_);
    std::swap(uploadedPreviousOrigin_, other.uploadedPreviousOrigin_);
    std::swap(history_, other.history_);
    std::swap(historySlot_, other.historySlot_);
    std::swap(objectId_, other.objectId_);
    std::swap(receivesShadows_, other.receivesShadows_);
    std::swap(glow_, other.glow_);
    std::swap(glowPacked_, other.glowPacked_);
    std::swap(surfaceBits_, other.surfaceBits_);
    std::swap(lightmapPage_, other.lightmapPage_);
    std::swap(lightmapScaleOffset_, other.lightmapScaleOffset_);
    std::swap(aovMaterial_, other.aovMaterial_);
    std::swap(modelBlock_, other.modelBlock_);
}

} // namespace orosmo::renderer
