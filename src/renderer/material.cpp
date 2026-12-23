#include "orosmo/renderer/material.hpp"

#include "orosmo/core/log.hpp"
#include "orosmo/renderer/shadow_feature.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

// Bloc MaterialBlock de shaders/rhi/mesh_pbr.frag (std140).
struct ParamsBlock
{
    glm::vec4 baseColorFactor;
    glm::vec4 emissive;
    glm::vec4 params; // métal, rugosité, échelle de normale, force d'occlusion
    glm::vec4 alpha;  // x : seuil
    glm::uvec4 flags; // x : combinaison de variante
    // M10 bis L8 (après les 80 octets d'avant, inchangés)
    glm::vec4 clearcoat; // facteur, rugosité, échelle de la normale du vernis
    glm::vec4 sheen;     // couleur, rugosité
    glm::vec4 parallax;  // profondeur, couches de face, couches en vue rasante
    // M10 bis L9 (après les 128 octets de L8, inchangés ; déclarés par la seule variante transmissive)
    glm::vec4 transmission; // facteur, ior, épaisseur, distance d'atténuation (0 : infinie)
    glm::vec4 attenuation;  // couleur d'atténuation (linéaire)
};
static_assert(offsetof(ParamsBlock, emissive) == 16 && offsetof(ParamsBlock, params) == 32);
static_assert(offsetof(ParamsBlock, alpha) == 48 && offsetof(ParamsBlock, flags) == 64);
static_assert(offsetof(ParamsBlock, clearcoat) == 80 && offsetof(ParamsBlock, sheen) == 96 && offsetof(ParamsBlock, parallax) == 112);
static_assert(offsetof(ParamsBlock, transmission) == 128 && offsetof(ParamsBlock, attenuation) == 144);
static_assert(sizeof(ParamsBlock) == PbrMaterial::kParamsBlockSize);

ParamsBlock packParams(const PbrParams &p, std::uint32_t features)
{
    ParamsBlock block{};
    block.baseColorFactor = p.baseColorFactor;
    block.emissive = glm::vec4(p.emissive, 0.0f);
    block.params = glm::vec4(p.metallic, p.roughness, p.normalScale, p.occlusionStrength);
    block.alpha = glm::vec4(p.alphaCutoff, 0.0f, 0.0f, 0.0f);
    block.flags = glm::uvec4(features, 0u, 0u, 0u);
    block.clearcoat = glm::vec4(p.clearcoat, p.clearcoatRoughness, p.clearcoatNormalScale, 0.0f);
    block.sheen = glm::vec4(p.sheenColor, p.sheenRoughness);
    block.parallax = glm::vec4(p.heightScale, static_cast<float>(p.parallaxMinSteps), static_cast<float>(p.parallaxMaxSteps), 0.0f);
    block.transmission = glm::vec4(p.transmission, p.ior, p.thickness, p.attenuationDistance);
    block.attenuation = glm::vec4(p.attenuationColor, 0.0f);
    return block;
}

// Réglages de la parallaxe utilisables : profondeur finie >= 0, 1 <= minSteps <= maxSteps <= 256 (bornes des fichiers d'objet).
core::Result<> checkParams(const PbrParams &p, const std::string &name)
{
    if (!std::isfinite(p.heightScale) || p.heightScale < 0.0f || p.parallaxMinSteps < 1 || p.parallaxMaxSteps < p.parallaxMinSteps ||
        p.parallaxMaxSteps > 256)
    {
        return makeError(ErrorCode::kInvalidArgument, "PbrMaterial: parallax needs a finite heightScale >= 0 and 1 <= parallaxMinSteps <= "
                                                      "parallaxMaxSteps <= 256 (" +
                                                          name + ")");
    }
    // M10 bis L9 : bornes de Khronos (KHR_materials_transmission, volume, ior).
    const glm::vec3 &c = p.attenuationColor;
    const auto unit = [](float x) { return std::isfinite(x) && x >= 0.0f && x <= 1.0f; };
    if (!unit(p.transmission) || !std::isfinite(p.ior) || p.ior < 1.0f || !std::isfinite(p.thickness) || p.thickness < 0.0f ||
        !std::isfinite(p.attenuationDistance) || p.attenuationDistance < 0.0f || !unit(c.r) || !unit(c.g) || !unit(c.b))
    {
        return makeError(ErrorCode::kInvalidArgument, "PbrMaterial: transmission needs transmission in [0, 1], ior >= 1, thickness >= 0, "
                                                      "attenuationDistance >= 0 (0: infinite) and attenuationColor in [0, 1] (" +
                                                          name + ")");
    }
    return {};
}

bool hasDefine(const std::vector<Define> &defines, std::string_view name)
{
    return std::ranges::any_of(defines, [name](const Define &d) { return d.first == name; });
}

core::Result<Texture> solid(rhi::Device &device, std::uint8_t r, std::uint8_t g, std::uint8_t b, const char *name)
{
    TextureInfo info;
    info.width = 1;
    info.height = 1;
    info.filter = FilterMode::kNearest;
    info.debugName = name;
    const std::uint8_t px[4] = {r, g, b, 255};
    return Texture::create(device, info, std::as_bytes(std::span(px)));
}

} // namespace

std::vector<Define> pbrDefines(std::uint32_t features)
{
    static constexpr std::pair<std::uint32_t, const char *> kNames[] = {
        {kPbrBaseColorMap, "OROSMO_PBR_BASE_COLOR_MAP"},
        {kPbrMetallicRoughnessMap, "OROSMO_PBR_METALLIC_ROUGHNESS_MAP"},
        {kPbrNormalMap, "OROSMO_PBR_NORMAL_MAP"},
        {kPbrOcclusionMap, "OROSMO_PBR_OCCLUSION_MAP"},
        {kPbrEmissiveMap, "OROSMO_PBR_EMISSIVE_MAP"},
        {kPbrAlphaMask, "OROSMO_PBR_ALPHA_MASK"},
        {kPbrAlphaBlend, "OROSMO_PBR_ALPHA_BLEND"},
        {kPbrDoubleSided, "OROSMO_PBR_DOUBLE_SIDED"},
        {kPbrUnlit, "OROSMO_PBR_UNLIT"},
        {kPbrShadows, "OROSMO_SHADOWS"},
        // M10 bis L8
        {kPbrClearcoat, "OROSMO_PBR_CLEARCOAT"},
        {kPbrClearcoatMap, "OROSMO_PBR_CLEARCOAT_MAP"},
        {kPbrClearcoatRoughnessMap, "OROSMO_PBR_CLEARCOAT_ROUGHNESS_MAP"},
        {kPbrClearcoatNormalMap, "OROSMO_PBR_CLEARCOAT_NORMAL_MAP"},
        {kPbrSheen, "OROSMO_PBR_SHEEN"},
        {kPbrSheenColorMap, "OROSMO_PBR_SHEEN_COLOR_MAP"},
        {kPbrSheenRoughnessMap, "OROSMO_PBR_SHEEN_ROUGHNESS_MAP"},
        {kPbrParallax, "OROSMO_PBR_PARALLAX"},
        {kPbrClearcoatRoughnessPacked, "OROSMO_PBR_CLEARCOAT_ROUGHNESS_PACKED"},
        {kPbrSheenRoughnessPacked, "OROSMO_PBR_SHEEN_ROUGHNESS_PACKED"},
        // M10 bis L9
        {kPbrTransmission, "OROSMO_PBR_TRANSMISSION"},
        {kPbrTransmissionMap, "OROSMO_PBR_TRANSMISSION_MAP"},
        {kPbrThicknessMap, "OROSMO_PBR_THICKNESS_MAP"},
    };
    std::vector<Define> out;
    for (const auto &[bit, name] : kNames)
    {
        if ((features & bit) != 0)
        {
            out.emplace_back(name, "1");
        }
    }
    return out;
}

std::uint32_t pbrSampledTextureCount(std::uint32_t f, const std::vector<Define> &extraDefines)
{
    std::uint32_t count = static_cast<std::uint32_t>(kPbrCoreMapCount);
    count += (f & kPbrShadows) != 0 || hasDefine(extraDefines, "OROSMO_SHADOWS") ? 2u : 0u; // atlas (comparaison) et profondeur
    count += hasDefine(extraDefines, "OROSMO_IBL") ? 2u : 0u;                               // cube préfiltré, table BRDF
    count += hasDefine(extraDefines, "OROSMO_GI") ? 2u : 0u;                                // visibilité, reflets
    count += hasDefine(extraDefines, "OROSMO_LIGHTMAP") ? 1u : 0u;
    const auto on = [f](std::uint32_t bit) { return (f & bit) != 0 ? 1u : 0u; };
    if ((f & kPbrClearcoat) != 0)
    {
        count += on(kPbrClearcoatMap) + on(kPbrClearcoatRoughnessMap) + on(kPbrClearcoatNormalMap);
    }
    if ((f & kPbrSheen) != 0)
    {
        count += on(kPbrSheenColorMap) + on(kPbrSheenRoughnessMap);
    }
    count += on(kPbrParallax);
    if ((f & kPbrTransmission) != 0)
    {
        // M10 bis L9 : la copie de la scène (groupe 0), puis la carte de la liaison 15 (une seule pour la transmission et l'épaisseur).
        count += 1u + ((f & (kPbrTransmissionMap | kPbrThicknessMap)) != 0 ? 1u : 0u);
    }
    return count;
}

PbrTextureFit fitPbrTextureLimit(std::uint32_t features, const std::vector<Define> &extraDefines, std::uint32_t limit)
{
    PbrTextureFit fit;
    fit.features = features;
    fit.textures = pbrSampledTextureCount(features, extraDefines);
    if (limit == 0)
    {
        return fit;
    }
    // A139 Q4 : la normale du vernis d'abord, puis la parallaxe.
    for (const std::uint32_t bit : {static_cast<std::uint32_t>(kPbrClearcoatNormalMap), static_cast<std::uint32_t>(kPbrParallax)})
    {
        if (fit.textures <= limit)
        {
            break;
        }
        const bool counted =
            bit == kPbrParallax ? (fit.features & bit) != 0 : (fit.features & bit) != 0 && (fit.features & kPbrClearcoat) != 0;
        if (counted)
        {
            fit.features &= ~bit;
            fit.removed |= bit;
            fit.textures = pbrSampledTextureCount(fit.features, extraDefines);
        }
    }
    fit.fits = fit.textures <= limit;
    return fit;
}

std::uint32_t PbrMaterialDesc::features() const noexcept
{
    std::uint32_t f = 0;
    static constexpr std::uint32_t kMapBits[kPbrCoreMapCount] = {kPbrBaseColorMap, kPbrMetallicRoughnessMap, kPbrNormalMap,
                                                                 kPbrOcclusionMap, kPbrEmissiveMap};
    for (std::size_t i = 0; i < kPbrCoreMapCount; ++i)
    {
        if (maps[i] && maps[i]->valid())
        {
            f |= kMapBits[i];
        }
    }
    const auto has = [this](PbrMap map)
    {
        const auto &m = maps[static_cast<std::size_t>(map)];
        return m && m->valid();
    };
    const auto same = [this](PbrMap a, PbrMap b) { return maps[static_cast<std::size_t>(a)] == maps[static_cast<std::size_t>(b)]; };
    if (clearcoat && !unlit)
    {
        f |= kPbrClearcoat;
        f |= has(PbrMap::kClearcoat) ? kPbrClearcoatMap : 0u;
        if (has(PbrMap::kClearcoatRoughness))
        {
            // Même texture que le facteur (canaux partagés comme glTF) : une seule liaison, rugosité lue dans G.
            f |= same(PbrMap::kClearcoat, PbrMap::kClearcoatRoughness) ? kPbrClearcoatRoughnessPacked : kPbrClearcoatRoughnessMap;
        }
        f |= has(PbrMap::kClearcoatNormal) ? kPbrClearcoatNormalMap : 0u;
    }
    if (sheen && !unlit)
    {
        f |= kPbrSheen;
        f |= has(PbrMap::kSheenColor) ? kPbrSheenColorMap : 0u;
        if (has(PbrMap::kSheenRoughness))
        {
            f |= same(PbrMap::kSheenColor, PbrMap::kSheenRoughness) ? kPbrSheenRoughnessPacked : kPbrSheenRoughnessMap;
        }
    }
    f |= has(PbrMap::kHeight) ? kPbrParallax : 0u;
    if (transmission && !unlit)
    {
        // M10 bis L9 : transmission (R) et épaisseur (G) à la liaison 15 : la même texture, ou une seule des deux. Deux textures
        // différentes : celle de la transmission est gardée (PbrMaterial::create prévient, G1162).
        f |= kPbrTransmission;
        f |= has(PbrMap::kTransmission) ? kPbrTransmissionMap : 0u;
        if (has(PbrMap::kThickness) && (!has(PbrMap::kTransmission) || same(PbrMap::kTransmission, PbrMap::kThickness)))
        {
            f |= kPbrThicknessMap;
        }
    }
    if (blend == BlendMode::kMask || blend == BlendMode::kMaskA2C)
    {
        f |= kPbrAlphaMask;
    }
    else if (blend != BlendMode::kOpaque)
    {
        f |= kPbrAlphaBlend;
    }
    if (doubleSided)
    {
        f |= kPbrDoubleSided;
    }
    if (unlit)
    {
        f |= kPbrUnlit;
    }
    return f;
}

core::Result<std::shared_ptr<PbrDefaults>> PbrDefaults::create(rhi::Device &device)
{
    auto white = solid(device, 255, 255, 255, "pbr.white");
    auto normal = solid(device, 128, 128, 255, "pbr.flatNormal");
    if (!white || !normal)
    {
        return std::unexpected(!white ? white.error() : normal.error());
    }
    auto out = std::shared_ptr<PbrDefaults>(new PbrDefaults());
    out->white_ = std::move(*white);
    out->flatNormal_ = std::move(*normal);
    return out;
}

PbrMaterial::~PbrMaterial() = default; // le groupe part avec le dernier matériau qui le partage (Resources)

core::Result<std::shared_ptr<PbrMaterial>> PbrMaterial::describe(rhi::Device &device, PbrMaterialDesc desc,
                                                                 std::shared_ptr<const PbrDefaults> defaults)
{
    if (!defaults)
    {
        return makeError(ErrorCode::kInvalidArgument, "PbrMaterial::create: no default textures (" + desc.name + ")");
    }
    auto material = std::shared_ptr<PbrMaterial>(new PbrMaterial());
    material->device_ = &device;
    material->desc_ = std::move(desc);
    material->defaults_ = std::move(defaults);
    material->features_ = material->desc_.features();
    if (auto r = checkParams(material->desc_.params, material->desc_.name); !r)
    {
        return std::unexpected(r.error());
    }
    if ((material->features_ & kPbrTransmission) != 0 && (material->features_ & kPbrThicknessMap) == 0)
    {
        const auto &maps = material->desc_.maps;
        const auto &thickness = maps[static_cast<std::size_t>(PbrMap::kThickness)];
        if (thickness && thickness->valid())
        {
            LOG_WARNING("PbrMaterial '", material->desc_.name,
                        "': the thickness map differs from the transmission map, both use binding 15: "
                        "the thickness map is ignored (thicknessFactor alone ; G1162)");
        }
    }
    return material;
}

core::Result<std::shared_ptr<PbrMaterial>> PbrMaterial::create(rhi::Device &device, PbrMaterialDesc desc,
                                                               std::shared_ptr<const PbrDefaults> defaults, const ShadowFeature *shadows)
{
    auto material = describe(device, std::move(desc), std::move(defaults));
    if (!material)
    {
        return material;
    }
    if (auto r = (*material)->createParams(); !r)
    {
        return std::unexpected(r.error());
    }
    if (auto r = (*material)->buildGroup(shadows); !r)
    {
        return std::unexpected(r.error());
    }
    return material;
}

core::Result<std::shared_ptr<PbrMaterial>> PbrMaterialPool::create(rhi::Device &device, PbrMaterialDesc desc,
                                                                   std::shared_ptr<const PbrDefaults> defaults,
                                                                   const ShadowFeature *shadows)
{
    auto described = PbrMaterial::describe(device, std::move(desc), std::move(defaults));
    if (!described)
    {
        return described;
    }
    PbrMaterial &material = **described;
    const ParamsBlock block = packParams(material.desc_.params, material.features_);
    const std::vector<rhi::BindGroupEntry> entries = material.bindings(shadows);
    std::erase_if(held_, [](const auto &resources) { return resources.expired(); });
    for (const auto &held : held_)
    {
        const auto resources = held.lock();
        // Les liaisons disent les textures et l'atlas d'ombres d'aujourd'hui : une carte rechargée ou un nouvel atlas en ont d'autres.
        if (resources != nullptr && &resources->device == &device && std::memcmp(resources->block.data(), &block, sizeof block) == 0 &&
            resources->entries == entries)
        {
            resources->shared = true;
            material.resources_ = resources;
            material.shadows_ = shadows;
            material.features_ |= shadows != nullptr ? static_cast<std::uint32_t>(kPbrShadows) : 0u;
            return described;
        }
    }
    if (auto r = material.createParams(); !r)
    {
        return std::unexpected(r.error());
    }
    if (auto r = material.buildGroup(shadows); !r)
    {
        return std::unexpected(r.error());
    }
    held_.push_back(material.resources_);
    return described;
}

core::Result<> PbrMaterial::createParams()
{
    const ParamsBlock block = packParams(desc_.params, features_);
    rhi::BufferDesc bd;
    bd.size = sizeof(ParamsBlock);
    bd.usage = rhi::BufferUsage::kUniform | rhi::BufferUsage::kCopyDst;
    bd.debugName = desc_.name + ".params";
    auto buffer = GpuBuffer::create(*device_, bd, std::as_bytes(std::span(&block, 1)));
    if (!buffer)
    {
        return std::unexpected(buffer.error());
    }
    auto resources = std::make_shared<Resources>(*device_);
    resources->params = std::move(*buffer);
    std::memcpy(resources->block.data(), &block, sizeof block);
    resources_ = std::move(resources);
    return {};
}

std::vector<rhi::BindGroupEntry> PbrMaterial::bindings(const ShadowFeature *shadows) const
{
    rhi::BindGroupDesc desc;
    for (std::size_t i = 0; i < kPbrCoreMapCount; ++i)
    {
        const Texture *texture = desc_.maps[i] && desc_.maps[i]->valid()          ? desc_.maps[i].get()
                                 : i == static_cast<std::size_t>(PbrMap::kNormal) ? &defaults_->flatNormal()
                                                                                  : &defaults_->white();
        desc.entries.push_back({.binding = static_cast<std::uint32_t>(i),
                                .type = rhi::BindingType::kSampledTexture,
                                .texture = texture->handle(),
                                .sampler = texture->sampler()});
    }
    // M10 bis L8 : cartes des extensions, liées seulement si données (aucune entrée de plus pour un matériau sans extension).
    // M10 bis L9 : la liaison 15 reçoit la carte que la variante lit (transmission, sinon épaisseur), une seule fois.
    const std::size_t transmissionMap = static_cast<std::size_t>(PbrMap::kTransmission);
    const std::size_t thicknessMap = static_cast<std::size_t>(PbrMap::kThickness);
    for (std::size_t i = kPbrCoreMapCount; i < kPbrMapCount; ++i)
    {
        if (i == transmissionMap || i == thicknessMap)
        {
            const bool wanted = i == transmissionMap ? (features_ & kPbrTransmissionMap) != 0
                                                     : (features_ & kPbrThicknessMap) != 0 && (features_ & kPbrTransmissionMap) == 0;
            if (!wanted)
            {
                continue;
            }
        }
        if (const auto &texture = desc_.maps[i]; texture && texture->valid())
        {
            desc.entries.push_back({.binding = pbrMapBinding(static_cast<PbrMap>(i)),
                                    .type = rhi::BindingType::kSampledTexture,
                                    .texture = texture->handle(),
                                    .sampler = texture->sampler()});
        }
    }
    if (shadows != nullptr)
    {
        shadows->appendReceiverBindings(desc);
    }
    return std::move(desc.entries);
}

core::Result<> PbrMaterial::buildGroup(const ShadowFeature *shadows)
{
    const std::shared_ptr<Resources> before = resources_;
    if (resources_.use_count() > 2) // partagé avec d'autres matériaux (`before` compris) : le sien d'abord
    {
        if (auto r = createParams(); !r)
        {
            return r;
        }
    }
    rhi::BindGroupDesc desc;
    desc.debugName = desc_.name;
    desc.entries = bindings(shadows);
    std::vector<rhi::BindGroupEntry> entries = desc.entries;
    desc.entries.push_back({.binding = kPbrParamsBinding,
                            .type = rhi::BindingType::kUniformBuffer,
                            .buffer = resources_->params.handle(),
                            .size = sizeof(ParamsBlock)});
    auto group = device_->createBindGroup(desc);
    if (!group)
    {
        resources_ = before; // échec : l'ancien groupe reste
        return std::unexpected(group.error());
    }
    device_->destroy(resources_->group);
    resources_->group = *group;
    resources_->entries = std::move(entries);
    shadows_ = shadows;
    features_ = (features_ & ~kPbrShadows) | (shadows != nullptr ? kPbrShadows : 0u);
    return {};
}

core::Result<> PbrMaterial::rebuild(const ShadowFeature *shadows) { return buildGroup(shadows); }

core::Result<> PbrMaterial::setParams(const PbrParams &params)
{
    if (auto r = checkParams(params, desc_.name); !r)
    {
        return r;
    }
    if (resources_->shared)
    {
        // Partagé avec les copies, ou l'a été : les siens d'abord, avec les nouvelles valeurs (leur groupe et leurs valeurs ne changent
        // pas).
        const PbrParams before = std::exchange(desc_.params, params);
        const std::shared_ptr<Resources> shared = resources_;
        auto own = createParams();
        if (own)
        {
            own = buildGroup(shadows_);
        }
        if (!own)
        {
            desc_.params = before;
            resources_ = shared;
        }
        return own;
    }
    const ParamsBlock block = packParams(params, features_);
    if (auto r = resources_->params.update(0, std::as_bytes(std::span(&block, 1))); !r)
    {
        return r;
    }
    std::memcpy(resources_->block.data(), &block, sizeof block);
    desc_.params = params;
    return {};
}

core::Result<std::shared_ptr<PbrMaterial>> PbrMaterial::instantiate(const PbrParams &params, std::string name) const
{
    PbrMaterialDesc desc = desc_;
    desc.params = params;
    desc.name = name.empty() ? desc_.name + ".instance" : std::move(name);
    return create(*device_, std::move(desc), defaults_, shadows_);
}

std::uint32_t PbrShaderCache::sampledTextureLimit() const noexcept
{
    return limitOverride_ != 0 ? limitOverride_ : library_->device().capabilities().maxSampledTexturesPerStage;
}

core::Result<std::shared_ptr<ShaderProgram>> PbrShaderCache::program(std::uint32_t features, const std::vector<Define> &extraDefines)
{
    auto key = std::make_pair(features, extraDefines);
    if (auto it = programs_.find(key); it != programs_.end())
    {
        return it->second;
    }
    // M10 bis L8 (A139 Q4) : au-delà de la limite de l'étage, la normale du vernis puis la parallaxe sont retirées de la variante.
    const std::uint32_t limit = sampledTextureLimit();
    const PbrTextureFit fit = fitPbrTextureLimit(features, extraDefines, limit);
    if ((fit.removed != 0 || !fit.fits) && !warnedTextureLimit_)
    {
        warnedTextureLimit_ = true;
        LOG_WARNING("PBR material: ", pbrSampledTextureCount(features, extraDefines), " sampled textures for ", limit,
                    " allowed per fragment stage (Capabilities::maxSampledTexturesPerStage)",
                    (fit.removed & kPbrClearcoatNormalMap) != 0 ? "; drawn without its clearcoat normal map" : "",
                    (fit.removed & kPbrParallax) != 0 ? "; drawn without parallax" : "", fit.fits ? "" : "; still over the limit",
                    " (warned once)");
    }
    std::vector<Define> defines = pbrDefines(fit.features);
    defines.insert(defines.end(), extraDefines.begin(), extraDefines.end());
    auto program = library_->loadGraphics(shaderDirectory_ / "mesh_pbr.vert", shaderDirectory_ / "mesh_pbr.frag", defines);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    programs_.emplace(std::move(key), *program);
    return *program;
}

} // namespace orosmo::renderer
