// M10 L7c-6 (REN-16, A138) : rendu des lightmaps cuites (lightmap_feature.hpp). Tout passe par le RHI (règle 4).
// Tests : tests/renderer/lightmap_render_tests.cpp (suite « renderer/lightmap/gpu », Vulkan et OpenGL).
#include "orosmo/renderer/lightmap_feature.hpp"

#include <orosmo/core/log.hpp>

#include <string>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

static_assert(Mesh::kMaxLightmapPages == kMaxLightmapPages, "l'index de page du bloc du modèle couvre toutes les pages");
static_assert(kLightmapBinding >= RenderGraphBuilder::kFirstFeatureFrameBinding && kLightmapBinding < rhi::kBindingsPerGroup);

std::vector<Define> lightmapDefines() { return {{"OROSMO_LIGHTMAP", "1"}}; }

core::Result<std::unique_ptr<LightmapFeature>> LightmapFeature::create(rhi::Device &device)
{
    std::unique_ptr<LightmapFeature> feature(new LightmapFeature(device));
    rhi::SamplerDesc sampler;
    sampler.mipFilter = std::nullopt; // pas de mipmaps : les bords dilatés ne couvrent que le filtre bilinéaire (G1059)
    sampler.addressU = sampler.addressV = sampler.addressW = rhi::AddressMode::kClampToEdge;
    sampler.debugName = "lightmap.linear";
    auto created = device.createSampler(sampler);
    if (!created)
    {
        return std::unexpected(created.error());
    }
    feature->sampler_ = *created;
    return feature;
}

LightmapFeature::~LightmapFeature()
{
    device_.destroy(texture_);
    device_.destroy(sampler_);
}

std::vector<Define> LightmapFeature::lightmapShaderDefines() const { return active() ? lightmapDefines() : std::vector<Define>{}; }

core::Result<> LightmapFeature::declarePasses(RenderGraphBuilder &builder)
{
    if (!active())
    {
        return {};
    }
    return builder.addFrameBinding(
        {.binding = kLightmapBinding, .type = rhi::BindingType::kSampledTexture, .texture = texture_, .sampler = sampler_});
}

std::optional<std::uint64_t> LightmapFeature::passSignature() const
{
    // Ce que `declarePasses` déclare : la liaison (ou rien) et sa texture.
    return mixPassSignature(mixPassSignature(0x4c4d4150u, std::uint64_t{active() ? 1u : 0u}), texture_);
}

bool lightmapPagesFit(const LightmapData &data, const rhi::Capabilities &caps) noexcept
{
    return data.pageSize <= caps.maxTextureSize && data.pageCount <= kMaxLightmapPages;
}

core::Result<> LightmapFeature::setData(const LightmapData &data)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "LightmapFeature::setData: inconsistent lightmaps");
    }
    if (!lightmapPagesFit(data, device_.capabilities()))
    {
        return makeError(ErrorCode::kUnsupported, "LightmapFeature::setData: lightmap pages of " + std::to_string(data.pageSize) +
                                                      " texels exceed this GPU's maxTextureSize (" +
                                                      std::to_string(device_.capabilities().maxTextureSize) + ")");
    }
    rhi::TextureDesc desc;
    desc.dimension = rhi::TextureDimension::k2DArray;
    desc.format = rhi::Format::kRGBA16Float;
    desc.size = {data.pageSize, data.pageSize, 1};
    desc.mipLevels = 1;
    desc.layers = data.pageCount;
    desc.usage = rhi::TextureUsage::kSampled | rhi::TextureUsage::kCopyDst;
    desc.debugName = "lightmap.pages";
    auto texture = device_.createTexture(desc);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    for (std::uint32_t page = 0; page < data.pageCount; ++page)
    {
        // Ligne 0 de la page = v nul : envoyée telle quelle (la première ligne envoyée est lue à v = 0 sur tous les backends).
        if (auto sent =
                device_.updateTexture(*texture, {.layer = page, .size = {data.pageSize, data.pageSize, 1}}, std::as_bytes(data.page(page)));
            !sent)
        {
            device_.destroy(*texture);
            return sent;
        }
    }
    device_.destroy(texture_); // destruction différée par le RHI : une image en vol a pu la lier
    texture_ = *texture;
    pageSize_ = data.pageSize;
    pageCount_ = data.pageCount;
    objects_ = data.objects;
    return {};
}

void LightmapFeature::clear() noexcept
{
    device_.destroy(texture_);
    texture_ = {};
    pageSize_ = 0;
    pageCount_ = 0;
    objects_.clear();
}

bool LightmapFeature::assign(Mesh &mesh, std::uint32_t object) const noexcept
{
    if (!hasData() || object >= objects_.size() || !mesh.hasLightmapUvs())
    {
        mesh.clearLightmap();
        return false;
    }
    mesh.setLightmap(objects_[object].page, objects_[object].scaleOffset);
    return mesh.hasLightmap();
}

void LightmapFeature::warnMismatch(const std::string &why)
{
    if (mismatchWarned_)
    {
        return;
    }
    mismatchWarned_ = true;
    LOG_WARNING("Lightmaps: the baked lightmaps were made for another scene (", why,
                "); they are not used and the static objects read the light probes instead. Bake the lighting again (orosmo bake, "
                "or --bake-lighting) after changing the scene or its assets.");
}

core::Result<bool> applyLightmaps(LightmapFeature &feature, LightManager *lights, const LightmapData &data,
                                  const LightmapSceneFingerprint &scene, float tolerance)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "applyLightmaps: inconsistent lightmaps");
    }
    if (const std::string why = lightmapFingerprintMismatch(data.fingerprint, scene, tolerance); !why.empty())
    {
        feature.clear();
        feature.warnMismatch(why);
        return false;
    }
    if (!lightmapPagesFit(data, feature.capabilities()))
    {
        feature.clear();
        LOG_WARNING("Lightmaps: pages of ", data.pageSize, " texels exceed this GPU's maxTextureSize (",
                    feature.capabilities().maxTextureSize,
                    "); they are not used and the static objects read the light probes instead. Bake with a smaller maxAtlasSize.");
        return false;
    }
    if (auto set = feature.setData(data); !set)
    {
        return std::unexpected(set.error());
    }
    if (lights != nullptr)
    {
        lights->setBakedLighting(BakedLightingState::kLoaded);
    }
    return true;
}

} // namespace orosmo::renderer
