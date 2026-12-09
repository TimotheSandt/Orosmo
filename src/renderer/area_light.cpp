#include "orosmo/renderer/area_light.hpp"

#include "orosmo/renderer/forward_plus.hpp"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace orosmo::renderer
{

namespace
{
glm::vec3 unitOr(const glm::vec3 &v, const glm::vec3 &fallback)
{
    const float length = glm::length(v);
    return length > 1e-12f && std::isfinite(length) ? v / length : fallback;
}

// Axe de la largeur : `wanted` rendu perpendiculaire à `normal` ; s'il lui est parallèle (ou nul), un axe horizontal stable.
glm::vec3 widthAxisFor(const glm::vec3 &normal, const glm::vec3 &wanted)
{
    const glm::vec3 projected = wanted - normal * glm::dot(wanted, normal);
    if (glm::length(projected) > 1e-4f && std::isfinite(glm::length(projected)))
    {
        return glm::normalize(projected);
    }
    const glm::vec3 helper = std::abs(normal.y) < 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
    return glm::normalize(glm::cross(helper, normal));
}

float sizeOrZero(float value) { return std::isfinite(value) && value > 0.0f ? value : 0.0f; }

Light areaLight(LightType type, const glm::vec3 &position, const glm::vec3 &direction, const glm::vec3 &widthAxis, float halfWidth,
                float halfHeight, const glm::vec3 &color, float intensity, float range, bool twoSided)
{
    // Même codage de la portée qu'une ponctuelle (`a`) : lightRange(light) == range, lu par le culling et la fenêtre.
    Light l = pointLight(PointLightDesc{.position = position, .color = color, .intensity = intensity, .range = range});
    l.type = type;
    l.direction = unitOr(direction, glm::vec3(0.0f, -1.0f, 0.0f));
    l.axis = widthAxisFor(l.direction, widthAxis);
    l.halfWidth = halfWidth;
    l.halfHeight = halfHeight;
    l.twoSided = twoSided;
    return l;
}

// θ / sin θ × (v1 × v2).z : intégrale de l'arête (v1, v2) (unitaires) du cosinus, à 2π près. Même formule que ltcEdge (GLSL).
float ltcEdge(const glm::vec3 &v1, const glm::vec3 &v2)
{
    const float x = std::clamp(glm::dot(v1, v2), -0.9999f, 0.9999f);
    const float theta = std::acos(x);
    return glm::cross(v1, v2).z * theta / std::sin(theta);
}

glm::vec3 unitOrZero(const glm::vec3 &v)
{
    const float length = glm::length(v);
    return length > 1e-12f ? v / length : glm::vec3(0.0f);
}

// Repère local (t1, t2, n) -> matrice qui y amène un vecteur monde ; t1 suit `towards` projeté (ou un axe quelconque).
glm::mat3 localFrame(const glm::vec3 &n, const glm::vec3 &towards)
{
    glm::vec3 t1 = towards - n * glm::dot(towards, n);
    if (glm::dot(t1, t1) < 1e-8f)
    {
        t1 = std::abs(n.z) < 0.999f ? glm::cross(n, glm::vec3(0.0f, 0.0f, 1.0f)) : glm::cross(n, glm::vec3(1.0f, 0.0f, 0.0f));
    }
    t1 = glm::normalize(t1);
    const glm::vec3 t2 = glm::cross(n, t1);
    return glm::transpose(glm::mat3(t1, t2, n));
}

using Polygon = std::array<glm::vec3, kAreaLightMaxVertices>;

// Sommets de la surface (voir areaLightPolygon) ; rend leur nombre (0 pour un autre type).
std::size_t polygonOf(const Light &light, Polygon &out) noexcept
{
    if (!isAreaLight(light.type))
    {
        return 0;
    }
    const glm::vec3 n = light.direction;
    const glm::vec3 t = light.axis;
    const glm::vec3 b = glm::cross(t, n); // t × b = -n : sens trigonométrique autour de -n, intégrale positive devant
    if (light.type == LightType::kRect)
    {
        const glm::vec3 w = t * light.halfWidth;
        const glm::vec3 h = b * light.halfHeight;
        out[0] = light.position - w - h;
        out[1] = light.position + w - h;
        out[2] = light.position + w + h;
        out[3] = light.position - w + h;
        return 4;
    }
    const float r = light.halfWidth * kDiskPolygonScale;
    for (int k = 0; k < kDiskLightSides; ++k)
    {
        const float angle = glm::two_pi<float>() * static_cast<float>(k) / static_cast<float>(kDiskLightSides);
        out[static_cast<std::size_t>(k)] = light.position + r * (std::cos(angle) * t + std::sin(angle) * b);
    }
    return kDiskLightSides;
}

float transformedIntegral(const Light &light, const glm::vec3 &point, const glm::mat3 &toCosine) noexcept
{
    Polygon polygon;
    const std::size_t count = polygonOf(light, polygon);
    for (std::size_t i = 0; i < count; ++i)
    {
        polygon[i] = toCosine * (polygon[i] - point);
    }
    return ltcIntegrate(std::span<const glm::vec3>(polygon.data(), count), light.twoSided);
}
} // namespace

Light rectLight(const RectLightDesc &desc)
{
    return areaLight(LightType::kRect, desc.position, desc.direction, desc.widthAxis, sizeOrZero(desc.width) * 0.5f,
                     sizeOrZero(desc.height) * 0.5f, desc.color, desc.intensity, desc.range, desc.twoSided);
}

Light diskLight(const DiskLightDesc &desc)
{
    const float radius = sizeOrZero(desc.radius);
    return areaLight(LightType::kDisk, desc.position, desc.direction, glm::vec3(1.0f, 0.0f, 0.0f), radius, radius, desc.color,
                     desc.intensity, desc.range, desc.twoSided);
}

std::vector<glm::vec3> areaLightPolygon(const Light &light)
{
    Polygon polygon;
    const std::size_t count = polygonOf(light, polygon);
    return {polygon.begin(), polygon.begin() + static_cast<std::ptrdiff_t>(count)};
}

float areaLightBoundingRadius(const Light &light) noexcept
{
    return std::sqrt(light.halfWidth * light.halfWidth + light.halfHeight * light.halfHeight);
}

float areaLightRange(const Light &light) noexcept { return lightRange(light); }

float areaLightWindow(const Light &light, const glm::vec3 &point) noexcept
{
    const float range = areaLightRange(light);
    const float d = std::max(glm::length(point - light.position) - areaLightBoundingRadius(light), 0.0f);
    if (d >= range)
    {
        return 0.0f;
    }
    const float x = d / range;
    const float x2 = x * x;
    const float w = 1.0f - x2 * x2;
    return w * w;
}

bool areaLightTouchesBox(const Light &light, const glm::vec3 &lo, const glm::vec3 &hi) noexcept
{
    const float range = areaLightRange(light);
    if (!(range > 0.0f))
    {
        return false;
    }
    const float reach = range + areaLightBoundingRadius(light);
    const glm::vec3 d = light.position - glm::clamp(light.position, lo, hi);
    if (glm::dot(d, d) > reach * reach)
    {
        return false;
    }
    if (light.twoSided)
    {
        return true;
    }
    // Coin de la boîte le plus loin dans le sens de la normale : devant la surface, ou la boîte entière est derrière.
    const glm::vec3 &n = light.direction;
    const glm::vec3 far(n.x > 0.0f ? hi.x : lo.x, n.y > 0.0f ? hi.y : lo.y, n.z > 0.0f ? hi.z : lo.z);
    return glm::dot(n, far - light.position) > 0.0f;
}

LtcCoefficients ltcCoefficients(float roughness, float cosTheta) noexcept
{
    constexpr float kLast = static_cast<float>(kLtcTableSize - 1);
    const float r = std::clamp(std::isfinite(roughness) ? roughness : 1.0f, 0.0f, 1.0f);
    const float x = std::sqrt(1.0f - std::clamp(std::isfinite(cosTheta) ? cosTheta : 1.0f, 0.0f, 1.0f));
    const float fu = r * kLast;
    const float fv = x * kLast;
    const float a0 = std::min(std::floor(fu), kLast - 1.0f);
    const float t0 = std::min(std::floor(fv), kLast - 1.0f);
    const float du = fu - a0;
    const float dv = fv - t0;
    const auto at = [](float t, float a, int k)
    { return kLtcTable[(static_cast<std::size_t>(t) * kLtcTableSize + static_cast<std::size_t>(a)) * 8 + static_cast<std::size_t>(k)]; };
    float v[6];
    for (int k = 0; k < 6; ++k)
    {
        const float top = at(t0, a0, k) * (1.0f - du) + at(t0, a0 + 1.0f, k) * du;
        const float bottom = at(t0 + 1.0f, a0, k) * (1.0f - du) + at(t0 + 1.0f, a0 + 1.0f, k) * du;
        v[k] = top * (1.0f - dv) + bottom * dv;
    }
    LtcCoefficients c;
    c.inverse = glm::mat3(glm::vec3(v[0], 0.0f, v[1]), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(v[2], 0.0f, v[3]));
    c.norm = v[4];
    c.fresnel = v[5];
    return c;
}

float ltcIntegrate(std::span<const glm::vec3> points, bool twoSided) noexcept
{
    // Sutherland-Hodgman contre le plan z = 0, en flux : chaque sommet gardé est normalisé et relié au précédent.
    float sum = 0.0f;
    bool started = false;
    glm::vec3 first(0.0f);
    glm::vec3 previous(0.0f);
    const auto emit = [&](const glm::vec3 &p)
    {
        const glm::vec3 v = unitOrZero(p);
        if (!started)
        {
            first = v;
            started = true;
        }
        else
        {
            sum += ltcEdge(previous, v);
        }
        previous = v;
    };
    const std::size_t count = points.size();
    for (std::size_t i = 0; i < count; ++i)
    {
        const glm::vec3 &a = points[i];
        const glm::vec3 &b = points[(i + 1) % count];
        if (a.z >= 0.0f)
        {
            emit(a);
        }
        if ((a.z >= 0.0f) != (b.z >= 0.0f))
        {
            emit(a + (b - a) * (a.z / (a.z - b.z)));
        }
    }
    if (started)
    {
        sum += ltcEdge(previous, first);
    }
    const float integral = sum / glm::two_pi<float>();
    return twoSided ? std::abs(integral) : std::max(integral, 0.0f);
}

float areaLightFormFactor(const Light &light, const glm::vec3 &point, const glm::vec3 &normal) noexcept
{
    return transformedIntegral(light, point, localFrame(normal, glm::vec3(1.0f, 0.0f, 0.0f)));
}

float areaLightSpecularIntegral(const Light &light, const glm::vec3 &point, const glm::vec3 &normal, const glm::vec3 &toEye,
                                float roughness) noexcept
{
    const glm::vec3 v = unitOr(toEye, normal);
    const LtcCoefficients c = ltcCoefficients(roughness, glm::dot(normal, v));
    return transformedIntegral(light, point, c.inverse * localFrame(normal, v));
}

} // namespace orosmo::renderer
