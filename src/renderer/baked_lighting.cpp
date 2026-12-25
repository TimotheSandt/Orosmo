// M10 L7 (REN-16) : éclairage précalculé par sondes cuites (baked_lighting.hpp). Cuisson pilotée image par image (`GiBake`),
// direct des lumières Baked ajouté sur CPU (`addDirectLight`), fichier « OGBL » qui regroupe les formats « OGIV » et « OGIR » de L6
// (version 2, M10 L7c-6 : conteneur à sections de core/container.hpp, avec les lightmaps ; la version 1 reste lue),
// chargement sans capture (`applyBakedLighting`). Tests : tests/renderer/baked_lighting_tests.cpp (CPU) et
// tests/renderer/gi_bake_tests.cpp (GPU, Vulkan et OpenGL).
#include "orosmo/renderer/baked_lighting.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/forward_plus.hpp"

#include <orosmo/core/container.hpp>
#include <orosmo/core/log.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr std::uint32_t kBakedFormatV1 = 1;
constexpr std::uint32_t kBakedFormatVersion = 2; // M10 L7c-6 : conteneur à sections
constexpr char kBakedTag[4] = {'O', 'G', 'B', 'L'};
// Version 2 : magic du conteneur = « OGBL » puis l'entier 2 (petit-boutiste), à la place de la version du format 1.
constexpr core::ContainerInfo kBakedContainer{
    .magic = {'O', 'G', 'B', 'L', 2, 0, 0, 0}, .formatVersion = kBakedFormatVersion, .minReader = kBakedFormatVersion, .kind = 0};
constexpr std::uint32_t kTagVolume = core::fourcc("OGIV");
constexpr std::uint32_t kTagReflection = core::fourcc("OGIR");
constexpr std::uint32_t kTagLightmapPage = core::fourcc("LMPG");
constexpr std::uint32_t kTagLightmapObjects = core::fourcc("LMOB");
constexpr std::uint32_t kTagSceneFingerprint = core::fourcc("SCNH");
constexpr std::uint32_t kLightmapFormatRgba16f = 1;
constexpr std::size_t kLightmapObjectBytes = 20; // page, scaleOffset
constexpr std::size_t kFingerprintBytes = 88;    // géométrie, sommets, index, transformation, échelle, résolution
// Taille du préambule : étiquette, version, grille présente, nombre de sondes de reflet.
constexpr std::size_t kBakedHeaderBytes = 16;

void putU32(std::vector<std::byte> &out, std::uint32_t v)
{
    for (int i = 0; i < 4; ++i)
    {
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFu));
    }
}

void putU64(std::vector<std::byte> &out, std::uint64_t v)
{
    for (int i = 0; i < 8; ++i)
    {
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFu));
    }
}

void putF32(std::vector<std::byte> &out, float v) { putU32(out, std::bit_cast<std::uint32_t>(v)); }

void putBlock(std::vector<std::byte> &out, const std::vector<std::byte> &block)
{
    putU64(out, block.size());
    out.insert(out.end(), block.begin(), block.end());
}

std::uint64_t getLittle(std::span<const std::byte> bytes, std::size_t at, int count)
{
    std::uint64_t v = 0;
    for (int i = 0; i < count; ++i)
    {
        v |= static_cast<std::uint64_t>(bytes[at + static_cast<std::size_t>(i)]) << (8 * i);
    }
    return v;
}

std::uint32_t getU32(std::span<const std::byte> bytes, std::size_t at) { return static_cast<std::uint32_t>(getLittle(bytes, at, 4)); }
float getF32(std::span<const std::byte> bytes, std::size_t at) { return std::bit_cast<float>(getU32(bytes, at)); }

// Bloc (taille sur 64 bits, puis octets) lu à `at`, qui avance ; vide si le fichier est tronqué.
std::optional<std::span<const std::byte>> takeBlock(std::span<const std::byte> bytes, std::size_t &at)
{
    if (bytes.size() - at < 8)
    {
        return std::nullopt;
    }
    const std::uint64_t size = getLittle(bytes, at, 8);
    at += 8;
    if (size > bytes.size() - at)
    {
        return std::nullopt;
    }
    const std::span<const std::byte> block = bytes.subspan(at, static_cast<std::size_t>(size));
    at += static_cast<std::size_t>(size);
    return block;
}

// Convolution par le cosinus divisée par π, par bande (comme projectEquirect) : 1, 2/3, 1/4.
constexpr std::array<float, 9> kCosineBands = {1.0f, 2.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f};

// Cône d'un projecteur (référence de spotCone, lights.glsl) : `toLight` du point vers la lumière, normalisé.
float spotFactor(const Light &light, const glm::vec3 &toLight) noexcept
{
    const float length = glm::length(light.direction);
    if (!(length > 0.0f))
    {
        return 0.0f;
    }
    const float angle = glm::dot(light.direction / length, -toLight);
    const float width = light.innerCone - light.outerCone;
    if (std::abs(width) > 1e-6f)
    {
        return std::clamp((angle - light.outerCone) / width, 0.0f, 1.0f);
    }
    return angle >= light.outerCone ? 1.0f : 0.0f;
}

} // namespace

// ── Données ─────────────────────────────────────────────────────────────────────────────────────────────────────────

std::vector<IrradianceVolumeData> BakedLighting::volumes() const
{
    std::vector<IrradianceVolumeData> out;
    if (volume)
    {
        out.push_back(*volume);
        out.insert(out.end(), additionalVolumes.begin(), additionalVolumes.end());
    }
    return out;
}

bool BakedLighting::consistent() const noexcept
{
    if (volume && !volume->consistent())
    {
        return false;
    }
    // M10 bis L12 : grilles suivantes seulement avec la première, kMaxGiVolumes et kMaxIrradianceProbes au plus en tout.
    if ((!volume && !additionalVolumes.empty()) || additionalVolumes.size() + 1 > kMaxGiVolumes)
    {
        return false;
    }
    std::uint64_t probes = volume ? volume->layout.probeCount() : 0;
    for (const IrradianceVolumeData &v : additionalVolumes)
    {
        if (!v.consistent())
        {
            return false;
        }
        probes += v.layout.probeCount();
    }
    if (probes > kMaxIrradianceProbes)
    {
        return false;
    }
    if (reflections.size() > kMaxReflectionProbes)
    {
        return false;
    }
    for (const ReflectionProbeData &r : reflections)
    {
        if (!r.consistent() || r.size != reflections.front().size || r.mipLevels != reflections.front().mipLevels)
        {
            return false;
        }
    }
    return !lightmaps || lightmaps->consistent();
}

std::vector<std::byte> encodeBakedLighting(const BakedLighting &data)
{
    core::ContainerWriter writer(kBakedContainer);
    if (data.volume)
    {
        writer.add(kTagVolume, encodeIrradianceVolume(*data.volume));
    }
    for (const IrradianceVolumeData &v : data.additionalVolumes) // M10 bis L12 : grilles suivantes, dans l'ordre
    {
        writer.add(kTagVolume, encodeIrradianceVolume(v));
    }
    for (const ReflectionProbeData &r : data.reflections)
    {
        writer.add(kTagReflection, encodeReflectionProbe(r));
    }
    if (data.lightmaps)
    {
        const LightmapData &lightmaps = *data.lightmaps;
        std::vector<std::byte> section;
        for (std::uint32_t page = 0; page < lightmaps.pageCount; ++page)
        {
            const std::span<const std::uint16_t> texels = lightmaps.page(page);
            section.clear();
            section.reserve(8 + texels.size() * 2);
            putU32(section, lightmaps.pageSize);
            putU32(section, kLightmapFormatRgba16f);
            for (const std::uint16_t half : texels)
            {
                section.push_back(static_cast<std::byte>(half & 0xFFu));
                section.push_back(static_cast<std::byte>(half >> 8));
            }
            writer.add(kTagLightmapPage, section);
        }
        section.clear();
        putU32(section, static_cast<std::uint32_t>(lightmaps.objects.size()));
        for (const LightmapObject &object : lightmaps.objects)
        {
            putU32(section, object.page);
            for (int c = 0; c < 4; ++c)
            {
                putF32(section, object.scaleOffset[c]);
            }
        }
        writer.add(kTagLightmapObjects, section);
        section.clear();
        putU32(section, static_cast<std::uint32_t>(lightmaps.fingerprint.objects.size()));
        for (const LightmapObjectFingerprint &object : lightmaps.fingerprint.objects)
        {
            putU64(section, object.geometry);
            putU32(section, object.vertexCount);
            putU32(section, object.indexCount);
            for (int column = 0; column < 4; ++column)
            {
                for (int row = 0; row < 4; ++row)
                {
                    putF32(section, object.transform[column][row]);
                }
            }
            putF32(section, object.lightmapScale);
            putU32(section, object.resolution);
        }
        writer.add(kTagSceneFingerprint, section);
    }
    auto bytes = writer.finish();
    return bytes ? std::move(*bytes) : std::vector<std::byte>{}; // échec impossible ici (moins de 2^32 sections)
}

std::vector<std::byte> encodeBakedLightingV1(const BakedLighting &data)
{
    std::vector<std::byte> out;
    for (const char c : kBakedTag)
    {
        out.push_back(static_cast<std::byte>(c));
    }
    putU32(out, kBakedFormatV1);
    putU32(out, data.volume ? 1u : 0u);
    putU32(out, static_cast<std::uint32_t>(data.reflections.size()));
    if (data.volume)
    {
        putBlock(out, encodeIrradianceVolume(*data.volume));
    }
    for (const ReflectionProbeData &r : data.reflections)
    {
        putBlock(out, encodeReflectionProbe(r));
    }
    return out;
}

namespace
{

// Lightmaps d'un fichier version 2 : pages « LMPG », objets « LMOB », empreinte « SCNH » (toutes présentes, ou aucune).
core::Result<std::optional<LightmapData>> decodeLightmaps(const core::ContainerReader &reader)
{
    const std::vector<const core::SectionView *> pages = reader.findAll(kTagLightmapPage);
    const core::SectionView *objects = reader.find(kTagLightmapObjects);
    const core::SectionView *fingerprint = reader.find(kTagSceneFingerprint);
    if (pages.empty() && objects == nullptr && fingerprint == nullptr)
    {
        return std::optional<LightmapData>{};
    }
    if (pages.empty() || objects == nullptr || fingerprint == nullptr || reader.findAll(kTagLightmapObjects).size() != 1 ||
        reader.findAll(kTagSceneFingerprint).size() != 1)
    {
        return makeError(ErrorCode::kParse, "baked lighting: lightmap pages, objects and scene fingerprint do not come together");
    }
    if (pages.size() > kMaxLightmapPages)
    {
        return makeError(ErrorCode::kParse, "baked lighting: " + std::to_string(pages.size()) + " lightmap pages");
    }
    LightmapData data;
    data.pageCount = static_cast<std::uint32_t>(pages.size());
    for (std::size_t p = 0; p < pages.size(); ++p)
    {
        const std::span<const std::byte> bytes = pages[p]->data;
        if (bytes.size() < 8)
        {
            return makeError(ErrorCode::kParse, "baked lighting: truncated lightmap page " + std::to_string(p));
        }
        const std::uint32_t size = getU32(bytes, 0);
        if (const std::uint32_t format = getU32(bytes, 4); format != kLightmapFormatRgba16f)
        {
            return makeError(ErrorCode::kUnsupported, "baked lighting: lightmap page format " + std::to_string(format) + " is not known");
        }
        if (p == 0)
        {
            data.pageSize = size;
        }
        const std::uint64_t halves = std::uint64_t{size} * size * 4;
        if (size == 0 || size > 16384 || size != data.pageSize || bytes.size() - 8 != halves * 2)
        {
            return makeError(ErrorCode::kParse, "baked lighting: bad size of lightmap page " + std::to_string(p));
        }
        data.texels.reserve(static_cast<std::size_t>(halves) * pages.size());
        for (std::size_t at = 8; at < bytes.size(); at += 2)
        {
            data.texels.push_back(static_cast<std::uint16_t>(getLittle(bytes, at, 2)));
        }
    }
    {
        const std::span<const std::byte> bytes = objects->data;
        const std::uint64_t count = bytes.size() >= 4 ? getU32(bytes, 0) : 0;
        if (bytes.size() < 4 || bytes.size() - 4 != count * kLightmapObjectBytes)
        {
            return makeError(ErrorCode::kParse, "baked lighting: bad lightmap object table");
        }
        data.objects.resize(static_cast<std::size_t>(count));
        for (std::size_t i = 0; i < data.objects.size(); ++i)
        {
            const std::size_t at = 4 + i * kLightmapObjectBytes;
            data.objects[i].page = getU32(bytes, at);
            for (int c = 0; c < 4; ++c)
            {
                data.objects[i].scaleOffset[c] = getF32(bytes, at + 4 + static_cast<std::size_t>(c) * 4);
            }
        }
    }
    {
        const std::span<const std::byte> bytes = fingerprint->data;
        const std::uint64_t count = bytes.size() >= 4 ? getU32(bytes, 0) : 0;
        if (bytes.size() < 4 || bytes.size() - 4 != count * kFingerprintBytes)
        {
            return makeError(ErrorCode::kParse, "baked lighting: bad scene fingerprint");
        }
        data.fingerprint.objects.resize(static_cast<std::size_t>(count));
        for (std::size_t i = 0; i < data.fingerprint.objects.size(); ++i)
        {
            const std::size_t at = 4 + i * kFingerprintBytes;
            LightmapObjectFingerprint &object = data.fingerprint.objects[i];
            object.geometry = getLittle(bytes, at, 8);
            object.vertexCount = getU32(bytes, at + 8);
            object.indexCount = getU32(bytes, at + 12);
            for (int column = 0; column < 4; ++column)
            {
                for (int row = 0; row < 4; ++row)
                {
                    object.transform[column][row] = getF32(bytes, at + 16 + static_cast<std::size_t>(column * 4 + row) * 4);
                }
            }
            object.lightmapScale = getF32(bytes, at + 80);
            object.resolution = getU32(bytes, at + 84);
        }
    }
    if (!data.consistent())
    {
        return makeError(ErrorCode::kParse, "baked lighting: inconsistent lightmaps (object page, placement or fingerprint count)");
    }
    return std::optional<LightmapData>(std::move(data));
}

// Fichier version 2 (conteneur à sections).
core::Result<BakedLighting> decodeBakedContainer(std::span<const std::byte> bytes)
{
    core::ContainerReadOptions options;
    std::copy(std::begin(kBakedContainer.magic), std::end(kBakedContainer.magic), std::begin(options.magic));
    options.readerVersion = kBakedFormatVersion;
    auto reader = core::ContainerReader::open(bytes, options, "baked lighting");
    if (!reader)
    {
        if (reader.error().code == ErrorCode::kVersionMismatch)
        {
            return makeError(ErrorCode::kVersionMismatch, "baked lighting: written by a newer engine (this one reads up to version " +
                                                              std::to_string(kBakedFormatVersion) + "): bake the lighting again");
        }
        return std::unexpected(reader.error());
    }
    BakedLighting data;
    for (const core::SectionView &section : reader->sections())
    {
        if (section.tag == kTagVolume)
        {
            if (data.volumeCount() >= kMaxGiVolumes)
            {
                return makeError(ErrorCode::kParse, "baked lighting: more than " + std::to_string(kMaxGiVolumes) + " irradiance volumes");
            }
            auto volume = decodeIrradianceVolume(section.data);
            if (!volume)
            {
                return std::unexpected(volume.error());
            }
            if (data.volume)
            {
                data.additionalVolumes.push_back(std::move(*volume)); // M10 bis L12 : grilles suivantes
            }
            else
            {
                data.volume = std::move(*volume);
            }
        }
        else if (section.tag == kTagReflection)
        {
            if (data.reflections.size() >= kMaxReflectionProbes)
            {
                return makeError(ErrorCode::kParse, "baked lighting: too many reflection probes");
            }
            auto probe = decodeReflectionProbe(section.data);
            if (!probe)
            {
                return std::unexpected(probe.error());
            }
            data.reflections.push_back(std::move(*probe));
        }
        else if (section.tag != kTagLightmapPage && section.tag != kTagLightmapObjects && section.tag != kTagSceneFingerprint &&
                 (section.flags & core::kSectionOptional) == 0)
        {
            return makeError(ErrorCode::kUnsupported, "baked lighting: unknown section this engine cannot skip: bake the lighting again");
        }
    }
    auto lightmaps = decodeLightmaps(*reader);
    if (!lightmaps)
    {
        return std::unexpected(lightmaps.error());
    }
    data.lightmaps = std::move(*lightmaps);
    if (!data.consistent())
    {
        return makeError(ErrorCode::kParse, "baked lighting: reflection probes of different sizes, or too many probes in the volumes");
    }
    return data;
}

} // namespace

core::Result<BakedLighting> decodeBakedLighting(std::span<const std::byte> bytes)
{
    if (bytes.size() < kBakedHeaderBytes || !std::equal(std::begin(kBakedTag), std::end(kBakedTag), bytes.begin(),
                                                        [](char c, std::byte b) { return static_cast<std::byte>(c) == b; }))
    {
        return makeError(ErrorCode::kParse, "baked lighting: not an OGBL file");
    }
    const auto version = static_cast<std::uint32_t>(getLittle(bytes, 4, 4));
    if (version == kBakedFormatVersion)
    {
        return decodeBakedContainer(bytes);
    }
    if (version != kBakedFormatV1)
    {
        return makeError(ErrorCode::kVersionMismatch, "baked lighting: version " + std::to_string(version) +
                                                          ", this engine reads versions " + std::to_string(kBakedFormatV1) + " and " +
                                                          std::to_string(kBakedFormatVersion));
    }
    const auto hasVolume = static_cast<std::uint32_t>(getLittle(bytes, 8, 4));
    const auto reflections = static_cast<std::uint32_t>(getLittle(bytes, 12, 4));
    if (hasVolume > 1 || reflections > kMaxReflectionProbes)
    {
        return makeError(ErrorCode::kParse, "baked lighting: bad header (volume flag or reflection probe count)");
    }
    std::size_t at = kBakedHeaderBytes;
    BakedLighting data;
    if (hasVolume != 0)
    {
        const auto block = takeBlock(bytes, at);
        if (!block)
        {
            return makeError(ErrorCode::kParse, "baked lighting: truncated irradiance volume");
        }
        auto volume = decodeIrradianceVolume(*block);
        if (!volume)
        {
            return std::unexpected(volume.error());
        }
        data.volume = std::move(*volume);
    }
    for (std::uint32_t i = 0; i < reflections; ++i)
    {
        const auto block = takeBlock(bytes, at);
        if (!block)
        {
            return makeError(ErrorCode::kParse, "baked lighting: truncated reflection probe " + std::to_string(i));
        }
        auto probe = decodeReflectionProbe(*block);
        if (!probe)
        {
            return std::unexpected(probe.error());
        }
        data.reflections.push_back(std::move(*probe));
    }
    if (at != bytes.size())
    {
        return makeError(ErrorCode::kParse, "baked lighting: " + std::to_string(bytes.size() - at) + " unexpected bytes at the end");
    }
    if (!data.consistent())
    {
        return makeError(ErrorCode::kParse, "baked lighting: reflection probes of different sizes, or too many probes in the volumes");
    }
    return data;
}

core::Result<> saveBakedLighting(const std::filesystem::path &path, const BakedLighting &data)
{
    if (data.empty() || !data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "saveBakedLighting: empty or inconsistent baked lighting");
    }
    const std::vector<std::byte> bytes = encodeBakedLighting(data);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (out)
    {
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!out)
    {
        return makeError(ErrorCode::kIo, "saveBakedLighting: cannot write " + path.string());
    }
    return {};
}

core::Result<BakedLighting> loadBakedLighting(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        return makeError(ErrorCode::kNotFound, "loadBakedLighting: cannot read " + path.string());
    }
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    if (!raw.empty())
    {
        std::memcpy(bytes.data(), raw.data(), raw.size());
    }
    auto data = decodeBakedLighting(bytes);
    if (!data)
    {
        return makeError(data.error().code, path.string() + ": " + data.error().message);
    }
    return data;
}

// ── Direct des lumières Baked ───────────────────────────────────────────────────────────────────────────────────────

void addDirectLight(IrradianceVolumeData &data, const Light &light)
{
    if (!data.consistent() || light.type == LightType::kNone || light.type == LightType::kAmbient)
    {
        return;
    }
    const IrradianceVolumeLayout &layout = data.layout;
    const float maxDistance = layout.maxVisibilityDistance();
    // Distance testée bornée sous la distance maximale gardée : une direction où rien n'est touché garde des moments
    // (max, max²) arrondis en demi-flottant, et doit rester « vue ».
    const float farTest = 0.98f * maxDistance;
    const glm::vec3 radiance = light.color * light.strength;
    for (std::uint32_t p = 0; p < layout.probeCount(); ++p)
    {
        if (data.state[p] != kProbeValid)
        {
            continue;
        }
        const glm::vec3 position = layout.probePosition(p);
        glm::vec3 toLight(0.0f);
        float distance = maxDistance;
        float factor = 1.0f;
        if (light.type == LightType::kDirectional)
        {
            toLight = -lightDirection(light);
            if (!(glm::length(toLight) > 0.0f))
            {
                return;
            }
        }
        else
        {
            const glm::vec3 offset = light.position - position;
            distance = glm::length(offset);
            toLight = distance > 1e-6f ? offset / distance : glm::vec3(0.0f, 1.0f, 0.0f);
            if (isAreaLight(light.type))
            {
                factor = areaLightWindow(light, position) * areaLightFormFactor(light, position, toLight);
            }
            else
            {
                factor = lightAttenuation(distance, light.a, light.b, lightRange(light));
                if (light.type == LightType::kSpot)
                {
                    factor *= spotFactor(light, toLight);
                }
            }
        }
        if (!(factor > 0.0f))
        {
            continue;
        }
        const float visibility = chebyshevVisibility(sampleVisibility(data, p, toLight), std::min(distance, farTest));
        if (!(visibility > 0.0f))
        {
            continue;
        }
        // Lobe d'une source ponctuelle d'irradiance E (normale face à elle) : irradiance / π en harmoniques = E × π × bande × Y(l) / π
        // multiplié par π pour suivre mesh.frag (diffus = couleur × intensité × n·l, sans 1/π) : évalué face à la lumière, ≈ E.
        const glm::vec3 e = radiance * factor * visibility;
        const std::array<float, 9> y = shBasis(toLight);
        for (std::size_t k = 0; k < 9; ++k)
        {
            data.irradiance[p].coefficients[k] += e * (std::numbers::pi_v<float> * kCosineBands[k] * y[k]);
        }
    }
}

// ── Cuisson ─────────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<GiBake> GiBake::begin(GiFeature &gi, LightManager &lights, const GiBakeSettings &settings)
{
    if (!gi.canCapture())
    {
        return makeError(ErrorCode::kUnsupported, "GiBake: this device cannot capture probes (no compute shaders)");
    }
    // M10 bis L12 : un booléen (le rangement des grilles change quand les cascades sont coupées : pas de pointeur gardé).
    const bool volume = gi.volume() != nullptr;
    const auto reflections = static_cast<std::uint32_t>(gi.reflectionProbeCount());
    const std::uint32_t volumeProbes = gi.volumeProbeCount(); // M10 bis L12 : tous les volumes manuels, bout à bout
    if (!volume && reflections == 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "GiBake: nothing to bake (no irradiance volume, no reflection probe)");
    }
    if (settings.bounces < 1 || settings.bounces > 64 || settings.captureResolution < 4 || settings.captureResolution > 64 ||
        settings.probesPerFrame < 1 || settings.probesPerFrame > kMaxGiProbesPerFrame)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "GiBake: bounces in [1, 64], captureResolution in [4, 64], probesPerFrame in [1, kMaxGiProbesPerFrame]");
    }
    GiBake bake(gi, lights);
    bake.saved_ = gi.settings();
    bake.savedCascades_ = gi.cascades();
    bake.savedEnabled_ = gi.enabled();
    bake.savedState_ = lights.bakedLighting();
    GiSettings s = bake.saved_;
    s.dynamicUpdates = true;
    s.hysteresis = 0.0f;                      // chaque passe remplace la précédente : un rebond de plus, sans mémoire (déterministe)
    s.updateMode = GiUpdateMode::kContinuous; // M10 L6b : passes complètes tour à tour, sans priorité caméra (mêmes octets)
    s.prioritizeCamera = false;
    s.captureResolution = settings.captureResolution;
    s.probesPerFrame = settings.probesPerFrame;
    s.reflectionProbesPerFrame = volume ? 0u : 1u; // reflets capturés après la grille (phase 2)
    if (bake.savedCascades_.count > 0)
    {
        // M10 bis L12 : les cascades suivent la caméra, elles ne se cuisent pas (et ne prennent pas le budget de la cuisson). Coupées
        // avant `dynamicUpdates` (revue de la PR #148) : sinon, rangées un instant, elles compteraient dans kMaxIrradianceProbes.
        GiCascadeSettings off = bake.savedCascades_;
        off.count = 0;
        if (auto r = gi.setCascades(off); !r)
        {
            bake.restore();
            bake.phase_ = Phase::kFinished;
            return std::unexpected(r.error());
        }
    }
    if (auto r = gi.setSettings(s); !r)
    {
        bake.restore();
        bake.phase_ = Phase::kFinished;
        return std::unexpected(r.error());
    }
    gi.setEnabled(true);
    if (settings.startEmpty && volume)
    {
        // M10 L7d : chaque keyframe part de grilles vides (indépendantes de la précédente).
        for (const GiFeature::VolumeId id : gi.volumeIds())
        {
            if (auto r = gi.setVolumeData(id, IrradianceVolumeData::empty(*gi.volume(id))); !r)
            {
                bake.restore();
                bake.phase_ = Phase::kFinished;
                return std::unexpected(r.error());
            }
        }
    }
    gi.invalidate();
    lights.setBakedLighting(BakedLightingState::kBaking);
    if (auto r = lights.upload(); !r)
    {
        bake.restore();
        bake.phase_ = Phase::kFinished;
        return std::unexpected(r.error());
    }
    if (volume)
    {
        const std::uint32_t count = volumeProbes;
        const std::uint32_t perFrame = std::min(settings.probesPerFrame, count);
        bake.probeTarget_ = gi.stats().probeUpdates + std::uint64_t{settings.bounces} * count;
        bake.plannedFrames_ = settings.bounces * ((count + perFrame - 1) / perFrame) + reflections;
        bake.phase_ = Phase::kVolume;
    }
    else
    {
        bake.plannedFrames_ = reflections;
        bake.reflectionTarget_ = gi.stats().reflectionUpdates + reflections;
        bake.phase_ = Phase::kReflections;
    }
    return bake;
}

GiBake::GiBake(GiBake &&other) noexcept
    : gi_(std::exchange(other.gi_, nullptr)), lights_(std::exchange(other.lights_, nullptr)), saved_(other.saved_),
      savedCascades_(other.savedCascades_), savedEnabled_(other.savedEnabled_), savedState_(other.savedState_), phase_(other.phase_),
      probeTarget_(other.probeTarget_), reflectionTarget_(other.reflectionTarget_), plannedFrames_(other.plannedFrames_)
{
    other.phase_ = Phase::kFinished;
}

GiBake::~GiBake()
{
    if (gi_ != nullptr && phase_ != Phase::kFinished)
    {
        restore();
    }
}

void GiBake::restore() noexcept
{
    if (gi_ == nullptr)
    {
        return;
    }
    if (auto r = gi_->setSettings(saved_); !r)
    {
        LOG_WARNING("GiBake: settings not restored: ", r.error().message);
    }
    if (!(gi_->cascades() == savedCascades_))
    {
        if (auto r = gi_->setCascades(savedCascades_); !r)
        {
            LOG_WARNING("GiBake: cascades not restored: ", r.error().message);
        }
    }
    gi_->setEnabled(savedEnabled_);
    lights_->setBakedLighting(savedState_);
}

core::Result<> GiBake::startReflections()
{
    const auto reflections = static_cast<std::uint32_t>(gi_->reflectionProbeCount());
    if (reflections == 0)
    {
        phase_ = Phase::kDone;
        return {};
    }
    GiSettings s = gi_->settings();
    s.reflectionProbesPerFrame = 1;
    if (auto r = gi_->setSettings(s); !r)
    {
        return r;
    }
    reflectionTarget_ = gi_->stats().reflectionUpdates + reflections;
    phase_ = Phase::kReflections;
    return {};
}

bool GiBake::update()
{
    if (gi_ == nullptr)
    {
        return false;
    }
    if (phase_ == Phase::kVolume && gi_->stats().probeUpdates >= probeTarget_)
    {
        if (auto r = startReflections(); !r)
        {
            LOG_WARNING("GiBake: reflection probes not baked: ", r.error().message);
            phase_ = Phase::kDone;
        }
    }
    if (phase_ == Phase::kReflections && gi_->stats().reflectionUpdates >= reflectionTarget_)
    {
        phase_ = Phase::kDone;
    }
    return phase_ == Phase::kDone;
}

core::Result<BakedLighting> GiBake::finish()
{
    if (gi_ == nullptr || phase_ != Phase::kDone)
    {
        return makeError(ErrorCode::kBusy, "GiBake::finish: the bake is not done (call update after each frame)");
    }
    BakedLighting data;
    for (const GiFeature::VolumeId id : gi_->volumeIds()) // M10 bis L12 : chaque volume manuel, dans l'ordre d'ajout
    {
        auto volume = gi_->readVolumeData(id);
        if (!volume)
        {
            return std::unexpected(volume.error());
        }
        for (const Light &light : lights_->lights())
        {
            if (lightBakeRole(light.mobility, light.shadowMode) == LightBakeRole::kFull)
            {
                addDirectLight(*volume, light);
            }
        }
        if (data.volume)
        {
            data.additionalVolumes.push_back(std::move(*volume));
        }
        else
        {
            data.volume = std::move(*volume);
        }
    }
    for (const GiFeature::ReflectionProbeId id : gi_->reflectionProbeIds())
    {
        auto probe = gi_->readReflectionProbe(id);
        if (!probe)
        {
            return std::unexpected(probe.error());
        }
        data.reflections.push_back(std::move(*probe));
    }
    restore();
    phase_ = Phase::kFinished;
    return data;
}

// ── Chargement ──────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<std::vector<GiFeature::ReflectionProbeId>> applyBakedLighting(GiFeature &gi, LightManager *lights, const BakedLighting &data)
{
    if (!data.consistent())
    {
        return makeError(ErrorCode::kInvalidArgument, "applyBakedLighting: inconsistent baked lighting");
    }
    const GiSettings before = gi.settings();
    GiSettings s = before;
    s.dynamicUpdates = false; // aucune capture : les données cuites restent telles quelles
    if (!data.reflections.empty())
    {
        s.reflectionSize = data.reflections.front().size;
        s.reflectionMipLevels = data.reflections.front().mipLevels;
    }
    if (auto r = gi.setSettings(s); !r)
    {
        return std::unexpected(r.error());
    }
    if (!data.reflections.empty() && gi.reflectionMipLevels() != data.reflections.front().mipLevels)
    {
        return makeError(ErrorCode::kInvalidArgument, "applyBakedLighting: " + std::to_string(data.reflections.front().mipLevels) +
                                                          " reflection levels, more than the size allows");
    }
    if (data.volume)
    {
        // M10 bis L12 : toutes les grilles d'un coup, à la place des volumes manuels du plugin.
        const std::vector<IrradianceVolumeData> volumes = data.volumes();
        if (auto r = gi.setVolumesData(volumes); !r)
        {
            // Revue de la PR #148 : grilles refusées (quota, mémoire) : les volumes et les cascades d'avant restent, avec leur mode.
            if (auto back = gi.setSettings(before); !back)
            {
                LOG_WARNING("applyBakedLighting: ", back.error().message);
            }
            return std::unexpected(r.error());
        }
    }
    std::vector<GiFeature::ReflectionProbeId> ids;
    for (const ReflectionProbeData &probe : data.reflections)
    {
        auto id = gi.addReflectionProbe(probe.desc);
        if (!id)
        {
            return std::unexpected(id.error());
        }
        ids.push_back(*id);
        if (auto r = gi.setReflectionProbeData(*id, probe); !r)
        {
            return std::unexpected(r.error());
        }
    }
    if (lights != nullptr)
    {
        lights->setBakedLighting(BakedLightingState::kLoaded);
    }
    return ids;
}

// ── M10 L7d : keyframed bake ────────────────────────────────────────────────────────────────────────────────────────

KeyframeBlend keyframeBlend(float t, std::uint32_t keyframes) noexcept
{
    if (keyframes < 2 || keyframes > kMaxBakedKeyframes)
    {
        return {};
    }
    const float clamped = std::isnan(t) ? 0.0f : std::clamp(t, 0.0f, 1.0f);
    const float u = clamped * static_cast<float>(keyframes - 1);
    const auto first = std::min(static_cast<std::uint32_t>(u), keyframes - 2);
    return {.first = first, .second = first + 1, .weight = std::clamp(u - static_cast<float>(first), 0.0f, 1.0f)};
}

std::filesystem::path bakedKeyframePath(const std::filesystem::path &file, std::uint32_t keyframe)
{
    std::filesystem::path out = file;
    out.replace_filename(file.stem().string() + ".k" + std::to_string(keyframe) + file.extension().string());
    return out;
}

bool compatibleBakedLighting(const BakedLighting &a, const BakedLighting &b) noexcept
{
    if (a.volume.has_value() != b.volume.has_value() || a.reflections.size() != b.reflections.size())
    {
        return false;
    }
    if (a.volume && !(a.volume->layout == b.volume->layout))
    {
        return false;
    }
    if (a.additionalVolumes.size() != b.additionalVolumes.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < a.additionalVolumes.size(); ++i)
    {
        if (!(a.additionalVolumes[i].layout == b.additionalVolumes[i].layout))
        {
            return false;
        }
    }
    for (std::size_t i = 0; i < a.reflections.size(); ++i)
    {
        const ReflectionProbeData &ra = a.reflections[i];
        const ReflectionProbeData &rb = b.reflections[i];
        if (!(ra.desc == rb.desc) || ra.size != rb.size || ra.mipLevels != rb.mipLevels || ra.levels.size() != rb.levels.size())
        {
            return false;
        }
        for (std::size_t level = 0; level < ra.levels.size(); ++level)
        {
            if (ra.levels[level].size() != rb.levels[level].size())
            {
                return false;
            }
        }
    }
    return true;
}

core::Result<> blendBakedLighting(const BakedLighting &a, const BakedLighting &b, float weight, BakedLighting &out)
{
    if (!a.consistent() || !b.consistent() || !compatibleBakedLighting(a, b))
    {
        return makeError(ErrorCode::kInvalidArgument, "blendBakedLighting: keyframes of different scenes (volume or reflection probes)");
    }
    const float w = std::isnan(weight) ? 0.0f : std::clamp(weight, 0.0f, 1.0f);
    if (w == 0.0f || w == 1.0f)
    {
        out = w == 0.0f ? a : b; // la keyframe exacte (copie, mêmes octets)
        return {};
    }
    const BakedLighting &nearest = w < 0.5f ? a : b;
    const float keep = 1.0f - w;
    const auto blendVolume =
        [&](const IrradianceVolumeData &va, const IrradianceVolumeData &vb, const IrradianceVolumeData &vn, IrradianceVolumeData &v)
    {
        v.layout = vn.layout;
        v.state = vn.state;
        v.visibility = vn.visibility;
        const std::vector<ShIrradiance> &ia = va.irradiance;
        const std::vector<ShIrradiance> &ib = vb.irradiance;
        v.irradiance.resize(ia.size());
        for (std::size_t p = 0; p < ia.size(); ++p)
        {
            for (std::size_t k = 0; k < 9; ++k)
            {
                v.irradiance[p].coefficients[k] = ia[p].coefficients[k] * keep + ib[p].coefficients[k] * w;
            }
        }
    };
    if (a.volume)
    {
        if (!out.volume)
        {
            out.volume.emplace();
        }
        blendVolume(*a.volume, *b.volume, *nearest.volume, *out.volume);
    }
    else
    {
        out.volume.reset();
    }
    out.additionalVolumes.resize(a.additionalVolumes.size()); // M10 bis L12 : grilles suivantes, une à une
    for (std::size_t i = 0; i < a.additionalVolumes.size(); ++i)
    {
        blendVolume(a.additionalVolumes[i], b.additionalVolumes[i], nearest.additionalVolumes[i], out.additionalVolumes[i]);
    }
    out.reflections.resize(a.reflections.size());
    for (std::size_t i = 0; i < a.reflections.size(); ++i)
    {
        const ReflectionProbeData &ra = a.reflections[i];
        const ReflectionProbeData &rb = b.reflections[i];
        ReflectionProbeData &ro = out.reflections[i];
        ro.desc = ra.desc;
        ro.size = ra.size;
        ro.mipLevels = ra.mipLevels;
        ro.levels.resize(ra.levels.size());
        for (std::size_t level = 0; level < ra.levels.size(); ++level)
        {
            const std::vector<std::uint16_t> &la = ra.levels[level];
            const std::vector<std::uint16_t> &lb = rb.levels[level];
            std::vector<std::uint16_t> &lo = ro.levels[level];
            lo.resize(la.size());
            for (std::size_t t = 0; t < la.size(); ++t)
            {
                // Texels égaux (la plupart, loin de la lumière) : copiés tels quels, sans conversion.
                lo[t] = la[t] == lb[t] ? la[t] : glm::packHalf1x16(glm::unpackHalf1x16(la[t]) * keep + glm::unpackHalf1x16(lb[t]) * w);
            }
        }
    }
    return {};
}

core::Result<std::vector<BakedLighting>> loadBakedLightingKeyframes(const std::filesystem::path &file, std::uint32_t keyframes)
{
    if (keyframes < 2 || keyframes > kMaxBakedKeyframes)
    {
        return makeError(ErrorCode::kInvalidArgument, "loadBakedLightingKeyframes: 2 to " + std::to_string(kMaxBakedKeyframes) +
                                                          " keyframes, not " + std::to_string(keyframes));
    }
    std::vector<BakedLighting> out;
    out.reserve(keyframes);
    for (std::uint32_t k = 0; k < keyframes; ++k)
    {
        auto data = loadBakedLighting(bakedKeyframePath(file, k));
        if (!data)
        {
            return std::unexpected(data.error());
        }
        if (!out.empty() && !compatibleBakedLighting(out.front(), *data))
        {
            return makeError(ErrorCode::kInvalidArgument,
                             bakedKeyframePath(file, k).string() +
                                 ": keyframe of another scene (volume or reflection probes differ from keyframe 0)");
        }
        out.push_back(std::move(*data));
    }
    return out;
}

core::Result<> updateBakedLighting(GiFeature &gi, std::span<const GiFeature::ReflectionProbeId> reflections, const BakedLighting &data)
{
    if (reflections.size() != data.reflections.size())
    {
        return makeError(ErrorCode::kInvalidArgument, "updateBakedLighting: " + std::to_string(data.reflections.size()) +
                                                          " reflection probes in the data, " + std::to_string(reflections.size()) +
                                                          " given");
    }
    if (data.volume)
    {
        // M10 bis L12 : mêmes grilles que celles appliquées : chacune envoyée à sa place, sans copie (à chaque image, L7d).
        const std::vector<GiFeature::VolumeId> ids = gi.volumeIds();
        if (ids.size() == data.volumeCount())
        {
            for (std::size_t i = 0; i < ids.size(); ++i)
            {
                if (auto r = gi.setVolumeData(ids[i], i == 0 ? *data.volume : data.additionalVolumes[i - 1]); !r)
                {
                    return r;
                }
            }
        }
        else if (auto r = gi.setVolumesData(data.volumes()); !r)
        {
            return std::unexpected(r.error());
        }
    }
    for (std::size_t i = 0; i < reflections.size(); ++i)
    {
        if (auto r = gi.setReflectionProbeData(reflections[i], data.reflections[i]); !r)
        {
            return r;
        }
    }
    return {};
}

} // namespace orosmo::renderer
