// M10 L6 (REN-15) : éclairage global dynamique par sondes (GiFeature). Captures en raster (gi_capture.vert/frag, gi_sky.vert/frag),
// projection en compute (gi_project.comp), préfiltrage des sondes de reflet en compute (gi_reflection_filter.comp). Références
// CPU des conventions et des formules : probe_volume.cpp (tests/renderer/probe_volume_tests.cpp, tests/renderer/gi_tests.cpp).
#include "orosmo/renderer/gi_feature.hpp"

#include "orosmo/renderer/half_lighting.hpp"
#include "orosmo/renderer/ibl.hpp"
#include "orosmo/renderer/mesh.hpp"

#include <orosmo/core/log.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <numeric>
#include <span>
#include <string>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{
template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }

constexpr rhi::Format kCaptureFormat = rhi::Format::kRGBA16Float;
constexpr rhi::Format kCaptureDepthFormat = rhi::Format::kD32Float;
constexpr std::uint32_t kFilterWorkgroup = 8;                                          // local_size de gi_reflection_filter.comp
constexpr std::uint32_t kProjectTasks = kGiVisibilityTexels * kGiVisibilityTexels + 5; // gi_project.comp : visibilité, harmoniques
constexpr std::uint64_t kProbeBytes = 9 * sizeof(glm::vec4);
// M10 bis L12 : captures demandées (kOnChange) à une sonde de cascade entrée par défilement (ses voisines sont convergées ; la
// première capture est sans hystérésis, la seconde reprend le rebond des nouvelles voisines).
constexpr std::uint32_t kScrolledProbePasses = 2;
constexpr std::uint16_t kNoFade = 0xFFFF; // fades_ : sonde sans valeur d'avant à fondre (G1330)
// Images entre deux captures de reflet quand seule la grille avance (G1332) : elle change peu à la fois, un changement de la scène
// n'attend pas.
constexpr std::uint32_t kReflectionDriftFrames = 8;

// Variantes de capture (bits) : sommets, puis groupe 1 du dessin, puis IBL.
constexpr std::uint32_t kVariantUv = 1u << 0;
constexpr std::uint32_t kVariantColor4 = 1u << 1;
constexpr std::uint32_t kVariantAlbedoMap = 1u << 2;
constexpr std::uint32_t kVariantPbr = 1u << 3;
constexpr std::uint32_t kVariantShadows = 1u << 4;
constexpr std::uint32_t kVariantIbl = 1u << 5;
constexpr std::uint32_t kVariantTangent = 1u << 6;
constexpr std::uint32_t kVariantTable = 1u << 7; // G1481
constexpr std::uint32_t kRowBinding = 3;         // G1481 : numéro de ligne par instance (`drawRow` de gi_capture.vert)
constexpr std::uint32_t kRowLocation = 12;
constexpr std::uint32_t kAllFaces = (1u << kCaptureFaces) - 1;

// Push constants de gi_capture.vert/frag (std430).
struct CapturePush
{
    glm::mat4 viewProj;
    glm::vec4 probe;
};
static_assert(sizeof(CapturePush) == 80);

// ProjectBlock de gi_project.comp (std140).
struct ProjectBlock
{
    glm::vec4 params; // x : côté d'une face, y : cosinus sous lequel le lobe des moments est négligé, z : netteté, w : 0
    glm::uvec4 info;  // x : sondes capturées
    std::array<glm::uvec4, kMaxGiProbesPerFrame / 4> probes{};      // indices de rangement (grilles bout à bout)
    std::array<glm::vec4, kMaxGiProbesPerFrame / 4> maxDistances{}; // M10 bis L12 : distance maximale (celle de la grille)
    std::array<glm::vec4, kMaxGiProbesPerFrame / 4> hysteresis{};   // part de l'ancienne valeur gardée (G1330 : propre à chaque sonde)
};
static_assert(sizeof(ProjectBlock) == 32 + 48 * (kMaxGiProbesPerFrame / 4));

// FilterBlock de gi_reflection_filter.comp (std140).
struct FilterBlock
{
    glm::vec4 params; // x : premier échantillon du niveau, y : côté du niveau, z : échantillons, w : côté d'une face
    glm::vec4 atlas;  // x : couche, y : 1 / largeur, z : 1 / hauteur, w : 1 / somme des poids
};
static_assert(sizeof(FilterBlock) == 32);

// Cosinus sous lequel un texel de capture ne compte pas dans les moments de distance : poids cos^netteté sous 1e-5 (la part laissée est
// bien sous la précision des demi-flottants) ; jamais moins de 3 / côté radians autour de l'axe, pour garder les texels les plus proches.
float momentCosine(const GiSettings &s) noexcept
{
    return std::min(std::pow(1e-5f, 1.0f / s.depthSharpness), std::cos(3.0f / static_cast<float>(s.captureResolution)));
}

// Échantillons GGX du préfiltrage d'un niveau, ajoutés à `out` (v = n = r : la même direction, z du repère) : xyz direction de la
// lumière (z : son poids n·l), w niveau de la capture dont un texel couvre l'angle solide de l'échantillon. Rend la somme des poids.
float appendFilterSamples(std::vector<glm::vec4> &out, float roughness, std::uint32_t count, float texelSolidAngle)
{
    if (roughness <= 0.0f)
    {
        out.emplace_back(0.0f, 0.0f, 1.0f, 0.0f); // miroir : lecture directe
        return 1.0f;
    }
    constexpr float kPi = std::numbers::pi_v<float>;
    const float alpha = std::max(roughness * roughness, 0.002f);
    const float a2 = alpha * alpha;
    float weight = 0.0f;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const glm::vec2 xi = hammersley(i, count);
        const float phi = 2.0f * kPi * xi.x;
        const float nDotH = std::min(std::sqrt((1.0f - xi.y) / (1.0f + (a2 - 1.0f) * xi.y)), 1.0f);
        const float sinTheta = std::sqrt(std::max(1.0f - nDotH * nDotH, 0.0f));
        const glm::vec3 h(sinTheta * std::cos(phi), sinTheta * std::sin(phi), nDotH);
        const glm::vec3 l = 2.0f * nDotH * h - glm::vec3(0.0f, 0.0f, 1.0f);
        if (l.z <= 0.0f)
        {
            continue;
        }
        const float d = nDotH * nDotH * (a2 - 1.0f) + 1.0f;
        const float pdf = a2 / (kPi * d * d) * 0.25f; // D / 4 : v·h = n·h
        const float solidAngle = 1.0f / (static_cast<float>(count) * pdf + 1e-6f);
        out.emplace_back(l, std::max(0.5f * std::log2(solidAngle / texelSolidAngle) + 1.0f, 0.0f));
        weight += l.z;
    }
    return weight;
}

std::uint32_t fullMipChain(std::uint32_t size) noexcept
{
    std::uint32_t levels = 1;
    while (size > 1)
    {
        size >>= 1;
        ++levels;
    }
    return levels;
}

std::uint32_t groupsFor(std::uint32_t count, std::uint32_t size) noexcept { return (count + size - 1) / size; }

bool hasAttribute(const Mesh &mesh, std::uint32_t location, rhi::VertexFormat format) noexcept
{
    return std::ranges::any_of(mesh.vertexAttributes(), [&](const rhi::VertexAttribute &a)
                               { return a.location == location && a.binding == 0 && a.format == format; });
}

core::Result<> validate(const GiSettings &s)
{
    const auto bad = [](const char *what) { return makeError(ErrorCode::kInvalidArgument, std::string("GiFeature: ") + what); };
    if (!std::isfinite(s.intensity) || s.intensity < 0.0f || !std::isfinite(s.reflectionIntensity) || s.reflectionIntensity < 0.0f)
    {
        return bad("intensities must be finite and >= 0");
    }
    if (s.captureResolution < 4 || s.captureResolution > 64)
    {
        return bad("captureResolution must be in [4, 64]");
    }
    if (s.probesPerFrame < 1 || s.probesPerFrame > kMaxGiProbesPerFrame)
    {
        return bad("probesPerFrame must be in [1, kMaxGiProbesPerFrame]");
    }
    if (!(s.hysteresis >= 0.0f) || !(s.hysteresis < 1.0f))
    {
        return bad("hysteresis must be in [0, 1)");
    }
    if (!std::isfinite(s.normalBias) || s.normalBias < 0.0f || !std::isfinite(s.viewBias) || s.viewBias < 0.0f)
    {
        return bad("normalBias and viewBias must be finite and >= 0");
    }
    if (!(s.depthSharpness >= 1.0f) || !std::isfinite(s.depthSharpness) || !(s.nearPlane > 0.0f) || !std::isfinite(s.nearPlane))
    {
        return bad("depthSharpness must be >= 1 and nearPlane > 0");
    }
    if (s.reflectionSize < 8 || s.reflectionSize > 1024 || s.reflectionMipLevels < 1)
    {
        return bad("reflectionSize must be in [8, 1024] and reflectionMipLevels >= 1");
    }
    if (s.reflectionCaptureResolution < 8 || s.reflectionCaptureResolution > 512 || s.reflectionSamples < 1 || s.reflectionSamples > 1024)
    {
        return bad("reflectionCaptureResolution must be in [8, 512] and reflectionSamples in [1, 1024]");
    }
    if (s.reflectionProbesPerFrame > 1)
    {
        return bad("reflectionProbesPerFrame must be 0 or 1");
    }
    if (s.maxProbeAge < 1 || s.maxProbeAge > kMaxProbeAgeLimit || s.convergencePasses > 1000)
    {
        return bad("maxProbeAge must be in [1, kMaxProbeAgeLimit (65535)] and convergencePasses in [0, 1000]");
    }
    return {};
}
} // namespace

std::vector<Define> giDefines() { return {{"OROSMO_GI", "1"}}; }

// ── Création ────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<std::unique_ptr<GiFeature>> GiFeature::create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                           std::filesystem::path shaderDirectory, const GiSettings &settings)
{
    // M10 L7 (G965) : sans compute, seules les données chargées ou cuites sont lues (aucune capture) : `dynamicUpdates` faux.
    if (!device.capabilities().compute && settings.dynamicUpdates)
    {
        return makeError(ErrorCode::kUnsupported, "GiFeature: compute shaders are not available (probe projection and prefiltering); "
                                                  "without them only baked data can be used (GiSettings::dynamicUpdates = false)");
    }
    if (auto r = validate(settings); !r)
    {
        return std::unexpected(r.error());
    }
    std::unique_ptr<GiFeature> feature(new GiFeature(device, library, pipelines, std::move(shaderDirectory), settings));
    if (auto r = feature->createResources(); !r)
    {
        return std::unexpected(r.error());
    }
    return feature;
}

GiFeature::GiFeature(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines, std::filesystem::path shaderDirectory,
                     const GiSettings &settings)
    : device_(device), library_(library), pipelines_(pipelines), shaderDirectory_(std::move(shaderDirectory)), settings_(settings),
      compute_(device.capabilities().compute)
{
}

GiFeature::~GiFeature() { release(); }

void GiFeature::release() noexcept
{
    device_.destroy(visibility_);
    device_.destroy(reflections_);
    device_.destroy(linearSampler_);
    device_.destroy(mipSampler_);
    visibility_ = {};
    reflections_ = {};
    linearSampler_ = {};
    mipSampler_ = {};
}

core::Result<> GiFeature::createResources()
{
    // Programmes des captures : seulement avec le compute (sans lui, données cuites seulement, M10 L7).
    if (compute_)
    {
        auto project = library_.loadCompute(shaderDirectory_ / "gi_project.comp");
        if (!project)
        {
            return std::unexpected(project.error());
        }
        projectProgram_ = *project;
        auto filter = library_.loadCompute(shaderDirectory_ / "gi_reflection_filter.comp");
        if (!filter)
        {
            return std::unexpected(filter.error());
        }
        filterProgram_ = *filter;
        for (std::uint32_t ibl = 0; ibl < 2; ++ibl)
        {
            auto sky = library_.loadGraphics(shaderDirectory_ / "gi_sky.vert", shaderDirectory_ / "gi_sky.frag",
                                             ibl != 0 ? iblDefines() : std::vector<Define>{});
            if (!sky)
            {
                return std::unexpected(sky.error());
            }
            skyPrograms_[ibl] = *sky;
        }
    }

    rhi::SamplerDesc linear;
    linear.mipFilter = std::nullopt;
    linear.addressU = linear.addressV = linear.addressW = rhi::AddressMode::kClampToEdge;
    linear.debugName = "gi.linear";
    auto linearSampler = device_.createSampler(linear);
    if (!linearSampler)
    {
        return std::unexpected(linearSampler.error());
    }
    linearSampler_ = *linearSampler;
    rhi::SamplerDesc mip = linear;
    mip.mipFilter = rhi::Filter::kLinear;
    mip.debugName = "gi.mips";
    auto mipSampler = device_.createSampler(mip);
    if (!mipSampler)
    {
        return std::unexpected(mipSampler.error());
    }
    mipSampler_ = *mipSampler;

    auto params =
        GpuBuffer::create(device_, {.size = sizeof(ProjectBlock), .usage = rhi::BufferUsage::kUniform, .debugName = "gi.project"});
    if (!params)
    {
        return std::unexpected(params.error());
    }
    projectParams_ = std::move(*params);

    // Aucune grille (une sonde vide, aucune grille dans l'en-tête) : les matériaux compilés avec OROSMO_GI ont toujours leurs
    // liaisons.
    if (auto r = resizeVolumeResources(0); !r)
    {
        return r;
    }
    if (auto r = writeHeader(); !r)
    {
        return r;
    }
    return createReflectionTexture();
}

core::Result<> GiFeature::createReflectionTexture()
{
    device_.destroy(reflections_);
    reflections_ = {};
    reflectionLevels_ = std::min(settings_.reflectionMipLevels, fullMipChain(settings_.reflectionSize));
    rhi::TextureDesc desc;
    desc.dimension = rhi::TextureDimension::k2DArray;
    desc.format = kCaptureFormat;
    desc.size = {settings_.reflectionSize, settings_.reflectionSize, 1};
    desc.mipLevels = reflectionLevels_;
    desc.layers = kMaxReflectionProbes;
    desc.usage = storageUsage();
    desc.debugName = "gi.reflections";
    auto texture = device_.createTexture(desc);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    reflections_ = *texture;
    // Contenu défini (noir) avant toute capture : les couches non prêtes ne sont jamais lues (poids nul), mais restent valides.
    for (std::uint32_t layer = 0; layer < kMaxReflectionProbes; ++layer)
    {
        for (std::uint32_t level = 0; level < reflectionLevels_; ++level)
        {
            const std::uint32_t side = std::max(settings_.reflectionSize >> level, 1u);
            const std::vector<std::uint16_t> zeros(std::size_t{side} * side * 4, 0);
            if (auto r = device_.updateTexture(reflections_, {.mipLevel = level, .layer = layer, .size = {side, side, 1}},
                                               std::as_bytes(std::span(zeros)));
                !r)
            {
                return r;
            }
        }
    }
    filterParams_.clear();
    for (std::uint32_t level = 0; level < reflectionLevels_; ++level)
    {
        auto block =
            GpuBuffer::create(device_, {.size = sizeof(FilterBlock), .usage = rhi::BufferUsage::kUniform, .debugName = "gi.filter"});
        if (!block)
        {
            return std::unexpected(block.error());
        }
        filterParams_.push_back(std::move(*block));
    }
    for (ReflectionSlot &slot : reflectionSlots_)
    {
        slot.ready = false;
        slot.changed = true;
    }
    headerDirty_ = true;
    return {};
}

// Échantillons du préfiltrage des reflets (les mêmes pour tous les texels d'un niveau, dans le repère du reflet).
core::Result<> GiFeature::updateFilterSamples()
{
    const std::array<std::uint32_t, 3> key{reflectionLevels_, settings_.reflectionSamples, settings_.reflectionCaptureResolution};
    if (filterSamples_.valid() && key == filterKey_)
    {
        return {};
    }
    const float faceSize = static_cast<float>(settings_.reflectionCaptureResolution);
    const float texelSolidAngle = 4.0f * std::numbers::pi_v<float> / (static_cast<float>(kCaptureFaces) * faceSize * faceSize);
    std::vector<glm::vec4> samples;
    std::vector<FilterLevel> levels;
    for (std::uint32_t level = 0; level < reflectionLevels_; ++level)
    {
        const float roughness = reflectionLevels_ > 1 ? static_cast<float>(level) / static_cast<float>(reflectionLevels_ - 1) : 0.0f;
        const auto first = static_cast<std::uint32_t>(samples.size());
        const float weight = appendFilterSamples(samples, roughness, settings_.reflectionSamples, texelSolidAngle);
        levels.push_back({first, static_cast<std::uint32_t>(samples.size()) - first, weight > 0.0f ? 1.0f / weight : 0.0f});
    }
    const auto bytes = std::as_bytes(std::span(samples));
    auto buffer =
        GpuBuffer::create(device_, {.size = bytes.size(), .usage = rhi::BufferUsage::kStorage, .debugName = "gi.filter.samples"}, bytes);
    if (!buffer)
    {
        return std::unexpected(buffer.error());
    }
    filterSamples_ = std::move(*buffer);
    filterLevels_ = std::move(levels);
    filterKey_ = key;
    return {};
}

core::Result<> GiFeature::resizeVolumeResources(std::uint32_t probeCount)
{
    auto created = createVolumeResources(probeCount);
    if (!created)
    {
        return std::unexpected(created.error());
    }
    installVolumeResources(std::move(*created));
    return {};
}

void GiFeature::installVolumeResources(VolumeResources &&resources) noexcept
{
    data_ = std::move(resources.data);
    device_.destroy(visibility_);
    visibility_ = resources.visibility;
    visibilitySize_ = resources.size;
    headerDirty_ = true;
}

// M10 bis L12 (revue de la PR #148) : ressources neuves, pas encore installées ; celles du plugin restent en place tant que tout
// n'y est pas envoyé (storeGrids).
core::Result<GiFeature::VolumeResources> GiFeature::createVolumeResources(std::uint32_t probeCount)
{
    const std::uint64_t bytes = sizeof(GpuGiHeader) + kProbeBytes * std::max(probeCount, 1u);
    auto buffer = GpuBuffer::create(device_, {.size = bytes, .usage = rhi::BufferUsage::kStorage, .debugName = "gi.data"});
    if (!buffer)
    {
        return std::unexpected(buffer.error());
    }
    const glm::uvec2 atlas = giVisibilityAtlasSize(probeCount);
    rhi::TextureDesc desc;
    desc.format = kCaptureFormat;
    desc.size = {atlas.x, atlas.y, 1};
    desc.usage = storageUsage();
    desc.debugName = "gi.visibility";
    auto texture = device_.createTexture(desc);
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    // Contenu défini avant tout envoi : sondes vides (état 0, jamais lues), atlas à zéro.
    const std::vector<std::byte> zeros(static_cast<std::size_t>(bytes), std::byte{0});
    if (auto r = buffer->update(0, zeros); !r)
    {
        device_.destroy(*texture);
        return std::unexpected(r.error());
    }
    const std::vector<std::uint16_t> texels(std::size_t{atlas.x} * atlas.y * 4, 0);
    if (auto r = device_.updateTexture(*texture, {.size = {atlas.x, atlas.y, 1}}, std::as_bytes(std::span(texels))); !r)
    {
        device_.destroy(*texture);
        return std::unexpected(r.error());
    }
    return VolumeResources{.data = std::move(*buffer), .visibility = *texture, .size = atlas};
}

GiFeature::GridContent GiFeature::contentOf(const IrradianceVolumeData &data)
{
    GridContent content;
    const std::uint32_t count = data.layout.probeCount();
    content.sh.assign(std::size_t{count} * 9, glm::vec4(0.0f));
    for (std::uint32_t p = 0; p < count; ++p)
    {
        for (std::size_t k = 0; k < 9; ++k)
        {
            content.sh[std::size_t{p} * 9 + k] = glm::vec4(data.irradiance[p].coefficients[k], k == 0 ? data.state[p] : 0.0f);
        }
    }
    content.moments = data.visibility;
    return content;
}

GiFeature::GridContent GiFeature::emptyContent(const Grid &grid)
{
    GridContent content;
    const std::uint32_t count = grid.probeCount();
    content.sh.assign(std::size_t{count} * 9, glm::vec4(0.0f));
    const float d = grid.maxVisibilityDistance();
    content.moments.assign(std::size_t{count} * kGiVisibilityTexels * kGiVisibilityTexels, glm::vec2(d, d * d));
    return content;
}

core::Result<> GiFeature::uploadGrid(const Grid &grid, const GridContent &content) { return uploadGrid(data_, visibility_, grid, content); }

core::Result<> GiFeature::uploadGrid(GpuBuffer &data, rhi::TextureHandle visibility, const Grid &grid, const GridContent &content)
{
    const std::uint32_t count = grid.probeCount();
    if (count == 0)
    {
        return {};
    }
    if (auto r = data.update(sizeof(GpuGiHeader) + kProbeBytes * grid.first, std::as_bytes(std::span(content.sh))); !r)
    {
        return r;
    }
    // Tuiles de visibilité (bordure octaédrique comprise). Régions de l'atlas : le début de ligne partiel, puis toutes les lignes
    // complètes en un envoi, puis la fin partielle (jamais les tuiles d'une autre grille).
    constexpr std::uint32_t kPerTile = kGiVisibilityTexels * kGiVisibilityTexels;
    std::vector<std::uint16_t> texels;
    std::uint32_t probe = 0;
    while (probe < count)
    {
        const std::uint32_t global = grid.first + probe;
        const std::uint32_t column = global % kGiVisibilityTilesPerRow;
        const std::uint32_t row = global / kGiVisibilityTilesPerRow;
        const std::uint32_t fullRows = column == 0 ? (count - probe) / kGiVisibilityTilesPerRow : 0;
        const std::uint32_t columns = fullRows > 0 ? kGiVisibilityTilesPerRow : std::min(count - probe, kGiVisibilityTilesPerRow - column);
        const std::uint32_t rows = std::max(fullRows, 1u);
        const std::uint32_t tiles = columns * rows;
        const std::uint32_t width = columns * kGiVisibilityTile;
        const std::uint32_t height = rows * kGiVisibilityTile;
        texels.assign(std::size_t{width} * height * 4, 0);
        for (std::uint32_t t = 0; t < tiles; ++t)
        {
            const std::size_t base = std::size_t{probe + t} * kPerTile;
            const std::uint32_t tileX = (t % columns) * kGiVisibilityTile;
            const std::uint32_t tileY = (t / columns) * kGiVisibilityTile;
            for (std::uint32_t y = 0; y < kGiVisibilityTile; ++y)
            {
                for (std::uint32_t x = 0; x < kGiVisibilityTile; ++x)
                {
                    const glm::uvec2 src = visibilityBorderSource({x, y});
                    const glm::vec2 m = content.moments[base + std::size_t{src.y} * kGiVisibilityTexels + src.x];
                    const std::size_t at = (std::size_t{tileY + y} * width + tileX + x) * 4;
                    texels[at + 0] = glm::packHalf1x16(m.x);
                    texels[at + 1] = glm::packHalf1x16(m.y);
                    texels[at + 2] = glm::packHalf1x16(0.0f);
                    texels[at + 3] = glm::packHalf1x16(1.0f);
                }
            }
        }
        const rhi::TextureCopy region{
            .offset = {static_cast<std::int32_t>(column * kGiVisibilityTile), static_cast<std::int32_t>(row * kGiVisibilityTile), 0},
            .size = {width, height, 1}};
        if (auto r = device_.updateTexture(visibility, region, std::as_bytes(std::span(texels))); !r)
        {
            return r;
        }
        probe += tiles;
    }
    headerDirty_ = true;
    return {};
}

core::Result<std::vector<std::optional<GiFeature::GridContent>>> GiFeature::readContents(std::span<const Grid> grids)
{
    std::vector<std::optional<GridContent>> out(grids.size());
    std::optional<std::vector<std::uint16_t>> atlas;
    for (std::size_t g = 0; g < grids.size(); ++g)
    {
        const Grid &grid = grids[g];
        const std::uint32_t count = grid.probeCount();
        bool any = false;
        for (std::uint32_t p = 0; p < count && !any; ++p)
        {
            any = grid.first + p < captured_.size() && captured_[grid.first + p];
        }
        if (!any)
        {
            continue; // rien de capturé ni de chargé : vide
        }
        auto bytes = data_.read(sizeof(GpuGiHeader) + kProbeBytes * grid.first, kProbeBytes * count);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        if (!atlas)
        {
            auto raw = device_.readTexture(visibility_);
            if (!raw)
            {
                return std::unexpected(raw.error());
            }
            atlas.emplace(raw->size() / sizeof(std::uint16_t));
            std::memcpy(atlas->data(), raw->data(), atlas->size() * sizeof(std::uint16_t));
        }
        GridContent content;
        content.sh.resize(std::size_t{count} * 9);
        std::memcpy(content.sh.data(), bytes->data(), content.sh.size() * sizeof(glm::vec4));
        content.moments.resize(std::size_t{count} * kGiVisibilityTexels * kGiVisibilityTexels);
        for (std::uint32_t p = 0; p < count; ++p)
        {
            const std::uint32_t global = grid.first + p;
            const glm::uvec2 origin{(global % kGiVisibilityTilesPerRow) * kGiVisibilityTile,
                                    (global / kGiVisibilityTilesPerRow) * kGiVisibilityTile};
            for (std::uint32_t j = 0; j < kGiVisibilityTexels; ++j)
            {
                for (std::uint32_t i = 0; i < kGiVisibilityTexels; ++i)
                {
                    const std::size_t at = (std::size_t{origin.y + 1 + j} * visibilitySize_.x + origin.x + 1 + i) * 4;
                    content.moments[(std::size_t{p} * kGiVisibilityTexels + j) * kGiVisibilityTexels + i] =
                        glm::vec2(glm::unpackHalf1x16((*atlas)[at]), glm::unpackHalf1x16((*atlas)[at + 1]));
                }
            }
        }
        out[g] = std::move(content);
    }
    return out;
}

GiFeature::Grid GiFeature::manualGrid(std::uint64_t uid, VolumeId id, const IrradianceVolumeLayout &layout)
{
    Grid grid;
    grid.uid = uid;
    grid.id = id;
    grid.layout = layout;
    return grid;
}

core::Result<> GiFeature::storeGrids(std::vector<Grid> grids, std::vector<std::optional<GridContent>> contents)
{
    contents.resize(grids.size());
    std::uint64_t total = 0;
    for (const Grid &grid : grids)
    {
        total += grid.probeCount();
    }
    if (total > kMaxIrradianceProbes)
    {
        return makeError(ErrorCode::kOutOfRange, "GiFeature: " + std::to_string(total) + " probes in all the grids, at most " +
                                                     std::to_string(kMaxIrradianceProbes) + " (increase the spacings)");
    }
    // Contenu gardé : grilles qui restent (même uid), relues sur le GPU si elles ont des captures.
    std::vector<Grid> kept;
    std::vector<std::size_t> keptAt;
    for (std::size_t g = 0; g < grids.size(); ++g)
    {
        if (contents[g])
        {
            continue;
        }
        const auto old = std::ranges::find_if(grids_, [&](const Grid &o) { return o.uid == grids[g].uid; });
        if (old != grids_.end())
        {
            kept.push_back(*old);
            keptAt.push_back(g);
        }
    }
    auto preserved = readContents(kept);
    if (!preserved)
    {
        return std::unexpected(preserved.error());
    }
    std::vector<bool> captured(static_cast<std::size_t>(total), false);
    std::vector<std::uint16_t> fades(static_cast<std::size_t>(total), 0);
    std::uint32_t first = 0;
    for (Grid &grid : grids)
    {
        grid.first = first;
        first += grid.probeCount();
    }
    for (std::size_t k = 0; k < kept.size(); ++k)
    {
        if ((*preserved)[k])
        {
            const std::size_t g = keptAt[k];
            contents[g] = std::move((*preserved)[k]);
            for (std::uint32_t p = 0; p < kept[k].probeCount(); ++p)
            {
                captured[grids[g].first + p] = kept[k].first + p < captured_.size() && captured_[kept[k].first + p];
                fades[grids[g].first + p] = kept[k].first + p < fades_.size() ? fades_[kept[k].first + p] : std::uint16_t{0};
            }
        }
    }
    for (std::size_t g = 0; g < grids.size(); ++g)
    {
        if (contents[g] && std::ranges::find(keptAt, g) == keptAt.end())
        {
            for (std::uint32_t p = 0; p < grids[g].probeCount(); ++p)
            {
                captured[grids[g].first + p] = contents[g]->sh[std::size_t{p} * 9].w != kProbeEmpty;
            }
        }
    }
    // Revue de la PR #148 : tout est envoyé dans des ressources neuves, installées seulement après le dernier envoi ; un échec laisse
    // les grilles, les ressources et l'ordonnanceur d'avant intacts.
    auto resources = createVolumeResources(static_cast<std::uint32_t>(total));
    if (!resources)
    {
        return std::unexpected(resources.error());
    }
    for (std::size_t g = 0; g < grids.size(); ++g)
    {
        // Vide : sondes jamais capturées, visibilité à la distance maximale (comme IrradianceVolumeData::empty).
        if (auto r = uploadGrid(resources->data, resources->visibility, grids[g], contents[g] ? *contents[g] : emptyContent(grids[g])); !r)
        {
            device_.destroy(resources->visibility);
            return r;
        }
    }
    installVolumeResources(std::move(*resources));
    grids_ = std::move(grids);
    captured_ = std::move(captured);
    fades_ = std::move(fades);
    rebuildSchedule();
    headerDirty_ = true;
    return writeHeader();
}

void GiFeature::rebuildSchedule(std::uint64_t freshUid)
{
    std::vector<ScheduledRange> ranges;
    std::vector<glm::vec3> positions;
    std::vector<float> units;
    std::vector<std::int64_t> from;
    std::vector<std::uint32_t> probes;
    for (const Grid &grid : grids_)
    {
        if (!capturesGrid(grid))
        {
            continue;
        }
        const auto start = static_cast<std::uint32_t>(positions.size());
        const std::uint32_t count = grid.probeCount();
        ranges.push_back({.uid = grid.uid, .start = start, .count = count});
        const auto old = std::ranges::find_if(scheduled_, [&](const ScheduledRange &r) { return r.uid == grid.uid; });
        const bool keep = old != scheduled_.end() && old->count == count && grid.uid != freshUid;
        for (std::uint32_t p = 0; p < count; ++p)
        {
            positions.push_back(glm::vec3(grid.probePosition(p)));
            units.push_back(grid.minCellSize());
            const bool filled = grid.first + p < captured_.size() && captured_[grid.first + p];
            from.push_back(keep ? std::int64_t{old->start} + p : filled ? ProbeScheduler::kProbeWithValue : -1);
            probes.push_back(grid.first + p);
        }
    }
    if (positions.empty())
    {
        scheduler_.clear();
    }
    else
    {
        scheduler_.rebuild(positions, units, from);
    }
    scheduled_ = std::move(ranges);
    scheduledProbes_ = std::move(probes);
}

bool GiFeature::capturesGrid(const Grid &grid) const noexcept
{
    return compute_ && (grid.cascade ? cascadesActive() : settings_.dynamicUpdates);
}

bool GiFeature::cascadesActive() const noexcept
{
    return cascadeSettings_.count > 0 && compute_ && (settings_.dynamicUpdates || cascadeSettings_.keepWithBakedData);
}

const GiFeature::Grid *GiFeature::findVolume(VolumeId id) const noexcept
{
    const auto found = std::ranges::find_if(grids_, [id](const Grid &g) { return !g.cascade && g.id == id; });
    return found != grids_.end() ? &*found : nullptr;
}

core::Result<IrradianceVolumeData> GiFeature::readGrid(const Grid &grid)
{
    const IrradianceVolumeLayout &layout = *grid.layout;
    auto bytes = data_.read(sizeof(GpuGiHeader) + kProbeBytes * grid.first, kProbeBytes * layout.probeCount());
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    IrradianceVolumeData data;
    data.layout = layout;
    data.irradiance.resize(layout.probeCount());
    data.state.resize(layout.probeCount());
    for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
    {
        for (std::size_t k = 0; k < 9; ++k)
        {
            glm::vec4 v;
            std::memcpy(&v, bytes->data() + (std::size_t{p} * 9 + k) * sizeof(glm::vec4), sizeof v);
            data.irradiance[p].coefficients[k] = glm::vec3(v);
            if (k == 0)
            {
                data.state[p] = v.w;
            }
        }
    }
    auto raw = device_.readTexture(visibility_);
    if (!raw)
    {
        return std::unexpected(raw.error());
    }
    std::vector<std::uint16_t> texels(raw->size() / sizeof(std::uint16_t));
    std::memcpy(texels.data(), raw->data(), texels.size() * sizeof(std::uint16_t));
    data.visibility.resize(std::size_t{layout.probeCount()} * kGiVisibilityTexels * kGiVisibilityTexels);
    for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
    {
        const std::uint32_t global = grid.first + p;
        const glm::uvec2 origin{(global % kGiVisibilityTilesPerRow) * kGiVisibilityTile,
                                (global / kGiVisibilityTilesPerRow) * kGiVisibilityTile};
        for (std::uint32_t j = 0; j < kGiVisibilityTexels; ++j)
        {
            for (std::uint32_t i = 0; i < kGiVisibilityTexels; ++i)
            {
                const std::size_t at = (std::size_t{origin.y + 1 + j} * visibilitySize_.x + origin.x + 1 + i) * 4;
                if (at + 1 >= texels.size())
                {
                    return makeError(ErrorCode::kInvalidArgument, "GiFeature::readVolumeData: the visibility atlas does not match");
                }
                data.visibility[(std::size_t{p} * kGiVisibilityTexels + j) * kGiVisibilityTexels + i] =
                    glm::vec2(glm::unpackHalf1x16(texels[at]), glm::unpackHalf1x16(texels[at + 1]));
            }
        }
    }
    return data;
}

// ── Grilles ─────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<> GiFeature::setVolume(const IrradianceVolumeDesc &desc)
{
    auto layout = IrradianceVolumeLayout::create(desc);
    if (!layout)
    {
        return std::unexpected(layout.error());
    }
    return setVolumeData(IrradianceVolumeData::empty(*layout));
}

core::Result<> GiFeature::setVolumeData(const IrradianceVolumeData &data)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "GiFeature::setVolumeData: inconsistent volume data");
    }
    // L6 : une grille. Un seul volume manuel de même grille : envoyé à sa place (keyframes de L7d à chaque image, sans relecture).
    if (volumeCount() == 1)
    {
        const Grid &only = *std::ranges::find_if(grids_, [](const Grid &g) { return !g.cascade; });
        if (*only.layout == data.layout)
        {
            return setVolumeData(only.id, data);
        }
    }
    std::vector<Grid> grids;
    std::vector<std::optional<GridContent>> contents;
    const Grid volume = manualGrid(nextGridUid_++, nextVolumeId_++, data.layout);
    grids.push_back(volume);
    contents.emplace_back(contentOf(data));
    for (const Grid &grid : grids_)
    {
        if (grid.cascade)
        {
            grids.push_back(grid);
            contents.emplace_back(std::nullopt);
        }
    }
    return storeGrids(std::move(grids), std::move(contents));
}

void GiFeature::clearVolume()
{
    if (volumeCount() == 0)
    {
        return;
    }
    dropGrids([](const Grid &g) { return !g.cascade; }, "GiFeature::clearVolume");
}

// Revue de la PR #148 : grilles retirées même si le rangement échoue (mémoire, relecture) : elles sortent alors seulement de la liste
// (plus lues ni capturées) et les autres gardent leur place dans les ressources actuelles, jusqu'au prochain rangement.
void GiFeature::dropGrids(const std::function<bool(const Grid &)> &drop, const char *what)
{
    std::vector<Grid> grids;
    for (const Grid &grid : grids_)
    {
        if (!drop(grid))
        {
            grids.push_back(grid);
        }
    }
    if (grids.size() == grids_.size())
    {
        return;
    }
    if (auto r = storeGrids(std::move(grids), {}); !r)
    {
        LOG_WARNING(what, ": ", r.error().message, " (grids removed without moving the others)");
        std::erase_if(grids_, drop);
        rebuildSchedule();
        headerDirty_ = true;
        if (auto w = writeHeader(); !w)
        {
            LOG_WARNING(what, ": ", w.error().message, " (header written at the next frame)");
        }
    }
}

const IrradianceVolumeLayout *GiFeature::volume() const noexcept
{
    const auto found = std::ranges::find_if(grids_, [](const Grid &g) { return !g.cascade; });
    return found != grids_.end() ? &*found->layout : nullptr;
}

core::Result<IrradianceVolumeData> GiFeature::readVolumeData()
{
    const auto found = std::ranges::find_if(grids_, [](const Grid &g) { return !g.cascade; });
    if (found == grids_.end())
    {
        return makeError(ErrorCode::kNotFound, "GiFeature::readVolumeData: no irradiance volume");
    }
    return readGrid(*found);
}

core::Result<GiFeature::VolumeId> GiFeature::addVolume(const IrradianceVolumeDesc &desc)
{
    auto layout = IrradianceVolumeLayout::create(desc);
    if (!layout)
    {
        return std::unexpected(layout.error());
    }
    return addVolumeData(IrradianceVolumeData::empty(*layout));
}

core::Result<GiFeature::VolumeId> GiFeature::addVolumeData(const IrradianceVolumeData &data)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "GiFeature::addVolumeData: inconsistent volume data");
    }
    if (volumeCount() >= kMaxGiVolumes)
    {
        return makeError(ErrorCode::kOutOfRange, "GiFeature::addVolume: at most " + std::to_string(kMaxGiVolumes) + " irradiance volumes");
    }
    std::vector<Grid> grids;
    std::vector<std::optional<GridContent>> contents;
    for (const Grid &grid : grids_)
    {
        if (!grid.cascade)
        {
            grids.push_back(grid);
            contents.emplace_back(std::nullopt);
        }
    }
    const Grid volume = manualGrid(nextGridUid_++, nextVolumeId_++, data.layout);
    grids.push_back(volume);
    contents.emplace_back(contentOf(data));
    for (const Grid &grid : grids_)
    {
        if (grid.cascade)
        {
            grids.push_back(grid);
            contents.emplace_back(std::nullopt);
        }
    }
    if (auto r = storeGrids(std::move(grids), std::move(contents)); !r)
    {
        return std::unexpected(r.error());
    }
    return volume.id;
}

core::Result<> GiFeature::setVolumeData(VolumeId id, const IrradianceVolumeData &data)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "GiFeature::setVolumeData: inconsistent volume data");
    }
    const auto found = std::ranges::find_if(grids_, [id](const Grid &g) { return !g.cascade && g.id == id; });
    if (found == grids_.end())
    {
        return makeError(ErrorCode::kNotFound, "GiFeature::setVolumeData: unknown irradiance volume");
    }
    if (*found->layout == data.layout)
    {
        // Même grille : envoyée à sa place, sans rien relire ni ranger de nouveau.
        const GridContent content = contentOf(data);
        if (auto r = uploadGrid(*found, content); !r)
        {
            return r;
        }
        for (std::uint32_t p = 0; p < data.layout.probeCount(); ++p)
        {
            captured_[found->first + p] = data.state[p] != kProbeEmpty;
            fades_[found->first + p] = 0;
        }
        if (capturesGrid(*found))
        {
            rebuildSchedule(found->uid); // M10 L6b : ses sondes attendent de nouveau leurs captures (comme une grille neuve)
        }
        return writeHeader();
    }
    std::vector<Grid> grids = grids_;
    std::vector<std::optional<GridContent>> contents(grids.size());
    const auto at = static_cast<std::size_t>(found - grids_.begin());
    grids[at].layout = data.layout;
    grids[at].uid = nextGridUid_++;
    contents[at] = contentOf(data);
    return storeGrids(std::move(grids), std::move(contents));
}

core::Result<std::vector<GiFeature::VolumeId>> GiFeature::setVolumesData(std::span<const IrradianceVolumeData> volumes)
{
    if (volumes.size() > kMaxGiVolumes)
    {
        return makeError(ErrorCode::kOutOfRange,
                         "GiFeature::setVolumesData: at most " + std::to_string(kMaxGiVolumes) + " irradiance volumes");
    }
    for (const IrradianceVolumeData &data : volumes)
    {
        if (!data.consistent())
        {
            return makeError(ErrorCode::kInvalidArgument, "GiFeature::setVolumesData: inconsistent volume data");
        }
    }
    std::vector<VolumeId> ids = volumeIds();
    bool same = ids.size() == volumes.size();
    for (std::size_t i = 0; same && i < ids.size(); ++i)
    {
        same = *findVolume(ids[i])->layout == volumes[i].layout;
    }
    if (same)
    {
        // Chemin rapide : chaque volume envoyé à sa place.
        std::optional<core::Error> failed;
        for (std::size_t i = 0; i < ids.size() && !failed; ++i)
        {
            if (auto r = setVolumeData(ids[i], volumes[i]); !r)
            {
                failed = r.error();
            }
        }
        if (!failed)
        {
            return ids;
        }
        // Revue de la PR #148 : un envoi refusé en cours de lot laisserait des volumes neufs à côté d'anciens. Tout le lot est
        // rangé de nouveau d'un coup (ressources neuves, installées seulement si tout passe) ; si cela échoue aussi, les volumes
        // sont retirés plutôt que de mélanger deux éclairages.
        LOG_WARNING("GiFeature::setVolumesData: ", failed->message, " (every volume sent again at once)");
        std::vector<Grid> grids = grids_;
        std::vector<std::optional<GridContent>> contents(grids.size());
        std::size_t next = 0;
        for (std::size_t g = 0; g < grids.size(); ++g)
        {
            if (!grids[g].cascade)
            {
                grids[g].uid = nextGridUid_++; // sondes reprises à zéro, comme setVolumeData à sa place
                contents[g] = contentOf(volumes[next++]);
            }
        }
        if (auto r = storeGrids(std::move(grids), std::move(contents)); !r)
        {
            dropGrids([](const Grid &g) { return !g.cascade; }, "GiFeature::setVolumesData");
            return std::unexpected(r.error());
        }
        return ids;
    }
    std::vector<Grid> grids;
    std::vector<std::optional<GridContent>> contents;
    ids.clear();
    for (const IrradianceVolumeData &data : volumes)
    {
        grids.push_back(manualGrid(nextGridUid_++, nextVolumeId_++, data.layout));
        contents.emplace_back(contentOf(data));
        ids.push_back(grids.back().id);
    }
    for (const Grid &grid : grids_)
    {
        if (grid.cascade)
        {
            grids.push_back(grid);
            contents.emplace_back(std::nullopt);
        }
    }
    if (auto r = storeGrids(std::move(grids), std::move(contents)); !r)
    {
        return std::unexpected(r.error());
    }
    return ids;
}

void GiFeature::removeVolume(VolumeId id)
{
    if (findVolume(id) == nullptr)
    {
        return;
    }
    dropGrids([id](const Grid &g) { return !g.cascade && g.id == id; }, "GiFeature::removeVolume");
}

std::vector<GiFeature::VolumeId> GiFeature::volumeIds() const
{
    std::vector<VolumeId> ids;
    for (const Grid &grid : grids_)
    {
        if (!grid.cascade)
        {
            ids.push_back(grid.id);
        }
    }
    return ids;
}

std::size_t GiFeature::volumeCount() const noexcept
{
    return static_cast<std::size_t>(std::ranges::count_if(grids_, [](const Grid &g) { return !g.cascade; }));
}

const IrradianceVolumeLayout *GiFeature::volume(VolumeId id) const noexcept
{
    const Grid *grid = findVolume(id);
    return grid != nullptr ? &*grid->layout : nullptr;
}

core::Result<IrradianceVolumeData> GiFeature::readVolumeData(VolumeId id)
{
    const Grid *grid = findVolume(id);
    if (grid == nullptr)
    {
        return makeError(ErrorCode::kNotFound, "GiFeature::readVolumeData: unknown irradiance volume");
    }
    return readGrid(*grid);
}

std::uint32_t GiFeature::volumeProbeCount() const noexcept
{
    std::uint32_t total = 0;
    for (const Grid &grid : grids_)
    {
        total += grid.cascade ? 0u : grid.probeCount();
    }
    return total;
}

// ── Cascades ────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<> GiFeature::setCascades(const GiCascadeSettings &settings)
{
    if (auto r = validateCascades(settings); !r)
    {
        return r;
    }
    const GiCascadeSettings before = cascadeSettings_;
    const bool wasActive = cascadesActive();
    cascadeSettings_ = settings;
    const bool layoutChanged = settings.count != before.count || settings.spacing != before.spacing || settings.scale != before.scale ||
                               settings.probesPerAxis != before.probesPerAxis;
    if (!layoutChanged && wasActive == cascadesActive())
    {
        rebuildSchedule(); // seulement keepWithBakedData : cascades capturées ou non
        headerDirty_ = true;
        return {};
    }
    if (auto r = rebuildCascades(); !r)
    {
        cascadeSettings_ = before;
        return r;
    }
    return {};
}

// Revue de la PR #148 : cascades rangées seulement quand elles sont actives ; coupées (données cuites sans `keepWithBakedData`, pas
// de compute), leurs sondes ne comptent plus dans kMaxIrradianceProbes. Les retirer ne peut pas échouer (dropGrids).
core::Result<> GiFeature::rebuildCascades()
{
    if (!cascadesActive())
    {
        dropGrids([](const Grid &g) { return g.cascade; }, "GiFeature: cascades");
        return {};
    }
    std::vector<Grid> grids;
    for (const Grid &grid : grids_)
    {
        if (!grid.cascade)
        {
            grids.push_back(grid);
        }
    }
    float spacing = cascadeSettings_.spacing;
    for (std::uint32_t k = 0; k < cascadeSettings_.count; ++k)
    {
        Grid cascade;
        cascade.uid = nextGridUid_++;
        cascade.level = k;
        cascade.cascade = true;
        cascade.grid = GiCascadeGrid(spacing, cascadeSettings_.probesPerAxis);
        grids.push_back(cascade);
        spacing *= cascadeSettings_.scale;
    }
    return storeGrids(std::move(grids), {});
}

const GiCascadeGrid *GiFeature::cascade(std::uint32_t k) const noexcept
{
    const auto found = std::ranges::find_if(grids_, [k](const Grid &g) { return g.cascade && g.level == k; });
    return found != grids_.end() ? &found->grid : nullptr;
}

std::vector<std::uint32_t> GiFeature::readOrder() const
{
    std::vector<float> cells;
    std::vector<std::uint32_t> index;
    const bool cascadesOn = cascadesActive();
    for (std::uint32_t g = 0; g < grids_.size(); ++g)
    {
        if (grids_[g].cascade && (!cascadesOn || !grids_[g].grid.placed()))
        {
            continue;
        }
        cells.push_back(grids_[g].minCellSize());
        index.push_back(g);
    }
    std::vector<std::uint32_t> order;
    for (const std::uint32_t i : giGridPriority(cells))
    {
        order.push_back(index[i]);
    }
    return order;
}

// Défilement des cascades (M10 bis L12) : chaque cascade recentrée sur la caméra ; les sondes entrées sont vidées sur le GPU (état 0,
// jamais lues avant leur capture), leur première capture est sans hystérésis et l'ordonnanceur ne redemande qu'elles.
core::Result<> GiFeature::scrollCascades(const glm::dvec3 &camera)
{
    stats_.probesScrolled = 0;
    // Plugin éteint : rien n'est capturé, le défilement attend (placement et données gardés ; au retour, le recentrage reprend les
    // tranches entrées depuis, ou toute la cascade après un saut). Cascades coupées : elles ne sont plus rangées (rebuildCascades).
    if (!cascadesActive() || !enabled_)
    {
        return {};
    }
    const std::uint32_t target = scheduleSettings().convergencePasses;
    for (Grid &grid : grids_)
    {
        if (!grid.cascade)
        {
            continue;
        }
        const GiCascadeGrid placement = grid.grid;
        if (!grid.grid.recenter(camera, entered_))
        {
            continue;
        }
        headerDirty_ = true;
        const bool whole = entered_.size() == grid.probeCount();
        // Sondes vidées par suites contiguës (une tranche perpendiculaire à z l'est en entier).
        std::size_t k = 0;
        while (k < entered_.size())
        {
            std::size_t end = k + 1;
            while (end < entered_.size() && entered_[end] == entered_[end - 1] + 1)
            {
                ++end;
            }
            const std::vector<std::byte> zeros(static_cast<std::size_t>(kProbeBytes) * (end - k), std::byte{0});
            if (auto r = data_.update(sizeof(GpuGiHeader) + kProbeBytes * (grid.first + entered_[k]), zeros); !r)
            {
                // Revue de la PR #148 : transfert refusé, des sondes peuvent être à moitié vidées. Ancien placement rendu puis retiré de
                // la lecture : la cascade n'est plus lue et sera reprise en entier (saut) au prochain recentrage réussi.
                grid.grid = placement;
                grid.grid.unplace();
                return r;
            }
            k = end;
        }
        for (const std::uint32_t local : entered_)
        {
            captured_[grid.first + local] = false;
        }
        const auto range = std::ranges::find_if(scheduled_, [&](const ScheduledRange &r) { return r.uid == grid.uid; });
        if (range != scheduled_.end())
        {
            std::vector<std::uint32_t> probes;
            std::vector<glm::vec3> positions;
            probes.reserve(entered_.size());
            positions.reserve(entered_.size());
            for (const std::uint32_t local : entered_)
            {
                probes.push_back(range->start + local);
                positions.push_back(glm::vec3(grid.grid.probePosition(local)));
            }
            // Premier placement ou saut : la cascade converge comme une grille neuve ; tranches entrées : leurs voisines sont déjà
            // convergées, kScrolledProbePasses captures suffisent.
            const std::uint32_t done = whole || target <= kScrolledProbePasses ? 0u : target - kScrolledProbePasses;
            scheduler_.relocate(probes, positions, done);
        }
        stats_.probesScrolled += static_cast<std::uint32_t>(entered_.size());
    }
    stats_.scrolledProbeTotal += stats_.probesScrolled;
    return {};
}

// ── Sondes de reflet ────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<GiFeature::ReflectionProbeId> GiFeature::addReflectionProbe(const ReflectionProbeDesc &desc)
{
    if (auto r = validateReflectionProbe(desc); !r)
    {
        return std::unexpected(r.error());
    }
    for (ReflectionSlot &slot : reflectionSlots_)
    {
        if (!slot.used)
        {
            slot = {.id = nextReflectionId_++, .desc = desc, .used = true, .ready = false, .fresh = false, .changed = true};
            headerDirty_ = true;
            return slot.id;
        }
    }
    return makeError(ErrorCode::kOutOfRange,
                     "GiFeature::addReflectionProbe: at most " + std::to_string(kMaxReflectionProbes) + " reflection probes");
}

void GiFeature::removeReflectionProbe(ReflectionProbeId id)
{
    for (ReflectionSlot &slot : reflectionSlots_)
    {
        if (slot.used && slot.id == id)
        {
            slot = {};
            headerDirty_ = true;
        }
    }
}

std::size_t GiFeature::reflectionProbeCount() const noexcept
{
    return static_cast<std::size_t>(std::ranges::count_if(reflectionSlots_, [](const ReflectionSlot &s) { return s.used; }));
}

core::Result<> GiFeature::setReflectionProbeData(ReflectionProbeId id, const ReflectionProbeData &data)
{
    const auto slot = std::ranges::find_if(reflectionSlots_, [id](const ReflectionSlot &s) { return s.used && s.id == id; });
    if (slot == reflectionSlots_.end())
    {
        return makeError(ErrorCode::kNotFound, "GiFeature::setReflectionProbeData: unknown reflection probe");
    }
    if (!data.consistent() || data.size != settings_.reflectionSize || data.mipLevels != reflectionLevels_)
    {
        return makeError(ErrorCode::kInvalidArgument, "GiFeature::setReflectionProbeData: size " + std::to_string(data.size) + " and " +
                                                          std::to_string(data.mipLevels) + " levels expected to be " +
                                                          std::to_string(settings_.reflectionSize) + " and " +
                                                          std::to_string(reflectionLevels_));
    }
    const auto layer = static_cast<std::uint32_t>(slot - reflectionSlots_.begin());
    for (std::uint32_t level = 0; level < reflectionLevels_; ++level)
    {
        const std::uint32_t side = std::max(data.size >> level, 1u);
        if (auto r = device_.updateTexture(reflections_, {.mipLevel = level, .layer = layer, .size = {side, side, 1}},
                                           std::as_bytes(std::span(data.levels[level])));
            !r)
        {
            return r;
        }
    }
    slot->desc = data.desc;
    slot->ready = true;
    slot->fresh = true; // M10 L6b : chargée, rien à refaire tant que rien ne change
    slot->changed = false;
    headerDirty_ = true;
    return {};
}

core::Result<ReflectionProbeData> GiFeature::readReflectionProbe(ReflectionProbeId id)
{
    const auto slot = std::ranges::find_if(reflectionSlots_, [id](const ReflectionSlot &s) { return s.used && s.id == id; });
    if (slot == reflectionSlots_.end())
    {
        return makeError(ErrorCode::kNotFound, "GiFeature::readReflectionProbe: unknown reflection probe");
    }
    const auto layer = static_cast<std::uint32_t>(slot - reflectionSlots_.begin());
    ReflectionProbeData data;
    data.desc = slot->desc;
    data.size = settings_.reflectionSize;
    data.mipLevels = reflectionLevels_;
    for (std::uint32_t level = 0; level < reflectionLevels_; ++level)
    {
        const std::uint32_t side = std::max(data.size >> level, 1u);
        auto raw = device_.readTexture(reflections_, {.mipLevel = level, .layer = layer, .size = {side, side, 1}});
        if (!raw)
        {
            return std::unexpected(raw.error());
        }
        std::vector<std::uint16_t> halves(raw->size() / sizeof(std::uint16_t));
        std::memcpy(halves.data(), raw->data(), halves.size() * sizeof(std::uint16_t));
        data.levels.push_back(std::move(halves));
    }
    return data;
}

std::vector<GiFeature::ReflectionProbeId> GiFeature::reflectionProbeIds() const
{
    std::vector<ReflectionProbeId> ids;
    for (const ReflectionSlot &slot : reflectionSlots_)
    {
        if (slot.used)
        {
            ids.push_back(slot.id);
        }
    }
    return ids;
}

// ── Réglages ────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<> GiFeature::setSettings(const GiSettings &settings)
{
    if (auto r = validate(settings); !r)
    {
        return r;
    }
    if (!compute_ && settings.dynamicUpdates)
    {
        return makeError(ErrorCode::kUnsupported, "GiFeature::setSettings: no compute shaders, dynamicUpdates must stay false");
    }
    const bool reflectionResize =
        settings.reflectionSize != settings_.reflectionSize || settings.reflectionMipLevels != settings_.reflectionMipLevels;
    // M10 L6b (revue de la PR #94) : seuls les réglages qui changent l'image convergée réveillent la GI ; le budget et
    // l'ordonnancement (probesPerFrame, prioritizeCamera, maxProbeAge, reflectionProbesPerFrame) non. Mêmes réglages
    // réappliqués à chaque image : la GI se rendort quand même (comparaison exacte, voulue).
    GiSettings scheduling = settings;
    scheduling.probesPerFrame = settings_.probesPerFrame;
    scheduling.prioritizeCamera = settings_.prioritizeCamera;
    scheduling.maxProbeAge = settings_.maxProbeAge;
    scheduling.reflectionProbesPerFrame = settings_.reflectionProbesPerFrame;
    scheduling.halfResolution = settings_.halfResolution; // G1312 : les sondes ne changent pas
    const bool changesImage = !(scheduling == settings_);
    const bool capturing = settings.dynamicUpdates != settings_.dynamicUpdates;
    const bool wasActive = cascadesActive();
    const GiSettings before = settings_;
    settings_ = settings;
    if (wasActive != cascadesActive())
    {
        // M10 bis L12 : cascades rangées ou retirées (dynamicUpdates). Échec (quota, mémoire) : réglages d'avant gardés.
        if (auto r = rebuildCascades(); !r)
        {
            settings_ = before;
            return r;
        }
    }
    headerDirty_ = true;
    if (capturing)
    {
        rebuildSchedule(); // M10 bis L12 : grilles capturées ou non (cascades coupées avec des données cuites, A139 Q16)
    }
    if (changesImage)
    {
        wake(); // d'autres réglages, une autre image convergée
    }
    if (reflectionResize)
    {
        return createReflectionTexture();
    }
    return {};
}

void GiFeature::setEnabled(bool enabled) noexcept
{
    if (enabled && !enabled_)
    {
        wake(); // M10 L6b : rien n'a été capturé pendant qu'il était éteint
    }
    enabled_ = enabled;
    headerDirty_ = true;
}

void GiFeature::invalidate() noexcept
{
    scheduler_.restart();
    wake();
    reflectionCursor_ = 0;
}

void GiFeature::wake() noexcept
{
    scheduler_.wake();
    std::ranges::fill(fades_, std::uint16_t{0}); // un nouveau changement à fondre
    for (ReflectionSlot &slot : reflectionSlots_)
    {
        slot.fresh = false;
        slot.changed = true;
    }
    ++stats_.wakeups;
}

void GiFeature::observeScene(const SceneSignature &signature) noexcept
{
    if (!scene_ || *scene_ != signature)
    {
        scene_ = signature;
        sceneChanged_ = true;
    }
}

ProbeScheduleSettings GiFeature::scheduleSettings() const noexcept
{
    return {.budget = settings_.probesPerFrame,
            .mode = settings_.updateMode,
            .convergencePasses = ProbeScheduler::convergencePassesFor(settings_.convergencePasses, settings_.hysteresis),
            // Nombre de captures donné par l'application : il vaut aussi pour une sonde neuve.
            .fadePasses = settings_.convergencePasses == 0 ? ProbeScheduler::fadePassesFor(settings_.hysteresis) : 0u,
            .prioritizeCamera = settings_.prioritizeCamera,
            .maxProbeAge = settings_.maxProbeAge};
}

// Borné par le nombre de sondes : une sonde n'apparaît qu'une fois par lot (gi_project.comp écrit ses SH sans barrière entre sondes).
std::uint32_t GiFeature::batchSize() const noexcept { return std::min(settings_.probesPerFrame, scheduler_.probeCount()); }

// M10 bis L12 : grilles capturées (volumes manuels avec `dynamicUpdates`, cascades actives) : celles de l'ordonnanceur.
bool GiFeature::capturesVolume() const noexcept { return compute_ && enabled_ && !scheduledProbes_.empty(); }

bool GiFeature::capturesReflection() const noexcept
{
    return compute_ && enabled_ && settings_.dynamicUpdates && settings_.reflectionProbesPerFrame > 0 && reflectionProbeCount() > 0;
}

rhi::TextureUsage GiFeature::storageUsage() const noexcept
{
    // Écrites par la projection et le préfiltrage (images de stockage) ; sans compute, seulement envoyées et lues.
    return compute_ ? rhi::TextureUsage::kSampled | rhi::TextureUsage::kStorage : rhi::TextureUsage::kSampled;
}

bool GiFeature::wantsSceneGeometry() const noexcept { return capturesVolume() || capturesReflection(); }

std::uint32_t GiFeature::halfLightingTiles() const noexcept
{
    return enabled_ && compute_ && settings_.halfResolution && !grids_.empty() ? halfTileBit(kHalfGiTile) : 0;
}

std::vector<Define> GiFeature::shaderDefines() const
{
    std::vector<Define> defines = enabled_ ? giDefines() : std::vector<Define>{};
    if (halfLightingTiles() != 0)
    {
        defines.emplace_back("OROSMO_GI_HALF", "1");
    }
    return defines;
}

glm::vec3 GiFeature::relative(const glm::vec3 &world) const noexcept { return glm::vec3(glm::dvec3(world) - shaderOrigin_); }

glm::vec3 GiFeature::relative(const glm::dvec3 &world) const noexcept { return glm::vec3(world - shaderOrigin_); }

GpuGiHeader GiFeature::gpuHeader() const noexcept
{
    GpuGiHeader header{};
    // M10 bis L12 : grilles dans l'ordre de lecture (la plus fine d'abord, puis l'ordre d'ajout). Un volume manuel : mêmes valeurs
    // qu'en L6 (origine relative à celle des shaders en simple précision depuis la boîte, décalages en part de la plus petite cellule).
    // Au plus kMaxGiGrids grilles (8 volumes, 4 cascades : addVolume et validateCascades le garantissent) ; bornée ici aussi pour
    // ne jamais écrire hors du tableau (revue de la PR #148).
    const std::vector<std::uint32_t> order = readOrder();
    const std::size_t used = std::min(order.size(), header.volumes.size());
    for (std::size_t k = 0; k < used; ++k)
    {
        const Grid &grid = grids_[order[k]];
        GpuGiVolume &v = header.volumes[k];
        const float minCell = grid.minCellSize();
        const glm::vec3 origin = grid.cascade ? relative(grid.boxMin()) : relative(grid.layout->desc().boxMin);
        v.origin = glm::vec4(origin, enabled_ ? settings_.intensity : 0.0f);
        v.cell = glm::vec4(grid.cellSize(), settings_.normalBias * minCell);
        v.bias = glm::vec4(settings_.viewBias * minCell, 0.5f * minCell, 0.0f, 0.0f);
        v.counts = glm::ivec4(glm::ivec3(grid.counts()), static_cast<int>(grid.first));
        v.scroll = grid.cascade ? glm::ivec4(grid.grid.scroll(), 0) : glm::ivec4(0);
    }
    header.volumeInfo = glm::vec4(static_cast<float>(used), 0.0f, 1.0f / static_cast<float>(visibilitySize_.x),
                                  1.0f / static_cast<float>(visibilitySize_.y));
    std::uint32_t count = 0;
    for (std::uint32_t i = 0; i < kMaxReflectionProbes; ++i)
    {
        const ReflectionSlot &slot = reflectionSlots_[i];
        if (!slot.used)
        {
            continue;
        }
        count = i + 1;
        header.reflectionPosition[i] = glm::vec4(relative(slot.desc.position), static_cast<float>(i));
        header.reflectionBoxMin[i] = glm::vec4(relative(slot.desc.boxMin), slot.desc.blendDistance);
        header.reflectionBoxMax[i] = glm::vec4(relative(slot.desc.boxMax), slot.ready ? 1.0f : 0.0f);
    }
    header.reflection = glm::vec4(static_cast<float>(count), static_cast<float>(reflectionLevels_ - 1),
                                  enabled_ ? settings_.reflectionIntensity : 0.0f, 0.0f);
    return header;
}

core::Result<> GiFeature::writeHeader()
{
    if (!headerDirty_)
    {
        return {};
    }
    const GpuGiHeader header = gpuHeader();
    if (auto r = data_.update(0, asBytes(header)); !r)
    {
        return r;
    }
    headerDirty_ = false;
    return {};
}

// Part de l'ancienne valeur gardée par la capture de cette image (décidée ici, pas par l'état lu sur le GPU) ; compte la capture.
float GiFeature::captureHysteresis(std::uint32_t probe, std::uint32_t passes) noexcept
{
    if (!captured_[probe]) // jamais capturée : prise telle quelle, et les suivantes aussi (rien à fondre)
    {
        captured_[probe] = true;
        fades_[probe] = kNoFade;
        return 0.0f;
    }
    if (settings_.updateMode == GiUpdateMode::kContinuous)
    {
        return settings_.hysteresis; // sans fin : filtre temporel ordinaire
    }
    const std::uint16_t done = fades_[probe];
    fades_[probe] = done == kNoFade ? done : static_cast<std::uint16_t>(done + 1);
    return done == kNoFade ? 0.0f : ProbeScheduler::fadeHysteresis(done, passes, settings_.hysteresis);
}

// Sonde de reflet à capturer à cette image, tour à tour. kContinuous : toujours une (L6). kOnChange : d'abord celles que la scène a
// changées depuis leur capture ; puis, pendant que la grille se met à jour, une toutes les kReflectionDriftFrames images (seuls ses
// rebonds avancent) ; grille endormie : celles qui n'ont pas été reprises depuis sa dernière capture, une fois chacune, puis plus rien.
std::optional<std::uint32_t> GiFeature::chooseReflection(bool gridUpdating) noexcept
{
    ++reflectionWait_;
    const bool always = settings_.updateMode == GiUpdateMode::kContinuous || (gridUpdating && reflectionWait_ >= kReflectionDriftFrames);
    const auto next = [&](auto &&wanted) -> std::optional<std::uint32_t>
    {
        for (std::uint32_t k = 0; k < kMaxReflectionProbes; ++k)
        {
            const std::uint32_t slot = (reflectionCursor_ + k) % kMaxReflectionProbes;
            if (reflectionSlots_[slot].used && wanted(reflectionSlots_[slot]))
            {
                reflectionCursor_ = (slot + 1) % kMaxReflectionProbes;
                reflectionWait_ = 0;
                return slot;
            }
        }
        return std::nullopt;
    };
    if (auto changed = next([&](const ReflectionSlot &s) { return always || s.changed; }))
    {
        return changed;
    }
    return gridUpdating ? std::nullopt : next([](const ReflectionSlot &s) { return !s.fresh; });
}

// ── Image ───────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<> GiFeature::prepare(const FrameData &frame)
{
    // Même origine que les positions vues par les shaders (IblFeature::prepare) : caméra en rendu relatif, 0 sinon.
    const glm::dvec3 world = glm::dvec3(glm::vec3(frame.cameraWorldHigh)) + glm::dvec3(glm::vec3(frame.cameraWorldLow));
    const glm::dvec3 origin = world - glm::dvec3(glm::vec3(frame.cameraRelativeOrigin));
    if (origin != shaderOrigin_)
    {
        shaderOrigin_ = origin;
        headerDirty_ = true;
    }
    batch_.clear();
    batchPositions_.clear();
    reflectionSlot_.reset();
    stats_.probesCaptured = 0;
    stats_.reflectionsCaptured = 0;
    stats_.drawsRecorded = 0;
    captureCollected_ = false;
    stats_.framesPerSweep = 0;
    stats_.largestProbeGap = 0;

    // M10 L6b : un changement de la scène captée (résumé du renderer) ouvre ou relance une phase de mise à jour.
    if (sceneChanged_)
    {
        sceneChanged_ = false;
        if (capturesVolume() || capturesReflection())
        {
            wake();
        }
    }

    // M10 bis L12 : cascades recentrées sur la caméra (seules les tranches entrées sont à recapturer).
    if (auto r = scrollCascades(world); !r)
    {
        return r;
    }
    stats_.grids = static_cast<std::uint32_t>(readOrder().size());

    if (capturesVolume())
    {
        const std::uint32_t count = scheduler_.probeCount();
        const ProbeScheduleSettings schedule = scheduleSettings();
        float unit = 0.0f;
        for (const Grid &grid : grids_)
        {
            unit = capturesGrid(grid) && (unit == 0.0f || grid.minCellSize() < unit) ? grid.minCellSize() : unit;
        }
        // Caméra de l'image : position monde, visée -Z de la vue (invView : rotation de la caméra, aussi en rendu relatif).
        const glm::vec3 back(frame.invView[2]);
        const float backLength = glm::length(back);
        const ProbeScheduleView view{.position = glm::vec3(world),
                                     .forward = backLength > 0.0f ? -back / backLength : glm::vec3(0.0f, 0.0f, -1.0f),
                                     .unit = unit > 0.0f ? unit : 1.0f};
        // Un seul budget pour toutes les grilles capturées (M10 bis L12) ; chaque sonde une fois au plus (invariant de
        // gi_project.comp).
        scheduler_.select(schedule, view, batch_);
        const auto n = static_cast<std::uint32_t>(batch_.size());
        if (n > 0)
        {
            ProjectBlock block{};
            block.params =
                glm::vec4(static_cast<float>(settings_.captureResolution), momentCosine(settings_), settings_.depthSharpness, 0.0f);
            block.info = glm::uvec4(n, 0, 0, 0);
            for (std::uint32_t k = 0; k < n; ++k)
            {
                const std::uint32_t index = scheduledProbes_[batch_[k]];
                const auto grid =
                    std::ranges::find_if(grids_, [index](const Grid &g) { return index >= g.first && index < g.first + g.probeCount(); });
                batchPositions_.push_back(relative(grid->probePosition(index - grid->first)));
                block.probes[k / 4][k % 4] = index;
                block.maxDistances[k / 4][k % 4] = grid->maxVisibilityDistance();
                block.hysteresis[k / 4][k % 4] = captureHysteresis(index, schedule.convergencePasses);
            }
            if (auto r = projectParams_.update(0, asBytes(block)); !r)
            {
                return r;
            }
        }
        const std::uint32_t perFrame = std::max(batchSize(), 1u);
        stats_.probesCaptured = n;
        stats_.probeUpdates += n;
        stats_.framesPerSweep = (count + perFrame - 1) / perFrame;
        stats_.pendingProbes = scheduler_.pendingCount();
        stats_.largestProbeGap = scheduler_.lastLargestGap();
        stats_.maxProbeAge = ProbeScheduler::effectiveMaxAge(schedule, count);
        stats_.convergencePasses = schedule.convergencePasses;
    }
    else
    {
        stats_.pendingProbes = 0;
    }

    bool reflectionsPending = false;
    if (capturesReflection())
    {
        const bool gridUpdating = !batch_.empty();
        reflectionSlot_ = chooseReflection(gridUpdating);
        if (gridUpdating)
        {
            for (ReflectionSlot &slot : reflectionSlots_)
            {
                slot.fresh = false; // la grille change : chaque sonde de reflet sera reprise une fois après elle
            }
        }
        if (reflectionSlot_)
        {
            if (auto r = updateFilterSamples(); !r)
            {
                return r;
            }
            const float faceSize = static_cast<float>(settings_.reflectionCaptureResolution);
            const float atlasWidth = faceSize * static_cast<float>(kCaptureFaces);
            for (std::uint32_t level = 0; level < reflectionLevels_; ++level)
            {
                const FilterLevel &samples = filterLevels_[level];
                const FilterBlock block{{static_cast<float>(samples.first),
                                         static_cast<float>(std::max(settings_.reflectionSize >> level, 1u)),
                                         static_cast<float>(samples.count), faceSize},
                                        {static_cast<float>(*reflectionSlot_), 1.0f / atlasWidth, 1.0f / faceSize, samples.inverseWeight}};
                if (auto r = filterParams_[level].update(0, asBytes(block)); !r)
                {
                    return r;
                }
            }
            // Capturée et préfiltrée dans cette image, avant la passe de scène qui la lit.
            if (!reflectionSlots_[*reflectionSlot_].ready)
            {
                reflectionSlots_[*reflectionSlot_].ready = true;
                headerDirty_ = true;
            }
            reflectionSlots_[*reflectionSlot_].fresh = !gridUpdating;
            reflectionSlots_[*reflectionSlot_].changed = false;
            stats_.reflectionsCaptured = 1;
            ++stats_.reflectionUpdates;
        }
        reflectionsPending = settings_.updateMode == GiUpdateMode::kContinuous ||
                             std::ranges::any_of(reflectionSlots_, [](const ReflectionSlot &s) { return s.used && !s.fresh; });
    }
    stats_.updating = (capturesVolume() && scheduler_.active()) || reflectionsPending;
    return writeHeader();
}

std::optional<std::uint64_t> GiFeature::passSignature() const
{
    std::uint64_t signature = mixPassSignature(0, std::uint64_t{enabled_});
    if (!enabled_)
    {
        return signature;
    }
    signature = mixPassSignature(signature, data_.handle());
    signature = mixPassSignature(signature, visibility_);
    signature = mixPassSignature(signature, reflections_);
    signature = mixPassSignature(signature, std::uint64_t{capturesVolume()});
    signature = mixPassSignature(signature, std::uint64_t{batch_.size()}); // M10 L6b : 0 quand rien n'est capturé
    signature = mixPassSignature(signature, std::uint64_t{settings_.captureResolution});
    signature = mixPassSignature(signature, std::uint64_t{reflectionSlot_.has_value()});
    signature = mixPassSignature(signature, std::uint64_t{settings_.reflectionCaptureResolution});
    signature = mixPassSignature(signature, std::uint64_t{halfLightingTiles()});
    return mixPassSignature(signature, std::uint64_t{reflectionLevels_});
}

void GiFeature::frameEnded() noexcept { frameGroups_.frameEnded(); }

core::Result<rhi::BindGroupHandle> GiFeature::frameGroup(const rhi::BindGroupDesc &desc) { return frameGroups_.get(device_, desc); }

core::Result<std::shared_ptr<ShaderProgram>> GiFeature::captureProgram(std::uint32_t variant)
{
    if (auto found = capturePrograms_.find(variant); found != capturePrograms_.end())
    {
        return found->second;
    }
    std::vector<Define> defines;
    const std::pair<std::uint32_t, const char *> names[] = {{kVariantUv, "OROSMO_GI_CAPTURE_UV"},
                                                            {kVariantColor4, "OROSMO_GI_CAPTURE_COLOR4"},
                                                            {kVariantAlbedoMap, "OROSMO_GI_CAPTURE_ALBEDO_MAP"},
                                                            {kVariantPbr, "OROSMO_GI_CAPTURE_PBR"},
                                                            {kVariantShadows, "OROSMO_SHADOWS"},
                                                            {kVariantIbl, "OROSMO_IBL"},
                                                            {kVariantTangent, "OROSMO_GI_CAPTURE_TANGENT"},
                                                            {kVariantTable, "OROSMO_DRAW_TABLE"}};
    for (const auto &[bit, name] : names)
    {
        if ((variant & bit) != 0)
        {
            defines.push_back({name, "1"});
        }
    }
    auto program = library_.loadGraphics(shaderDirectory_ / "gi_capture.vert", shaderDirectory_ / "gi_capture.frag", defines);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    capturePrograms_.emplace(variant, *program);
    return *program;
}

core::Result<rhi::PipelineHandle> GiFeature::capturePipeline(const SceneGeometryDraw &draw)
{
    if (draw.mesh == nullptr || !hasAttribute(*draw.mesh, 0, rhi::VertexFormat::kFloat3) ||
        !hasAttribute(*draw.mesh, 1, rhi::VertexFormat::kFloat3))
    {
        return rhi::PipelineHandle{};
    }
    std::uint32_t variant = iblPresent_ ? kVariantIbl : 0u;
    if (hasAttribute(*draw.mesh, 2, rhi::VertexFormat::kFloat2))
    {
        variant |= kVariantUv;
        variant |= draw.albedoMap ? kVariantAlbedoMap : 0u;
    }
    else if (!hasAttribute(*draw.mesh, 2, rhi::VertexFormat::kFloat3))
    {
        return rhi::PipelineHandle{}; // ni couleur ni coordonnées de texture : dessin que la capture ne sait pas rejouer
    }
    if (hasAttribute(*draw.mesh, 3, rhi::VertexFormat::kFloat4))
    {
        variant |= kVariantTangent;
    }
    if (hasAttribute(*draw.mesh, 4, rhi::VertexFormat::kFloat4))
    {
        variant |= kVariantColor4;
    }
    // Une autre entrée (os, poids...) : disposition que la capture ne connaît pas, dessin ignoré.
    const auto known = [&](const rhi::VertexAttribute &a)
    {
        return a.binding == 0 && (a.location <= 2 || (a.location == 3 && (variant & kVariantTangent) != 0) ||
                                  (a.location == 4 && (variant & kVariantColor4) != 0));
    };
    if (!std::ranges::all_of(draw.mesh->vertexAttributes(), known))
    {
        return rhi::PipelineHandle{};
    }
    variant |= draw.pbrMaterial ? kVariantPbr : 0u;
    variant |= draw.shadows ? kVariantShadows : 0u;
    variant |= captureTable_ ? kVariantTable : 0u;
    auto program = captureProgram(variant);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    GraphicsState state;
    state.vertexBuffers = draw.mesh->vertexBuffers();
    state.vertexAttributes = draw.mesh->vertexAttributes();
    if (captureTable_)
    {
        state.vertexBuffers.push_back(
            {.binding = kRowBinding, .stride = sizeof(std::uint32_t), .stepRate = rhi::VertexStepRate::kInstance});
        state.vertexAttributes.push_back(
            {.location = kRowLocation, .binding = kRowBinding, .format = rhi::VertexFormat::kUint1, .offset = 0});
    }
    state.raster.cull = rhi::CullMode::kNone; // les faces arrière comptent (sondes dans un objet)
    state.raster.frontFace = draw.frontFace;
    state.depth = {true, true, rhi::CompareOp::kGreater}; // reverse-Z
    state.colorTargets.assign(1, rhi::ColorTargetState{.format = kCaptureFormat});
    state.depthFormat = kCaptureDepthFormat;
    state.debugName = "gi.capture";
    return pipelines_.graphics(**program, state);
}

// Dessins de l'image rangés par état, dans l'ordre de leur première apparition : les captures ne relient presque rien d'un dessin à
// l'autre.
core::Result<> GiFeature::collectCaptureDraws(const FrameResources &frame)
{
    captureStates_.clear();
    captureDraws_.clear();
    captureUnsorted_.clear();
    captureMemos_.clear();
    captureTable_ = !frame.modelTable.isNull() && frame.modelRowBytes != 0;
    if (frame.geometry == nullptr || frame.modelGroup.isNull())
    {
        return {};
    }
    constexpr std::size_t kRecent = 8;
    std::uint32_t lastRow = 0;
    for (const SceneGeometryDraw &draw : *frame.geometry)
    {
        const auto known = [&](const CaptureMemo &m)
        {
            return m.albedoMap == draw.albedoMap && m.pbrMaterial == draw.pbrMaterial && m.shadows == draw.shadows &&
                   m.frontFace == draw.frontFace && sameVertexLayouts(m.layouts, *draw.mesh);
        };
        rhi::PipelineHandle pipeline;
        const std::size_t recent = std::min(captureMemos_.size(), kRecent);
        const auto memo = draw.mesh == nullptr
                              ? captureMemos_.end()
                              : std::find_if(captureMemos_.end() - static_cast<std::ptrdiff_t>(recent), captureMemos_.end(), known);
        if (memo != captureMemos_.end())
        {
            pipeline = memo->pipeline;
        }
        else
        {
            auto made = capturePipeline(draw);
            if (!made)
            {
                return std::unexpected(made.error());
            }
            pipeline = *made;
            if (draw.mesh != nullptr)
            {
                captureMemos_.push_back({draw.mesh->layouts(), draw.albedoMap, draw.pbrMaterial, draw.shadows, draw.frontFace, pipeline});
            }
        }
        if (pipeline.isNull())
        {
            continue; // dessin que la capture ne sait pas rejouer
        }
        const std::uint32_t state = captureStates_.add({pipeline, draw.materialGroup, draw.mesh->vertexBuffer(), draw.mesh->indexBuffer()});
        captureUnsorted_.push_back({draw.bounds, state, draw.mesh->indexCount(), draw.mesh->vertexOffset(), draw.modelOffset});
        lastRow = captureTable_ ? std::max(lastRow, draw.modelOffset / frame.modelRowBytes) : 0u;
    }
    captureStates_.arrange(captureUnsorted_, captureDraws_);
    const std::uint64_t rowBytes = (std::uint64_t{lastRow} + 1) * sizeof(std::uint32_t);
    if (captureTable_ && !captureDraws_.empty() && (!rowNumbers_.valid() || rowNumbers_.size() < rowBytes))
    {
        std::vector<std::uint32_t> rows(std::bit_ceil(std::max<std::size_t>(lastRow + 1, 256)));
        std::iota(rows.begin(), rows.end(), 0u);
        rhi::BufferDesc desc;
        desc.size = rows.size() * sizeof(std::uint32_t);
        desc.usage = rhi::BufferUsage::kVertex;
        desc.debugName = "gi.capture.rows";
        auto buffer = GpuBuffer::create(device_, desc, std::as_bytes(std::span(rows)));
        if (!buffer)
        {
            return std::unexpected(buffer.error());
        }
        rowNumbers_ = std::move(*buffer); // l'ancien est détruit une fois les images en vol finies (RHI)
    }
    return {};
}

core::Result<> GiFeature::recordCapture(RenderPassContext &ctx, std::span<const glm::vec3> probes, std::uint32_t size)
{
    const FrameResources *frame = ctx.frame();
    if (frame == nullptr || frame->group.isNull())
    {
        return makeError(ErrorCode::kInvalidArgument, ctx.passName() + ": the frame has no group 0 (lights, FrameData)");
    }
    GraphicsState skyState;
    skyState.raster.cull = rhi::CullMode::kNone;
    skyState.depth = {true, false, rhi::CompareOp::kGreaterEqual}; // au plan lointain (0) : seulement là où rien n'a été dessiné
    skyState.colorTargets.assign(1, rhi::ColorTargetState{.format = kCaptureFormat});
    skyState.depthFormat = kCaptureDepthFormat;
    skyState.debugName = "gi.sky";
    auto sky = pipelines_.graphics(*skyPrograms_[iblPresent_ ? 1 : 0], skyState);
    if (!sky)
    {
        return std::unexpected(sky.error());
    }
    if (!captureCollected_)
    {
        if (auto r = collectCaptureDraws(*frame); !r)
        {
            return r;
        }
        captureCollected_ = true;
    }
    stats_.drawsReplayed = static_cast<std::uint32_t>(captureDraws_.size());

    rhi::CommandEncoder &e = ctx.encoder();
    const glm::mat4 projection = captureProjection(settings_.nearPlane);
    e.setBindGroup(0, frame->group); // gardé d'un pipeline à l'autre
    if (captureTable_ && !captureDraws_.empty())
    {
        e.setBindGroup(2, frame->modelTable);
        e.setVertexBuffer(kRowBinding, rowNumbers_.handle());
    }
    std::uint32_t bound = std::numeric_limits<std::uint32_t>::max(); // état lié, dans captureStates_
    for (std::size_t row = 0; row < probes.size(); ++row)
    {
        for (std::vector<std::uint32_t> &draws : captureFaces_)
        {
            draws.clear();
        }
        for (std::uint32_t d = 0; d < captureDraws_.size(); ++d)
        {
            const Aabb &box = captureDraws_[d].bounds;
            const std::uint32_t faces = box.valid() ? captureFaceMask(box, probes[row], size, settings_.nearPlane) : kAllFaces;
            for (std::uint32_t rest = faces; rest != 0; rest &= rest - 1)
            {
                captureFaces_[static_cast<std::size_t>(std::countr_zero(rest))].push_back(d);
            }
        }
        for (std::uint32_t face = 0; face < kCaptureFaces; ++face)
        {
            const std::vector<std::uint32_t> &draws = captureFaces_[face];
            if (draws.empty())
            {
                continue;
            }
            // Une seule mise à jour des push constants par face : elles restent d'un pipeline à l'autre (RHI), et OpenGL les envoie
            // par un tampon dont chaque mise à jour coûte.
            const CapturePush push{projection * captureFaceView(face, probes[row]), glm::vec4(probes[row], static_cast<float>(face))};
            const std::uint32_t x = face * size;
            const std::uint32_t y = static_cast<std::uint32_t>(row) * size;
            e.setViewport({.x = static_cast<float>(x),
                           .y = static_cast<float>(y),
                           .width = static_cast<float>(size),
                           .height = static_cast<float>(size)});
            e.setScissor({.x = static_cast<std::int32_t>(x), .y = static_cast<std::int32_t>(y), .width = size, .height = size});
            e.setPushConstants(asBytes(push));
            stats_.drawsRecorded += static_cast<std::uint32_t>(draws.size());
            for (std::size_t k = 0; k < draws.size();)
            {
                const CaptureDraw &draw = captureDraws_[draws[k]];
                if (draw.state != bound)
                {
                    bound = draw.state;
                    const CaptureState &state = captureStates_[bound];
                    e.setPipeline(state.pipeline);
                    if (!state.material.isNull())
                    {
                        e.setBindGroup(1, state.material);
                    }
                    e.setVertexBuffer(0, state.vertices);
                    e.setIndexBuffer(state.indices, rhi::IndexType::kUint32);
                }
                if (!captureTable_)
                {
                    e.setBindGroup(2, frame->modelGroup, std::span(&draw.modelOffset, 1));
                    e.drawIndexed(draw.indexCount, 1, 0, draw.baseVertex);
                    ++k;
                    continue;
                }
                // Mêmes sommets et lignes qui se suivent (maillage dessiné plusieurs fois) : un appel à instances.
                std::uint32_t instances = 1;
                const auto follows = [&](const CaptureDraw &next)
                {
                    return next.state == draw.state && next.baseVertex == draw.baseVertex && next.indexCount == draw.indexCount &&
                           next.modelOffset == draw.modelOffset + instances * frame->modelRowBytes;
                };
                while (k + instances < draws.size() && follows(captureDraws_[draws[k + instances]]))
                {
                    ++instances;
                }
                e.drawIndexed(draw.indexCount, instances, 0, draw.baseVertex, draw.modelOffset / frame->modelRowBytes);
                k += instances;
            }
        }
    }
    // Le ciel, en un seul dessin pour tout l'atlas (gi_sky.frag retrouve la face de chaque texel), derrière la géométrie.
    const auto rows = static_cast<std::uint32_t>(probes.size());
    e.setViewport({.width = static_cast<float>(kCaptureFaces * size), .height = static_cast<float>(rows * size)});
    e.setScissor({.width = kCaptureFaces * size, .height = rows * size});
    e.setPushConstants(asBytes(CapturePush{glm::mat4(1.0f), glm::vec4(0.0f, 0.0f, 0.0f, static_cast<float>(rows))}));
    e.setPipeline(*sky);
    e.draw(3);
    return {};
}

core::Result<> GiFeature::recordProjection(RenderPassContext &ctx, RgTexture atlas)
{
    if (batch_.empty())
    {
        return {};
    }
    auto pipeline = pipelines_.compute(*projectProgram_);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    rhi::BindGroupDesc desc;
    desc.debugName = "gi.project";
    desc.entries = {
        {.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(atlas), .sampler = linearSampler_},
        {.binding = 1, .type = rhi::BindingType::kStorageBuffer, .buffer = data_.handle()},
        {.binding = 2, .type = rhi::BindingType::kStorageImage, .texture = visibility_},
        {.binding = 3, .type = rhi::BindingType::kUniformBuffer, .buffer = projectParams_.handle(), .size = sizeof(ProjectBlock)}};
    auto group = frameGroup(desc);
    if (!group)
    {
        return std::unexpected(group.error());
    }
    rhi::CommandEncoder &e = ctx.encoder();
    e.bindComputePipeline(*pipeline);
    e.setBindGroup(0, *group);
    e.dispatch(static_cast<std::uint32_t>(batch_.size()), kProjectTasks, 1);
    return {};
}

core::Result<> GiFeature::recordReflectionFilter(RenderPassContext &ctx, RgTexture atlas)
{
    if (!reflectionSlot_)
    {
        return {};
    }
    auto pipeline = pipelines_.compute(*filterProgram_);
    if (!pipeline)
    {
        return std::unexpected(pipeline.error());
    }
    rhi::CommandEncoder &e = ctx.encoder();
    const rhi::TextureHandle source = ctx.texture(atlas);
    e.generateMips(source); // niveaux de la capture : lus selon l'angle solide des échantillons GGX
    for (std::uint32_t level = 0; level < reflectionLevels_; ++level)
    {
        rhi::BindGroupDesc desc;
        desc.debugName = "gi.reflection.filter";
        desc.entries = {
            {.binding = 0, .type = rhi::BindingType::kSampledTexture, .texture = source, .sampler = mipSampler_},
            {.binding = 1, .type = rhi::BindingType::kStorageImage, .texture = reflections_, .mipLevel = level},
            {.binding = 2, .type = rhi::BindingType::kUniformBuffer, .buffer = filterParams_[level].handle(), .size = sizeof(FilterBlock)},
            {.binding = 3, .type = rhi::BindingType::kStorageBuffer, .buffer = filterSamples_.handle()}};
        auto group = frameGroup(desc);
        if (!group)
        {
            return std::unexpected(group.error());
        }
        const std::uint32_t side = std::max(settings_.reflectionSize >> level, 1u);
        e.bindComputePipeline(*pipeline);
        e.setBindGroup(0, *group);
        e.dispatch(groupsFor(side, kFilterWorkgroup), groupsFor(side, kFilterWorkgroup), 1);
    }
    return {};
}

core::Result<> GiFeature::declareHalfLighting(RenderGraphBuilder &builder, const HalfLightingTargets &targets)
{
    if (halfProgram_ == nullptr)
    {
        auto program = library_.loadCompute(shaderDirectory_ / "gi_half.comp");
        if (!program)
        {
            return std::unexpected(program.error());
        }
        halfProgram_ = *program;
    }
    // Les données de la grille (écrites par « gi.project ») sont déclarées lues dans declarePasses, qui les importe.
    builder.graph()
        .addPass(kHalfPass, PassType::kGeneric,
                 [this, targets](RenderPassContext &ctx) -> core::Result<>
                 {
                     if (ctx.frame() == nullptr || ctx.frame()->group.isNull())
                     {
                         return makeError(ErrorCode::kInvalidArgument, "gi.half: the frame has no group 0 (FrameData)");
                     }
                     auto pipeline = pipelines_.compute(*halfProgram_);
                     if (!pipeline)
                     {
                         return std::unexpected(pipeline.error());
                     }
                     rhi::BindGroupDesc desc;
                     desc.debugName = "gi.half";
                     desc.entries = {{.binding = 0,
                                      .type = rhi::BindingType::kSampledTexture,
                                      .texture = ctx.texture(targets.depth),
                                      .sampler = targets.sampler},
                                     {.binding = 1,
                                      .type = rhi::BindingType::kSampledTexture,
                                      .texture = ctx.texture(targets.normals),
                                      .sampler = targets.sampler},
                                     {.binding = 2, .type = rhi::BindingType::kStorageImage, .texture = ctx.texture(targets.target)}};
                     auto group = frameGroup(desc);
                     if (!group)
                     {
                         return std::unexpected(group.error());
                     }
                     const HalfLightingPush push = halfLightingPush(targets.tileSize, kHalfGiTile);
                     rhi::CommandEncoder &e = ctx.encoder();
                     e.bindComputePipeline(*pipeline);
                     e.setBindGroup(0, ctx.frame()->group);
                     e.setBindGroup(1, *group);
                     e.setPushConstants(std::as_bytes(std::span(&push, 1)));
                     e.dispatch(groupsFor(targets.tileSize.width, kHalfWorkgroup), groupsFor(targets.tileSize.height, kHalfWorkgroup), 1);
                     return {};
                 })
        .read(targets.depth)
        .read(targets.normals)
        .write(targets.target);
    return {};
}

core::Result<> GiFeature::declarePasses(RenderGraphBuilder &builder)
{
    if (!enabled_)
    {
        return {};
    }
    if (auto r = builder.addFrameBinding({.binding = kGiDataBinding, .type = rhi::BindingType::kStorageBuffer, .buffer = data_.handle()});
        !r)
    {
        return r;
    }
    if (auto r = builder.addFrameBinding({.binding = kGiVisibilityBinding,
                                          .type = rhi::BindingType::kSampledTexture,
                                          .texture = visibility_,
                                          .sampler = linearSampler_});
        !r)
    {
        return r;
    }
    if (auto r = builder.addFrameBinding(
            {.binding = kGiReflectionBinding, .type = rhi::BindingType::kSampledTexture, .texture = reflections_, .sampler = mipSampler_});
        !r)
    {
        return r;
    }
    iblPresent_ = builder.hasFrameBinding(kIblEnvironmentBinding) && builder.hasFrameBinding(kIblBrdfLutBinding) &&
                  builder.hasFrameBinding(kIblParamsBinding);

    RenderGraph &graph = builder.graph();
    const RgBuffer data = graph.importBuffer("gi.data", data_.handle(), {.size = data_.size(), .usage = rhi::BufferUsage::kStorage});
    const glm::uvec2 atlasSize = visibilitySize_;
    const RgTexture visibility = graph.importTexture(
        "gi.visibility", visibility_, {.format = kCaptureFormat, .size = {atlasSize.x, atlasSize.y}, .usage = storageUsage()});
    const RgTexture reflections = graph.importTexture("gi.reflections", reflections_,
                                                      {.format = kCaptureFormat,
                                                       .size = {settings_.reflectionSize, settings_.reflectionSize},
                                                       .mipLevels = reflectionLevels_,
                                                       .usage = storageUsage()});
    const RgTexture shadowAtlas = graph.findTexture("shadow.atlas");
    shadowAtlas_ = shadowAtlas.valid();

    if (capturesVolume() && !batch_.empty())
    {
        const std::uint32_t size = settings_.captureResolution;
        const rhi::Extent2D extent{size * kCaptureFaces, size * static_cast<std::uint32_t>(batch_.size())};
        const RgTexture atlas = graph.createTexture("gi.capture.color", {.format = kCaptureFormat, .size = extent});
        const RgTexture depth = graph.createTexture(
            "gi.capture.depth", {.format = kCaptureDepthFormat, .size = extent, .usage = rhi::TextureUsage::kRenderTarget});
        auto capture = graph.addPass("gi.capture", PassType::kRaster, [this](RenderPassContext &ctx)
                                     { return recordCapture(ctx, batchPositions_, settings_.captureResolution); });
        // Elle lit aussi la grille de l'image précédente (groupe 0) : non déclaré, sinon elle suivrait la projection de cette image.
        capture.writeColor(atlas, rhi::LoadOp::kClear, {0.0f, 0.0f, 0.0f, 0.0f}).writeDepth(depth, rhi::LoadOp::kClear, 0.0f);
        if (shadowAtlas.valid())
        {
            capture.read(shadowAtlas);
        }
        graph.addPass("gi.project", PassType::kGeneric, [this, atlas](RenderPassContext &ctx) { return recordProjection(ctx, atlas); })
            .read(atlas)
            .write(data)
            .write(visibility);
    }
    if (reflectionSlot_)
    {
        const std::uint32_t size = settings_.reflectionCaptureResolution;
        const rhi::Extent2D extent{size * kCaptureFaces, size};
        const RgTexture atlas =
            graph.createTexture("gi.reflection.color", {.format = kCaptureFormat, .size = extent, .mipLevels = fullMipChain(extent.width)});
        const RgTexture depth = graph.createTexture(
            "gi.reflection.depth", {.format = kCaptureDepthFormat, .size = extent, .usage = rhi::TextureUsage::kRenderTarget});
        auto capture = graph.addPass("gi.reflection.capture", PassType::kRaster,
                                     [this](RenderPassContext &ctx) -> core::Result<>
                                     {
                                         if (!reflectionSlot_)
                                         {
                                             return {};
                                         }
                                         const glm::vec3 position = relative(reflectionSlots_[*reflectionSlot_].desc.position);
                                         return recordCapture(ctx, std::span(&position, 1), settings_.reflectionCaptureResolution);
                                     });
        // Elle lit aussi la grille de l'image précédente (groupe 0) : non déclaré, sinon elle suivrait la projection de cette image.
        capture.writeColor(atlas, rhi::LoadOp::kClear, {0.0f, 0.0f, 0.0f, 0.0f}).writeDepth(depth, rhi::LoadOp::kClear, 0.0f);
        if (shadowAtlas.valid())
        {
            capture.read(shadowAtlas);
        }
        graph
            .addPass("gi.reflection.filter", PassType::kGeneric,
                     [this, atlas](RenderPassContext &ctx) { return recordReflectionFilter(ctx, atlas); })
            .read(atlas)
            .write(atlas)
            .write(reflections);
    }
    if (auto half = graph.pass(kHalfPass)) // G1312 : après la projection de cette image, comme la scène
    {
        half->readFinal(data).readFinal(visibility);
    }
    builder.addSceneInput(data);
    builder.addSceneInput(visibility);
    builder.addSceneInput(reflections);
    return {};
}

} // namespace orosmo::renderer
