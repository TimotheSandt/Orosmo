#include "orosmo/renderer/light.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/forward_plus.hpp"

#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>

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

void LightManager::setAmbientLight(const glm::vec3 &color, float strength)
{
    ambient_ = ambientLight(color, strength);
    dirty_ = true;
}

void LightManager::resetAmbientLight()
{
    ambient_ = ambientLight(glm::vec3(1.0f), 0.0f);
    dirty_ = true;
}

void LightManager::addLight(const Light &light)
{
    lights_.push_back(light);
    dirty_ = true;
}

void LightManager::addLights(const std::vector<Light> &lights)
{
    lights_.insert(lights_.end(), lights.begin(), lights.end());
    dirty_ = true;
}

core::Result<> LightManager::setLight(std::size_t index, const Light &light)
{
    if (index >= lights_.size())
    {
        return core::makeError(core::ErrorCode::kOutOfRange, "LightManager::setLight: index " + std::to_string(index) +
                                                                 " >= " + std::to_string(lights_.size()) + " lights");
    }
    lights_[index] = light;
    dirty_ = true;
    return {};
}

void LightManager::removeLight(std::size_t index)
{
    if (index < lights_.size())
    {
        lights_.erase(lights_.begin() + static_cast<std::ptrdiff_t>(index));
        dirty_ = true;
    }
}

void LightManager::removeLight(const Light &light)
{
    if (auto it = std::ranges::find(lights_, light); it != lights_.end())
    {
        lights_.erase(it);
        dirty_ = true;
    }
}

void LightManager::setBakedLighting(BakedLightingState state) noexcept
{
    if (state != baked_)
    {
        baked_ = state;
        dirty_ = true;
    }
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
    if (lights_.size() > capacity_)
    {
        std::uint32_t grown = capacity_;
        while (grown < lights_.size())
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
    std::vector<std::byte> array(lights_.size() * sizeof(GpuLight));
    GpuLightHeader header{};
    header.size = static_cast<std::int32_t>(lights_.size());
    header.ambientColor[0] = ambient_.color.x;
    header.ambientColor[1] = ambient_.color.y;
    header.ambientColor[2] = ambient_.color.z;
    header.ambientColor[3] = 1.0f;
    header.ambientStrength = ambient_.strength;
    std::memcpy(bytes.data(), &header, sizeof header);
    for (std::size_t i = 0; i < lights_.size(); ++i)
    {
        const Light &l = lights_[i];
        GpuLight g{};
        // M10 L7 : une lumière qui n'éclaire pas en temps réel (Baked chargée, ou non cuite pendant la cuisson) part comme une
        // lumière vide (type 0) : mesh.frag et light_clusters.comp l'ignorent, son rang ne change pas (ombres, index).
        if (!resolveShadowBehavior(l.mobility, l.shadowMode, baked_).lights)
        {
            std::memcpy(array.data() + i * sizeof g, &g, sizeof g);
            continue;
        }
        g.type = static_cast<std::int32_t>(l.type);
        g.position[0] = l.position.x;
        g.position[1] = l.position.y;
        g.position[2] = l.position.z;
        g.direction[0] = l.direction.x;
        g.direction[1] = l.direction.y;
        g.direction[2] = l.direction.z;
        g.color[0] = l.color.x;
        g.color[1] = l.color.y;
        g.color[2] = l.color.z;
        g.strength = l.strength;
        g.outerCone = l.outerCone;
        g.innerCone = l.innerCone;
        g.a = l.a;
        g.b = l.b;
        g.axis[0] = l.axis.x;
        g.axis[1] = l.axis.y;
        g.axis[2] = l.axis.z;
        g.halfWidth = l.halfWidth;
        g.halfHeight = l.halfHeight;
        g.twoSided = l.twoSided ? 1.0f : 0.0f;
        std::memcpy(array.data() + i * sizeof g, &g, sizeof g);
    }
    if (auto r = buffer_.update(0, bytes); !r)
    {
        return r;
    }
    if (!array.empty())
    {
        if (auto r = buffer_.update(kLightArrayOffset, array); !r)
        {
            return r;
        }
    }
    dirty_ = false;
    return {};
}

} // namespace orosmo::renderer
