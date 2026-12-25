#include "orosmo/renderer/light.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/forward_plus.hpp"
#include "orosmo/renderer/glow_light.hpp"

#include <glm/trigonometric.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <utility>

namespace orosmo::renderer
{

bool Light::operator==(const Light &o) const
{
    if (type != o.type)
    {
        return false;
    }
    switch (type)
    {
        case LightType::kAmbient:
            return color == o.color && strength == o.strength;
        case LightType::kDirectional:
            return direction == o.direction && color == o.color && strength == o.strength;
        case LightType::kPoint:
            return position == o.position && color == o.color && strength == o.strength && a == o.a && b == o.b;
        case LightType::kSpot:
            return position == o.position && direction == o.direction && color == o.color && strength == o.strength &&
                   outerCone == o.outerCone && innerCone == o.innerCone && a == o.a && b == o.b;
        case LightType::kRect:
        case LightType::kDisk:
            return position == o.position && direction == o.direction && color == o.color && strength == o.strength && a == o.a &&
                   b == o.b && axis == o.axis && halfWidth == o.halfWidth && halfHeight == o.halfHeight && twoSided == o.twoSided;
        case LightType::kNone:
            return true;
    }
    return false;
}

Light directionalLight(const glm::vec3 &direction, const glm::vec3 &color, float strength)
{
    Light l;
    l.type = LightType::kDirectional;
    l.direction = direction;
    l.color = color;
    l.strength = strength;
    return l;
}

Light pointLight(const glm::vec3 &position, const glm::vec3 &color, float strength, float a, float b)
{
    Light l;
    l.type = LightType::kPoint;
    l.position = position;
    l.color = color;
    l.strength = strength;
    l.a = a;
    l.b = b;
    return l;
}

Light spotLight(const glm::vec3 &position, const glm::vec3 &direction, const glm::vec3 &color, float strength, float outerCone,
                float innerCone, float a, float b)
{
    Light l;
    l.type = LightType::kSpot;
    l.position = position;
    l.direction = direction;
    l.color = color;
    l.strength = strength;
    l.outerCone = outerCone;
    l.innerCone = innerCone;
    l.a = a;
    l.b = b;
    return l;
}

Light ambientLight(const glm::vec3 &color, float strength)
{
    Light l;
    l.type = LightType::kAmbient;
    l.color = color;
    l.strength = strength;
    return l;
}

namespace
{
constexpr float kMinRange = 1e-3f;

// Atténuation en carré inverse (b = 0) dont la portée (`lightRange`) vaut `range` : intensité de crête / (a d²) = kLightCutoff à d =
// range, soit a = k / range² avec k = crête / kLightCutoff - 1 (même formule que lightRange, forward_plus.cpp et lights.glsl).
void setRange(Light &light, float range)
{
    light.a = 0.0f;
    light.b = 0.0f;
    if (std::isnan(range) || (std::isinf(range) && range > 0.0f)) // infinie (ou NaN) : sans atténuation
    {
        return;
    }
    range = std::clamp(range, kMinRange, kLightMaxRange); // une portée finie garde son atténuation, même très grande
    const float peak = std::max({light.color.x, light.color.y, light.color.z}) * light.strength * 1.5f;
    const float k = peak / kLightCutoff - 1.0f;
    if (k > 0.0f) // sinon la lumière est déjà sous le seuil : portée nulle, quels que soient les coefficients
    {
        light.a = k / (range * range);
    }
}

float coneCosine(float halfAngleDegrees) { return std::cos(glm::radians(std::clamp(halfAngleDegrees, 0.0f, 180.0f))); }
} // namespace

Light directionalLight(const DirectionalLightDesc &desc) { return directionalLight(-desc.direction, desc.color, desc.intensity); }

Light pointLight(const PointLightDesc &desc)
{
    Light l = pointLight(desc.position, desc.color, desc.intensity, 0.0f, 0.0f);
    setRange(l, desc.range);
    return l;
}

Light spotLight(const SpotLightDesc &desc)
{
    const float outer = std::clamp(desc.outerAngleDegrees, 0.0f, 180.0f);
    const float inner = std::min(std::clamp(desc.innerAngleDegrees, 0.0f, 180.0f), outer);
    Light l = spotLight(desc.position, desc.direction, desc.color, desc.intensity, coneCosine(outer), coneCosine(inner), 0.0f, 0.0f);
    setRange(l, desc.range);
    return l;
}

glm::vec3 lightDirection(const Light &light) noexcept
{
    switch (light.type)
    {
        case LightType::kDirectional:
            return -light.direction;
        case LightType::kSpot:
        case LightType::kRect:
        case LightType::kDisk:
            return light.direction;
        case LightType::kNone:
        case LightType::kAmbient:
        case LightType::kPoint:
            return glm::vec3(0.0f);
    }
    return glm::vec3(0.0f);
}

namespace
{
// Écart relatif accepté entre les six faces d'un pavé : elles sortent d'un même calcul en float (appendGlowLights).
constexpr float kBoxTolerance = 1.0e-3f;
constexpr float kAlignedCosine = 1.0f - 1.0e-5f; // un quart de degré

bool nearlyEqual(float a, float b) noexcept { return std::abs(a - b) <= kBoxTolerance * std::max(std::abs(a), std::abs(b)); }

void store(float (&out)[3], const glm::vec3 &v) noexcept
{
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
}

GpuLight gpuLight(const Light &l) noexcept
{
    GpuLight g{};
    g.type = static_cast<std::int32_t>(l.type);
    const bool ranged = l.type != LightType::kNone && l.type != LightType::kAmbient && l.type != LightType::kDirectional;
    g.range = ranged ? lightRange(l) : kLightMaxRange;
    store(g.position, l.position);
    store(g.direction, l.direction);
    store(g.color, l.color);
    g.strength = l.strength;
    g.outerCone = l.outerCone;
    g.innerCone = l.innerCone;
    g.a = l.a;
    g.b = l.b;
    store(g.axis, l.axis);
    g.halfWidth = l.halfWidth;
    g.halfHeight = l.halfHeight;
    g.twoSided = l.twoSided ? 1.0f : 0.0f;
    g.boundingRadius = isAreaLight(l.type) ? areaLightBoundingRadius(l) : 0.0f;
    g.reach = ranged ? g.range + g.boundingRadius : kGpuEndlessReach;
    if (l.type == LightType::kRect)
    {
        if (l.halfHeight > l.halfWidth) // largeur : le plus grand côté, coupé en morceaux d'un allongement de 1,5 au plus, trois au plus
        {
            store(g.axis, glm::cross(l.axis, l.direction));
            std::swap(g.halfWidth, g.halfHeight);
        }
        g.parts = std::clamp(std::ceil(g.halfWidth / (1.5f * std::max(g.halfHeight, 1.0e-6f))), 1.0f, 3.0f);
    }
    return g;
}
} // namespace

bool boxLightFromFaces(std::span<const Light> faces, GpuLight &out) noexcept
{
    constexpr std::size_t kFaces = 6;
    if (faces.size() < kFaces)
    {
        return false;
    }
    const Light &first = faces[0];
    for (std::size_t i = 0; i < kFaces; ++i)
    {
        const Light &face = faces[i];
        if (face.type != LightType::kRect || face.twoSided || face.shadowMode != ShadowMode::kNone || face.color != first.color ||
            face.strength != first.strength || face.b != 0.0f || !(face.halfWidth > 0.0f) || !(face.halfHeight > 0.0f))
        {
            return false;
        }
    }
    // Paires de faces opposées, dans l'ordre d'appendGlowLights : la largeur d'une paire est le long de la normale de la suivante, sa
    // hauteur le long de celle d'après.
    const glm::vec3 center = 0.5f * (faces[0].position + faces[1].position);
    const float size = std::max({first.halfWidth, first.halfHeight, faces[2].halfHeight});
    const float slack = kBoxTolerance * size + 1.0e-6f * glm::length(center);
    float range = 0.0f;
    for (std::size_t k = 0; k < 3; ++k)
    {
        const Light &front = faces[2 * k];
        const Light &back = faces[2 * k + 1];
        const Light &next = faces[(2 * k + 2) % kFaces];
        const Light &after = faces[(2 * k + 4) % kFaces];
        const float depth = next.halfHeight; // demi-taille du pavé le long de la normale de la paire
        const glm::vec3 apart = 0.5f * (front.position - back.position);
        const float along = glm::dot(apart, front.direction);
        const bool paired = glm::length(front.direction + back.direction) <= kBoxTolerance && front.halfWidth == back.halfWidth &&
                            front.halfHeight == back.halfHeight && front.a == back.a &&
                            std::abs(glm::dot(front.direction, next.direction)) <= kBoxTolerance &&
                            std::abs(glm::dot(front.axis, next.direction)) >= kAlignedCosine &&
                            std::abs(glm::dot(back.axis, next.direction)) >= kAlignedCosine;
        const bool fits = nearlyEqual(front.halfWidth, after.halfHeight) && nearlyEqual(front.halfHeight, next.halfWidth) &&
                          glm::length(0.5f * (front.position + back.position) - center) <= slack &&
                          glm::length(apart - along * front.direction) <= slack && along >= depth - slack &&
                          along <= depth + 2.0f * kGlowLightOffset * (1.0f + size) + slack;
        if (!paired || !fits)
        {
            return false;
        }
        range = std::max(range, lightRange(front));
    }
    out = gpuLight(first);
    out.type = kGpuBoxLight;
    out.range = range;
    store(out.axis, first.axis);
    out.halfWidth = first.halfWidth;
    out.halfHeight = first.halfHeight;
    out.halfDepth = faces[2].halfHeight;
    out.boundingRadius = glm::length(glm::vec3(out.halfWidth, out.halfHeight, out.halfDepth));
    out.reach = out.range + out.boundingRadius;
    store(out.position, center);
    out.twoSided = 1.0f; // les faces cachées sont écartées avant l'intégrale : ni demi-espace à tester, ni signe à garder
    return true;
}

void packLights(std::span<const Light> lights, BakedLightingState baked, bool shadows, GpuLightHeader &header, std::vector<GpuLight> &out)
{
    // M10 L7 : une lumière qui n'éclaire pas en temps réel (Baked chargée, ou non cuite pendant la cuisson) part comme une lumière vide
    // (type 0) : les shaders l'ignorent, son rang ne change pas (ombres, index).
    const auto shines = [baked](const Light &l) { return resolveShadowBehavior(l.mobility, l.shadowMode, baked).lights; };
    constexpr std::size_t kFaces = 6;
    out.assign(lights.size(), GpuLight{});
    for (std::size_t i = 0; i < lights.size(); ++i)
    {
        if (!shines(lights[i]))
        {
            continue;
        }
        if (i + kFaces <= lights.size() && std::ranges::all_of(lights.subspan(i, kFaces), shines) &&
            boxLightFromFaces(lights.subspan(i, kFaces), out[i]))
        {
            i += kFaces - 1; // les cinq autres faces restent vides
            continue;
        }
        out[i] = gpuLight(lights[i]);
    }
    header.size = static_cast<std::int32_t>(lights.size());
    // Chaîne faite à l'envers : les lumières de surface sans ombre d'abord (la fin), celles qui en ont une (G1400), les ponctuelles et
    // projecteurs sans ombre (G1470), puis les autres.
    enum class Part : std::uint8_t
    {
        kOther,
        kUnshadowedLocal, // G1470
        kShadowedArea,
        kUnshadowedArea,
    };
    const auto partOf = [&](std::size_t i)
    {
        if (out[i].type < static_cast<std::int32_t>(LightType::kPoint))
        {
            return Part::kOther;
        }
        const Light &l = lights[i]; // un pavé réuni : sa première face, sans ombre comme les cinq autres (boxLightFromFaces)
        const bool shadowed = shadows && resolveShadowBehavior(l.mobility, l.shadowMode, baked).realtime;
        if (out[i].type < static_cast<std::int32_t>(LightType::kRect))
        {
            return shadowed ? Part::kOther : Part::kUnshadowedLocal;
        }
        return shadowed ? Part::kShadowedArea : Part::kUnshadowedArea;
    };
    const auto chain = [&](std::int32_t next, Part part)
    {
        for (std::size_t i = out.size(); i-- > 0;)
        {
            if (out[i].type != 0 && partOf(i) == part)
            {
                out[i].next = next;
                next = out[i].range > 0.0f ? static_cast<std::int32_t>(i) : next;
            }
        }
        return next;
    };
    header.firstUnshadowedArea = chain(header.size, Part::kUnshadowedArea);
    header.firstArea = chain(header.firstUnshadowedArea, Part::kShadowedArea);
    header.firstLocal = chain(header.firstArea, Part::kUnshadowedLocal);
    header.first = chain(header.firstLocal, Part::kOther);
}

void appendLightGroups(GpuLightHeader &header, std::vector<GpuLight> &lights)
{
    std::vector<GpuLightGroup> groups;
    std::size_t used = 4;
    for (std::int32_t i = header.firstLocal; i != header.firstArea; i = lights[static_cast<std::size_t>(i)].next)
    {
        if (used == 4)
        {
            groups.push_back({});
            used = 0;
        }
        const GpuLight &l = lights[static_cast<std::size_t>(i)];
        GpuLightGroup &group = groups.back();
        float *const bounds = std::array{group.bounds0, group.bounds1, group.bounds2, group.bounds3}[used];
        std::copy_n(l.position, 3, bounds);
        bounds[3] = l.reach * l.reach;
        group.ranks[used++] = static_cast<float>(i);
    }
    header.localGroups = static_cast<std::int32_t>(groups.size());
    for (const GpuLightGroup &group : groups)
    {
        lights.push_back(std::bit_cast<GpuLight>(group));
    }
}

core::Result<LightManager> LightManager::create(rhi::Device &device, std::uint32_t initialCapacity)
{
    LightManager out;
    out.capacity_ = std::max(initialCapacity, 1u);
    rhi::BufferDesc desc;
    desc.size = kLightArrayOffset + static_cast<std::uint64_t>(out.capacity_) * sizeof(GpuLight);
    desc.usage = rhi::BufferUsage::kStorage | rhi::BufferUsage::kCopyDst | rhi::BufferUsage::kCopySrc;
    desc.debugName = "lights";
    auto buffer = GpuBuffer::create(device, desc);
    if (!buffer)
    {
        return std::unexpected(buffer.error());
    }
    out.buffer_ = std::move(*buffer);
    return out;
}

void LightManager::changed() noexcept
{
    dirty_ = true;
    unshadowedAreas_.reset();
    unshadowedLocals_.reset();
}

void LightManager::setAmbientLight(const glm::vec3 &color, float strength)
{
    ambient_ = ambientLight(color, strength);
    changed();
}

void LightManager::resetAmbientLight()
{
    ambient_ = ambientLight(glm::vec3(1.0f), 0.0f);
    changed();
}

void LightManager::addLight(const Light &light)
{
    lights_.push_back(light);
    hadAreaLight_ = hadAreaLight_ || isAreaLight(lights_.back().type); // `light` a pu être une lumière de ce tableau, déplacé depuis
    changed();
}

void LightManager::addLights(const std::vector<Light> &lights)
{
    lights_.insert(lights_.end(), lights.begin(), lights.end());
    hadAreaLight_ = hadAreaLight_ || std::ranges::any_of(lights, [](const Light &l) { return isAreaLight(l.type); });
    changed();
}

core::Result<> LightManager::setLight(std::size_t index, const Light &light)
{
    if (index >= lights_.size())
    {
        return core::makeError(core::ErrorCode::kOutOfRange, "LightManager::setLight: index " + std::to_string(index) +
                                                                 " >= " + std::to_string(lights_.size()) + " lights");
    }
    lights_[index] = light;
    hadAreaLight_ = hadAreaLight_ || isAreaLight(light.type);
    changed();
    return {};
}

void LightManager::removeLight(std::size_t index)
{
    if (index < lights_.size())
    {
        lights_.erase(lights_.begin() + static_cast<std::ptrdiff_t>(index));
        changed();
    }
}

void LightManager::removeLight(const Light &light)
{
    if (auto it = std::ranges::find(lights_, light); it != lights_.end())
    {
        lights_.erase(it);
        changed();
    }
}

void LightManager::setBakedLighting(BakedLightingState state) noexcept
{
    if (state != baked_)
    {
        baked_ = state;
        changed();
    }
}

void LightManager::setRealtimeShadows(bool drawn) noexcept
{
    if (drawn != realtimeShadows_)
    {
        realtimeShadows_ = drawn;
        changed();
    }
}

bool LightManager::areaLightShadows() const noexcept
{
    return realtimeShadows_ &&
           std::ranges::any_of(lights_, [this](const Light &l)
                               { return isAreaLight(l.type) && resolveShadowBehavior(l.mobility, l.shadowMode, baked_).realtime; });
}

std::uint32_t LightManager::unshadowedAreaLightCount() const noexcept
{
    if (unshadowedAreas_)
    {
        return *unshadowedAreas_;
    }
    const auto counts = [this](const Light &l)
    {
        if (!isAreaLight(l.type))
        {
            return false;
        }
        const ShadowBehavior behavior = resolveShadowBehavior(l.mobility, l.shadowMode, baked_);
        return behavior.lights && !(realtimeShadows_ && behavior.realtime) && lightRange(l) > 0.0f; // sinon éteinte
    };
    constexpr std::size_t kFaces = 6;
    std::uint32_t count = 0;
    for (std::size_t i = 0; i < lights_.size(); ++i)
    {
        if (!counts(lights_[i]))
        {
            continue;
        }
        ++count;
        GpuLight box;
        const std::span<const Light> rest = std::span(lights_).subspan(i);
        if (rest.size() >= kFaces && std::ranges::all_of(rest.first(kFaces), counts) && boxLightFromFaces(rest.first(kFaces), box))
        {
            i += kFaces - 1; // un pavé (packLights)
        }
    }
    unshadowedAreas_ = count;
    return count;
}

std::uint32_t LightManager::unshadowedLocalLightCount() const noexcept
{
    if (!unshadowedLocals_)
    {
        const auto counts = [this](const Light &l)
        {
            if (l.type != LightType::kPoint && l.type != LightType::kSpot)
            {
                return false;
            }
            const ShadowBehavior behavior = resolveShadowBehavior(l.mobility, l.shadowMode, baked_);
            return behavior.lights && !(realtimeShadows_ && behavior.realtime) && lightRange(l) > 0.0f; // sinon éteinte
        };
        unshadowedLocals_ = static_cast<std::uint32_t>(std::ranges::count_if(lights_, counts));
    }
    return *unshadowedLocals_;
}

core::Result<> LightManager::upload()
{
    if (!buffer_.valid())
    {
        return core::makeError(core::ErrorCode::kInvalidArgument, "LightManager::upload: not created");
    }
    if (!dirty_)
    {
        return {};
    }
    std::vector<GpuLight> array;
    GpuLightHeader header{};
    packLights(lights_, baked_, realtimeShadows_, header, array);
    appendLightGroups(header, array);
    if (array.size() > capacity_)
    {
        std::uint32_t grown = capacity_;
        while (grown < array.size())
        {
            grown *= 2;
        }
        if (auto r = buffer_.resize(kLightArrayOffset + static_cast<std::uint64_t>(grown) * sizeof(GpuLight), false); !r)
        {
            return r;
        }
        capacity_ = grown;
        tableWritten_ = false; // nouveau tampon, sans contenu
    }
    if (!tableWritten_) // REN-42 : la table LTC ne change jamais ; écrite une fois par tampon
    {
        if (auto r = buffer_.update(kLightTableOffset, std::as_bytes(std::span(kLtcTable))); !r)
        {
            return r;
        }
        tableWritten_ = true;
    }
    std::vector<std::byte> bytes(sizeof(GpuLightHeader));
    header.ambientColor[0] = ambient_.color.x;
    header.ambientColor[1] = ambient_.color.y;
    header.ambientColor[2] = ambient_.color.z;
    header.ambientColor[3] = 1.0f;
    header.ambientStrength = ambient_.strength;
    std::memcpy(bytes.data(), &header, sizeof header);
    if (auto r = buffer_.update(0, bytes); !r)
    {
        return r;
    }
    if (!array.empty())
    {
        if (auto r = buffer_.update(kLightArrayOffset, std::as_bytes(std::span(array))); !r)
        {
            return r;
        }
    }
    dirty_ = false;
    return {};
}

} // namespace orosmo::renderer
