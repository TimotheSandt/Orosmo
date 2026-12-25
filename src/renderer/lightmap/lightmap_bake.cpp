// M10 L7c-6 (REN-16, A138) : données des lightmaps, empreinte de la scène et cuisson de bout en bout (lightmap.hpp). Sur CPU, sans
// fonction de la libm : mêmes octets partout (règle 9). Tests : tests/renderer/lightmap_bake_tests.cpp (suite « lightmap/bake »).
#include "orosmo/renderer/lightmap.hpp"

#include "orosmo/core/hash.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr std::uint16_t kHalfOne = 0x3C00;
constexpr std::uint16_t kHalfMax = 0x7BFF; // 65504

// Réel haché par son motif de bits, -0 comme +0 (le signe d'un zéro peut dépendre de la version de glm, G1013).
void hashFloat(core::Fnv1a &hash, float value) noexcept { hash.f32(value == 0.0f ? 0.0f : value); }

std::uint64_t geometryHash(const LightmapAtlasInstance &instance) noexcept
{
    core::Fnv1a hash;
    hash.u64(instance.positions.size());
    for (const glm::vec3 &p : instance.positions)
    {
        hashFloat(hash, p.x);
        hashFloat(hash, p.y);
        hashFloat(hash, p.z);
    }
    hash.u64(instance.normals.size());
    for (const glm::vec3 &n : instance.normals)
    {
        hashFloat(hash, n.x);
        hashFloat(hash, n.y);
        hashFloat(hash, n.z);
    }
    hash.u64(instance.lightmapUvs.size());
    for (const glm::vec2 &uv : instance.lightmapUvs)
    {
        hashFloat(hash, uv.x);
        hashFloat(hash, uv.y);
    }
    hash.u64(instance.indices.size());
    for (const std::uint32_t index : instance.indices)
    {
        hash.u64(index);
    }
    return hash.value();
}

// Écart relatif entre deux valeurs d'une empreinte (échelle 1 au moins : une translation nulle se compare en absolu).
bool closeEnough(float a, float b, float tolerance) noexcept
{
    const float scale = std::max(1.0f, std::max(std::abs(a), std::abs(b)));
    return std::abs(a - b) <= tolerance * scale; // faux pour un NaN
}

bool finite(const glm::vec4 &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); }

} // namespace

std::uint16_t lightmapHalf(float value) noexcept
{
    if (!(value > 0.0f)) // négatif, zéro, NaN
    {
        return 0;
    }
    if (value >= 65504.0f)
    {
        return kHalfMax;
    }
    const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
    const int exponent = static_cast<int>(bits >> 23) - 127;
    const std::uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent < -25) // sous la moitié du plus petit demi-flottant (2^-24), dénormalisés du float compris
    {
        return 0;
    }
    if (exponent < -14)
    {
        // Demi-flottant dénormalisé : m × 2^-24, m = (1,mantisse) × 2^(exposant + 24), arrondi au plus proche pair.
        const std::uint32_t full = mantissa | 0x800000u;
        const std::uint32_t shift = static_cast<std::uint32_t>(-(exponent + 1)); // 14 à 24
        std::uint32_t m = full >> shift;
        const std::uint32_t rest = full & ((1u << shift) - 1u);
        const std::uint32_t half = 1u << (shift - 1u);
        if (rest > half || (rest == half && (m & 1u) != 0u))
        {
            ++m; // 1024 : le plus petit normalisé, même codage
        }
        return static_cast<std::uint16_t>(m);
    }
    std::uint32_t h = (static_cast<std::uint32_t>(exponent + 15) << 10) | (mantissa >> 13);
    const std::uint32_t rest = mantissa & 0x1FFFu;
    if (rest > 0x1000u || (rest == 0x1000u && (h & 1u) != 0u))
    {
        ++h; // la retenue passe dans l'exposant ; jamais l'infini : value < 65504
    }
    return static_cast<std::uint16_t>(h);
}

float lightmapHalfValue(std::uint16_t half) noexcept
{
    const std::uint32_t sign = (static_cast<std::uint32_t>(half) & 0x8000u) << 16;
    const std::uint32_t exponent = (static_cast<std::uint32_t>(half) >> 10) & 31u;
    const std::uint32_t mantissa = static_cast<std::uint32_t>(half) & 1023u;
    if (exponent == 0)
    {
        const float magnitude = static_cast<float>(mantissa) * (1.0f / 16777216.0f); // m × 2^-24, exact
        return sign != 0u ? 0.0f - magnitude : magnitude;
    }
    if (exponent == 31)
    {
        return std::bit_cast<float>(sign | 0x7F800000u | (mantissa << 13)); // infini ou NaN
    }
    return std::bit_cast<float>(sign | ((exponent + 112u) << 23) | (mantissa << 13));
}

LightmapSceneFingerprint lightmapSceneFingerprint(std::span<const LightmapAtlasInstance> instances)
{
    LightmapSceneFingerprint fingerprint;
    fingerprint.objects.reserve(instances.size());
    for (const LightmapAtlasInstance &instance : instances)
    {
        LightmapObjectFingerprint object;
        object.geometry = geometryHash(instance);
        object.vertexCount = static_cast<std::uint32_t>(instance.positions.size());
        object.indexCount = static_cast<std::uint32_t>(instance.indices.size());
        object.transform = instance.transform;
        object.lightmapScale = instance.lightmapScale;
        object.resolution = instance.resolution;
        fingerprint.objects.push_back(object);
    }
    return fingerprint;
}

std::string lightmapFingerprintMismatch(const LightmapSceneFingerprint &baked, const LightmapSceneFingerprint &scene, float tolerance)
{
    if (baked.objects.size() != scene.objects.size())
    {
        return std::to_string(baked.objects.size()) + " static objects were baked, the scene has " + std::to_string(scene.objects.size());
    }
    for (std::size_t i = 0; i < baked.objects.size(); ++i)
    {
        const LightmapObjectFingerprint &a = baked.objects[i];
        const LightmapObjectFingerprint &b = scene.objects[i];
        const std::string name = "static object " + std::to_string(i);
        if (a.vertexCount != b.vertexCount || a.indexCount != b.indexCount || a.geometry != b.geometry)
        {
            return name + ": its mesh changed (vertices, normals, lightmap UVs or indices)";
        }
        if (a.resolution != b.resolution || !closeEnough(a.lightmapScale, b.lightmapScale, tolerance))
        {
            return name + ": its lightmap scale or resolution changed";
        }
        for (int column = 0; column < 4; ++column)
        {
            for (int row = 0; row < 4; ++row)
            {
                if (!closeEnough(a.transform[column][row], b.transform[column][row], tolerance))
                {
                    return name + ": it moved, turned or changed size";
                }
            }
        }
    }
    return {};
}

bool LightmapData::consistent() const noexcept
{
    if (pageSize == 0 || pageSize > 16384 || pageCount == 0 || pageCount > kMaxLightmapPages)
    {
        return false;
    }
    if (texels.size() != static_cast<std::size_t>(pageCount) * pageSize * pageSize * 4)
    {
        return false;
    }
    if (fingerprint.objects.size() != objects.size())
    {
        return false;
    }
    return std::ranges::all_of(objects,
                               [this](const LightmapObject &object) { return object.page < pageCount && finite(object.scaleOffset); });
}

std::span<const std::uint16_t> LightmapData::page(std::uint32_t page) const noexcept
{
    const std::size_t count = static_cast<std::size_t>(pageSize) * pageSize * 4;
    if (page >= pageCount || texels.size() < (static_cast<std::size_t>(page) + 1) * count)
    {
        return {};
    }
    return std::span<const std::uint16_t>(texels).subspan(static_cast<std::size_t>(page) * count, count);
}

glm::vec3 sampleLightmap(const LightmapData &data, std::uint32_t object, const glm::vec2 &lightmapUv) noexcept
{
    if (object >= data.objects.size() || !data.consistent())
    {
        return glm::vec3(0.0f);
    }
    const LightmapObject &place = data.objects[object];
    const std::span<const std::uint16_t> page = data.page(place.page);
    const float size = static_cast<float>(data.pageSize);
    // Comme le GPU : le centre du texel (x, y) est à l'UV ((x, y) + 0,5) / taille ; coordonnées bornées au bord.
    const float x = (lightmapUv.x * place.scaleOffset.x + place.scaleOffset.z) * size - 0.5f;
    const float y = (lightmapUv.y * place.scaleOffset.y + place.scaleOffset.w) * size - 0.5f;
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const float tx = x - fx;
    const float ty = y - fy;
    const auto clampIndex = [&data](float v)
    { return static_cast<std::size_t>(std::clamp(v, 0.0f, static_cast<float>(data.pageSize - 1))); };
    const auto texel = [&](float tx0, float ty0)
    {
        const std::size_t at = (clampIndex(ty0) * data.pageSize + clampIndex(tx0)) * 4;
        return glm::vec3(lightmapHalfValue(page[at]), lightmapHalfValue(page[at + 1]), lightmapHalfValue(page[at + 2]));
    };
    const glm::vec3 low = texel(fx, fy) * (1.0f - tx) + texel(fx + 1.0f, fy) * tx;
    const glm::vec3 high = texel(fx, fy + 1.0f) * (1.0f - tx) + texel(fx + 1.0f, fy + 1.0f) * tx;
    return low * (1.0f - ty) + high * ty;
}

void appendLightmapTriangles(LightmapScene &scene, const LightmapAtlasInstance &instance, std::uint32_t object, std::uint32_t material,
                             std::span<const glm::vec2> uvs)
{
    scene.triangles.reserve(scene.triangles.size() + instance.indices.size() / 3);
    for (std::size_t t = 0; t + 2 < instance.indices.size(); t += 3)
    {
        LightmapTriangle triangle;
        for (std::size_t k = 0; k < 3; ++k)
        {
            const std::uint32_t index = instance.indices[t + k];
            triangle.positions[k] = glm::vec3(instance.transform * glm::vec4(instance.positions[index], 1.0f));
            triangle.uvs[k] = index < uvs.size() ? uvs[index] : glm::vec2(0.0f);
        }
        triangle.object = object;
        triangle.material = material;
        scene.triangles.push_back(triangle);
    }
}

core::Result<LightmapData> bakeLightmaps(LightmapBakeInput input, LightmapTracer &tracer, core::TaskSystem *tasks,
                                         LightmapBakeReport *report)
{
    if (input.instances.empty())
    {
        return makeError(ErrorCode::kInvalidArgument, "bakeLightmaps: no static object with lightmap UVs to bake");
    }
    if (!input.lightRoles.empty() && input.lightRoles.size() != input.scene.lights.size())
    {
        return makeError(ErrorCode::kInvalidArgument, "bakeLightmaps: " + std::to_string(input.lightRoles.size()) + " light roles for " +
                                                          std::to_string(input.scene.lights.size()) + " lights");
    }
    if (auto valid = input.settings.validate(); !valid)
    {
        return std::unexpected(valid.error());
    }
    auto atlas = buildLightmapAtlas(input.instances, input.settings);
    if (!atlas)
    {
        return std::unexpected(atlas.error());
    }
    if (atlas->pageCount > kMaxLightmapPages)
    {
        return makeError(ErrorCode::kOutOfRange, "bakeLightmaps: " + std::to_string(atlas->pageCount) + " lightmap pages of " +
                                                     std::to_string(atlas->pageSize) + " texels, more than " +
                                                     std::to_string(kMaxLightmapPages) + " (lower texelsPerUnit or raise maxAtlasSize)");
    }
    auto gbuffer = rasterizeLightmapGBuffer(input.instances, *atlas, input.gbuffer, tasks);
    if (!gbuffer)
    {
        return std::unexpected(gbuffer.error());
    }

    // Lumières cuites (Baked et Mixed), dans leur ordre ; les Realtime sont retirées.
    std::vector<LightmapLight> baked;  // direct et rebonds
    std::vector<LightmapLight> cooked; // toutes celles qui rebondissent (Baked puis Mixed gardent leur ordre d'origine)
    bool mixed = false;
    for (std::size_t i = 0; i < input.scene.lights.size(); ++i)
    {
        const LightBakeRole role = input.lightRoles.empty() ? LightBakeRole::kFull : input.lightRoles[i];
        if (role == LightBakeRole::kNone)
        {
            continue;
        }
        cooked.push_back(input.scene.lights[i]);
        if (role == LightBakeRole::kFull)
        {
            baked.push_back(input.scene.lights[i]);
        }
        else
        {
            mixed = true;
        }
    }

    const std::size_t count = gbuffer->points.size();
    std::vector<glm::vec3> radiance(count);
    std::vector<glm::vec3> indirect(count);
    std::vector<float> variance(count);
    std::vector<std::uint8_t> validity(count);
    input.scene.lights = std::move(cooked);
    if (auto traced = tracer.bake(
            input.scene, gbuffer->points, input.settings,
            LightmapBakeTargets{.radiance = radiance, .validity = validity, .indirect = indirect, .indirectVariance = variance});
        !traced)
    {
        return std::unexpected(traced.error());
    }
    if (mixed)
    {
        // Direct des Baked et du ciel seuls (aucun rebond), puis les rebonds de toutes les lumières cuites par-dessus.
        input.scene.lights = std::move(baked);
        LightmapSettings directOnly = input.settings;
        directOnly.bounces = 0;
        if (auto traced = tracer.bake(input.scene, gbuffer->points, directOnly, LightmapBakeTargets{.radiance = radiance}); !traced)
        {
            return std::unexpected(traced.error());
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            radiance[i] += indirect[i];
        }
    }

    auto texels = lightmapTexels(*gbuffer, radiance, validity, indirect, variance);
    if (!texels)
    {
        return std::unexpected(texels.error());
    }
    auto dilation = finishLightmap(*gbuffer, *texels, input.settings, tasks);
    if (!dilation)
    {
        return std::unexpected(dilation.error());
    }

    LightmapData data;
    data.pageSize = gbuffer->pageSize;
    data.pageCount = gbuffer->pageCount;
    data.texels.resize(texels->radiance.size() * 4);
    for (std::size_t i = 0; i < texels->radiance.size(); ++i)
    {
        const glm::vec3 &value = texels->radiance[i];
        data.texels[i * 4] = lightmapHalf(value.x);
        data.texels[i * 4 + 1] = lightmapHalf(value.y);
        data.texels[i * 4 + 2] = lightmapHalf(value.z);
        data.texels[i * 4 + 3] = (gbuffer->flags[i] & kLightmapTexelValid) != 0 ? kHalfOne : std::uint16_t{0};
    }
    data.objects.reserve(atlas->rects.size());
    for (const LightmapAtlasRect &rect : atlas->rects)
    {
        data.objects.push_back({.page = rect.page, .scaleOffset = rect.scaleOffset});
    }
    data.fingerprint = lightmapSceneFingerprint(input.instances);

    if (report != nullptr)
    {
        report->pageSize = data.pageSize;
        report->pageCount = data.pageCount;
        report->texels = count;
        report->invalidTexels = static_cast<std::size_t>(std::ranges::count(validity, std::uint8_t{0}));
        report->sharedTexels = 0;
        for (const std::uint32_t shared : gbuffer->sharedTexels)
        {
            report->sharedTexels += shared;
        }
        report->tracerPasses = mixed ? 2u : 1u;
        report->dilation = *dilation;
    }
    return data;
}

} // namespace orosmo::renderer
