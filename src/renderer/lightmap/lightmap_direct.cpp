// M10 L7c-3 (REN-16) : lumière directe des lightmaps (lightmap_tracer.hpp) : NEE pour chaque lumière, ciel occulté, ombre par
// rapport (valeur sans ombre exacte × part visible pondérée). Déterministe (règle 9) : polynômes de lightmap_sampling.hpp, sqrt,
// + - * / ; les fonctions du moteur appelées ici (`lightRange`, `lightAttenuation`, `areaLightWindow`, `shBasis`) n'utilisent que
// ces opérations. Tests : tests/renderer/lightmap_tracer_tests.cpp (suite « lightmap/tracer »).
#include "orosmo/renderer/lightmap_tracer.hpp"

#include "lightmap_lights.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/forward_plus.hpp"
#include "orosmo/renderer/ibl.hpp"
#include "orosmo/renderer/shadow_feature.hpp"

#include <orosmo/core/tasks.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;
using namespace lightmap_detail;

namespace
{

// Fin d'un rayon d'ombre vers un point de la lumière : direction non normalisée (t = 1 sur la lumière), arrêt juste avant elle.
constexpr float kShadowRayEnd = 0.9999f;
constexpr std::size_t kMaxPolygon = kAreaLightMaxVertices + 4;
constexpr float kInfinity = std::numeric_limits<float>::infinity();
// Polygone régulier à kDiskLightSides côtés (cos, sin de k π / 8), comme `areaLightPolygon` : constantes écrites ici (pas de cos
// de la libm).
constexpr std::array<glm::vec2, kDiskLightSides> kUnitPolygon = {{
    {1.0f, 0.0f},
    {0.92387953f, 0.38268343f},
    {0.70710678f, 0.70710678f},
    {0.38268343f, 0.92387953f},
    {0.0f, 1.0f},
    {-0.38268343f, 0.92387953f},
    {-0.70710678f, 0.70710678f},
    {-0.92387953f, 0.38268343f},
    {-1.0f, 0.0f},
    {-0.92387953f, -0.38268343f},
    {-0.70710678f, -0.70710678f},
    {-0.38268343f, -0.92387953f},
    {0.0f, -1.0f},
    {0.38268343f, -0.92387953f},
    {0.70710678f, -0.70710678f},
    {0.92387953f, -0.38268343f},
}};
// Convolution par le cosinus / π des bandes SH (1, 2/3, 1/4) : radiance = coefficient d'irradiance / bande.
constexpr std::array<float, 9> kInverseBands = {1.0f, 1.5f, 1.5f, 1.5f, 4.0f, 4.0f, 4.0f, 4.0f, 4.0f};

bool visible(const TriangleBvh &bvh, const glm::vec3 &origin, const glm::vec3 &direction, float tMax) noexcept
{
    return !bvh.anyHit(BvhRay{.origin = origin, .tMax = tMax, .direction = direction});
}

// Cône d'un projecteur : même formule que `spotCone` (lights.glsl).
float spotCone(const Light &light, const glm::vec3 &toLight) noexcept
{
    const float length = glm::length(light.direction);
    if (!(length > 0.0f))
    {
        return 0.0f;
    }
    const float angle = glm::dot(light.direction / length, negated(toLight));
    const float width = light.innerCone - light.outerCone;
    if (std::abs(width) > 1e-6f)
    {
        return std::clamp((angle - light.outerCone) / width, 0.0f, 1.0f);
    }
    return angle >= light.outerCone ? 1.0f : 0.0f;
}

glm::vec3 pointOrSpot(const LightmapLight &source, const TriangleBvh &bvh, const Receiver &r, std::uint32_t samples,
                      const Sampler &sampler, std::uint32_t dimension) noexcept
{
    const Light &light = source.light;
    const glm::vec3 offset = light.position - r.position;
    const float distance = glm::length(offset);
    if (!(distance > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    const glm::vec3 toLight = offset / distance;
    const float cosine = glm::dot(r.normal, toLight);
    if (!(cosine > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    float attenuation = lightAttenuation(distance, light.a, light.b, lightRange(light));
    if (light.type == LightType::kSpot)
    {
        attenuation *= spotCone(light, toLight);
    }
    if (!(attenuation > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    const glm::vec3 unshadowed = light.color * (light.strength * attenuation * cosine);
    const float radius = source.sourceRadius < 0.0f ? kDefaultSourceRadius : source.sourceRadius;
    if (!(radius > 0.0f))
    {
        return visible(bvh, r.origin, light.position - r.origin, kShadowRayEnd) ? unshadowed : glm::vec3(0.0f);
    }
    // Source sphérique vue comme un disque face au point : part visible pondérée par le cosinus du récepteur.
    glm::vec3 t;
    glm::vec3 b;
    orthonormalBasis(negated(toLight), t, b);
    float total = 0.0f;
    float seen = 0.0f;
    for (std::uint32_t i = 0; i < samples; ++i)
    {
        const glm::vec2 uv = stratifiedSample(i, samples, sampler.jitter(i, dimension));
        const glm::vec2 d = concentricDisk(uv.x, uv.y) * radius;
        const glm::vec3 target = light.position + t * d.x + b * d.y;
        const glm::vec3 toTarget = target - r.origin;
        const float length = glm::length(toTarget);
        const float w = length > 0.0f ? std::max(glm::dot(r.normal, toTarget) / length, 0.0f) : 0.0f;
        if (w > 0.0f)
        {
            total += w;
            if (visible(bvh, r.origin, toTarget, kShadowRayEnd))
            {
                seen += w;
            }
        }
    }
    return total > 0.0f ? unshadowed * (seen / total) : glm::vec3(0.0f);
}

glm::vec3 directional(const LightmapLight &source, const TriangleBvh &bvh, const Receiver &r, std::uint32_t samples,
                      const Sampler &sampler, std::uint32_t dimension) noexcept
{
    const Light &light = source.light;
    const glm::vec3 propagation = lightDirection(light);
    const float length = glm::length(propagation);
    if (!(length > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    const glm::vec3 toSun = negated(propagation) / length;
    const float cosine = glm::dot(r.normal, toSun);
    if (!(cosine > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    const glm::vec3 unshadowed = light.color * (light.strength * cosine);
    const float diameter = source.sourceAngle < 0.0f ? kDefaultSourceAngleDegrees : std::min(source.sourceAngle, 90.0f);
    const float halfAngle = 0.5f * diameter * kDegreesToRadians;
    if (!(halfAngle > 0.0f))
    {
        return visible(bvh, r.origin, toSun, kInfinity) ? unshadowed : glm::vec3(0.0f);
    }
    // Cône uniforme en angle solide : cos θ = 1 - ρ² (1 - cos α) pour un point du disque unité de rayon ρ.
    const float oneMinusCosMax = 1.0f - cosSmall(halfAngle);
    glm::vec3 t;
    glm::vec3 b;
    orthonormalBasis(toSun, t, b);
    float total = 0.0f;
    float seen = 0.0f;
    for (std::uint32_t i = 0; i < samples; ++i)
    {
        const glm::vec2 uv = stratifiedSample(i, samples, sampler.jitter(i, dimension));
        const glm::vec2 d = concentricDisk(uv.x, uv.y);
        const float rho2 = glm::dot(d, d);
        const float cosTheta = 1.0f - rho2 * oneMinusCosMax;
        const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
        const float scale = rho2 > 0.0f ? sinTheta / std::sqrt(rho2) : 0.0f;
        const glm::vec3 direction = t * (d.x * scale) + b * (d.y * scale) + toSun * cosTheta;
        const float w = std::max(glm::dot(r.normal, direction), 0.0f);
        if (w > 0.0f)
        {
            total += w;
            if (visible(bvh, r.origin, direction, kInfinity))
            {
                seen += w;
            }
        }
    }
    return total > 0.0f ? unshadowed * (seen / total) : glm::vec3(0.0f);
}

// Facteur de forme lambertien d'un polygone (sommets relatifs au point), coupé au plan tangent (Sutherland-Hodgman) : formule
// de Lambert, Σ γᵢ (n · normalize(vᵢ × vᵢ₊₁)) / 2π, en valeur absolue (le sens de parcours n'importe pas).
float polygonFormFactor(std::span<const glm::vec3> polygon, const glm::vec3 &normal) noexcept
{
    std::array<glm::vec3, kMaxPolygon> clipped{};
    std::size_t count = 0;
    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        const glm::vec3 &a = polygon[i];
        const glm::vec3 &b = polygon[(i + 1) % polygon.size()];
        const float da = glm::dot(a, normal);
        const float db = glm::dot(b, normal);
        if (da >= 0.0f && count < kMaxPolygon)
        {
            clipped[count++] = a;
        }
        if ((da >= 0.0f) != (db >= 0.0f) && count < kMaxPolygon)
        {
            clipped[count++] = a + (b - a) * (da / (da - db));
        }
    }
    if (count < 3)
    {
        return 0.0f;
    }
    float sum = 0.0f;
    for (std::size_t i = 0; i < count; ++i)
    {
        const glm::vec3 a = clipped[i];
        const glm::vec3 b = clipped[(i + 1) % count];
        const float la = glm::length(a);
        const float lb = glm::length(b);
        if (!(la > 0.0f) || !(lb > 0.0f))
        {
            continue;
        }
        const glm::vec3 ua = a / la;
        const glm::vec3 ub = b / lb;
        const glm::vec3 c = glm::cross(ua, ub);
        const float s = glm::length(c);
        const float gamma = angleBetween(ua, ub);
        sum += (s > 1e-7f ? gamma / s : 1.0f) * glm::dot(c, normal);
    }
    return std::abs(sum) * (0.5f * kInvPi);
}

glm::vec3 areaLight(const LightmapLight &source, const TriangleBvh &bvh, const Receiver &r, std::uint32_t samples,
                    const Sampler &sampler, std::uint32_t dimension) noexcept
{
    const Light &light = source.light;
    const glm::vec3 facing = light.direction;
    const float side = glm::dot(r.position - light.position, facing);
    if (side == 0.0f || (!light.twoSided && side < 0.0f) || !(light.halfWidth > 0.0f) || !(light.halfHeight > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    const float window = areaLightWindow(light, r.position);
    if (!(window > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    const glm::vec3 axis = light.axis;
    const glm::vec3 bitangent = glm::cross(facing, axis);
    const bool disk = light.type == LightType::kDisk;
    std::array<glm::vec3, kDiskLightSides> polygon{};
    std::size_t corners = 0;
    if (disk)
    {
        const float radius = light.halfWidth * kDiskPolygonScale;
        for (const glm::vec2 &c : kUnitPolygon)
        {
            polygon[corners++] = light.position + (axis * c.x + bitangent * c.y) * radius - r.position;
        }
    }
    else
    {
        const glm::vec3 w = axis * light.halfWidth;
        const glm::vec3 h = bitangent * light.halfHeight;
        const glm::vec3 c = light.position - r.position;
        polygon[corners++] = c - w - h;
        polygon[corners++] = c + w - h;
        polygon[corners++] = c + w + h;
        polygon[corners++] = c - w + h;
    }
    const float formFactor = polygonFormFactor(std::span<const glm::vec3>(polygon.data(), corners), r.normal);
    if (!(formFactor > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    const glm::vec3 unshadowed = light.color * (light.strength * window * formFactor);
    // Part visible : points de la surface (disque réel ou rectangle), poids cos θ_récepteur cos θ_lumière / r².
    float total = 0.0f;
    float seen = 0.0f;
    for (std::uint32_t i = 0; i < samples; ++i)
    {
        const glm::vec2 uv = stratifiedSample(i, samples, sampler.jitter(i, dimension));
        glm::vec2 local;
        if (disk)
        {
            local = concentricDisk(uv.x, uv.y) * light.halfWidth;
        }
        else
        {
            local = glm::vec2((2.0f * uv.x - 1.0f) * light.halfWidth, (2.0f * uv.y - 1.0f) * light.halfHeight);
        }
        const glm::vec3 target = light.position + axis * local.x + bitangent * local.y;
        const glm::vec3 toTarget = target - r.position;
        const float distance2 = glm::dot(toTarget, toTarget);
        if (!(distance2 > 0.0f))
        {
            continue;
        }
        const float invDistance = 1.0f / std::sqrt(distance2);
        const float cosReceiver = glm::dot(r.normal, toTarget) * invDistance;
        float cosLight = -glm::dot(facing, toTarget) * invDistance;
        if (light.twoSided)
        {
            cosLight = std::abs(cosLight);
        }
        const float w = std::max(cosReceiver, 0.0f) * std::max(cosLight, 0.0f) / distance2;
        if (w > 0.0f)
        {
            total += w;
            if (visible(bvh, r.origin, target - r.origin, kShadowRayEnd))
            {
                seen += w;
            }
        }
    }
    return total > 0.0f ? unshadowed * (seen / total) : glm::vec3(0.0f);
}

glm::vec3 skyLight(const LightmapScene &scene, const TriangleBvh &bvh, const Receiver &r, const LightmapSettings &settings,
                   const Sampler &sampler, std::uint32_t dimension) noexcept
{
    const SkyModel model = skyModel(scene);
    const glm::vec3 &ambient = model.ambient;
    const bool environment = model.environment;
    // Sans ombre : ambiante + irradiance / π de l'environnement à la normale (comme `ShIrradiance::evaluate`).
    glm::vec3 unshadowed = ambient;
    if (environment)
    {
        const std::array<float, 9> y = shBasis(r.normal);
        glm::vec3 e(0.0f);
        for (std::size_t k = 0; k < 9; ++k)
        {
            e += scene.sky.environment[k] * y[k];
        }
        unshadowed += glm::max(e, glm::vec3(0.0f));
    }
    if (!(unshadowed.x > 0.0f || unshadowed.y > 0.0f || unshadowed.z > 0.0f))
    {
        return glm::vec3(0.0f);
    }
    // Part visible par canal : rayons tirés selon cos θ / π, poids = radiance du ciel dans la direction.
    glm::vec3 t;
    glm::vec3 b;
    orthonormalBasis(r.normal, t, b);
    glm::vec3 total(0.0f);
    glm::vec3 seen(0.0f);
    for (std::uint32_t i = 0; i < settings.environmentSamples; ++i)
    {
        const glm::vec2 uv = stratifiedSample(i, settings.environmentSamples, sampler.jitter(i, dimension));
        const glm::vec3 direction = cosineHemisphere(r.normal, t, b, uv.x, uv.y);
        const glm::vec3 radiance = skyRadiance(model, scene.sky, direction);
        if (!(radiance.x > 0.0f || radiance.y > 0.0f || radiance.z > 0.0f))
        {
            continue;
        }
        total += radiance;
        if (visible(bvh, r.origin, direction, kInfinity))
        {
            seen += radiance;
        }
    }
    glm::vec3 ratio(0.0f);
    for (int c = 0; c < 3; ++c)
    {
        ratio[c] = total[c] > 0.0f ? seen[c] / total[c] : 0.0f;
    }
    return unshadowed * ratio;
}

} // namespace

namespace lightmap_detail
{

SkyModel skyModel(const LightmapScene &scene) noexcept
{
    SkyModel model;
    model.ambient = scene.sky.ambient;
    for (const LightmapLight &l : scene.lights)
    {
        if (l.light.type == LightType::kAmbient)
        {
            model.ambient += l.light.color * l.light.strength;
        }
    }
    for (const glm::vec3 &c : scene.sky.environment)
    {
        model.environment = model.environment || c != glm::vec3(0.0f);
    }
    return model;
}

glm::vec3 skyRadiance(const SkyModel &model, const LightmapSky &sky, const glm::vec3 &d) noexcept
{
    glm::vec3 value = model.ambient;
    if (model.environment)
    {
        const std::array<float, 9> y = shBasis(d);
        glm::vec3 e(0.0f);
        for (std::size_t k = 0; k < 9; ++k)
        {
            e += sky.environment[k] * (y[k] * kInverseBands[k]);
        }
        value += glm::max(e, glm::vec3(0.0f));
    }
    return value;
}

glm::vec3 lightsAt(const LightmapScene &scene, const TriangleBvh &bvh, const Receiver &r, std::uint32_t samples, const Sampler &sampler,
                   std::uint32_t firstDimension) noexcept
{
    glm::vec3 sum(0.0f);
    std::uint32_t dimension = firstDimension;
    for (const LightmapLight &source : scene.lights)
    {
        switch (source.light.type)
        {
            case LightType::kPoint:
            case LightType::kSpot: sum += pointOrSpot(source, bvh, r, samples, sampler, dimension); break;
            case LightType::kDirectional: sum += directional(source, bvh, r, samples, sampler, dimension); break;
            case LightType::kRect:
            case LightType::kDisk: sum += areaLight(source, bvh, r, samples, sampler, dimension); break;
            case LightType::kAmbient: // ajoutée au ciel
            case LightType::kNone: break;
        }
        dimension += 2;
    }
    return sum;
}

} // namespace lightmap_detail

core::Result<> LightmapSettings::validate() const
{
    const auto samplesOk = [](std::uint32_t n) { return n >= 1 && n <= 65536; };
    if (!std::isfinite(texelsPerUnit) || !(texelsPerUnit > 0.0f) || texelsPerUnit > 1000.0f)
    {
        return makeError(ErrorCode::kInvalidArgument, "LightmapSettings: texelsPerUnit must be in (0, 1000]");
    }
    if (maxAtlasSize < 16 || maxAtlasSize > 16384 || padding > 64)
    {
        return makeError(ErrorCode::kInvalidArgument, "LightmapSettings: maxAtlasSize in [16, 16384], padding at most 64");
    }
    if (!samplesOk(directSamples) || !samplesOk(indirectSamples) || !samplesOk(environmentSamples) || bounces > 16)
    {
        return makeError(ErrorCode::kInvalidArgument, "LightmapSettings: samples in [1, 65536], bounces at most 16");
    }
    if (!(backfaceTolerance >= 0.0f && backfaceTolerance <= 1.0f))
    {
        return makeError(ErrorCode::kInvalidArgument, "LightmapSettings: backfaceTolerance in [0, 1]");
    }
    if (denoiseIterations < 1 || denoiseIterations > 10 || denoiseNormalPower < 1 || denoiseNormalPower > 1024)
    {
        return makeError(ErrorCode::kInvalidArgument, "LightmapSettings: denoiseIterations in [1, 10], denoiseNormalPower in [1, 1024]");
    }
    const auto sigmaOk = [](float sigma) { return std::isfinite(sigma) && sigma > 0.0f; };
    if (!sigmaOk(denoisePositionSigma) || !sigmaOk(denoiseLuminanceSigma))
    {
        return makeError(ErrorCode::kInvalidArgument, "LightmapSettings: denoise sigmas must be finite and > 0");
    }
    return {};
}

float lightmapRandom(std::uint64_t seed, std::uint32_t point, std::uint32_t bounce, std::uint32_t sample, std::uint32_t dimension) noexcept
{
    return hashedRandom(seed, point, bounce, sample, dimension);
}

glm::vec3 lightmapOffsetOrigin(const glm::vec3 &position, const glm::vec3 &normal) noexcept { return offsetOrigin(position, normal); }

std::vector<BvhTriangle> lightmapBvhTriangles(const LightmapScene &scene)
{
    std::vector<BvhTriangle> out;
    out.reserve(scene.triangles.size());
    for (const LightmapTriangle &t : scene.triangles)
    {
        out.push_back(BvhTriangle{.positions = t.positions, .object = t.object});
    }
    return out;
}

glm::vec3 lightmapDirect(const LightmapScene &scene, const TriangleBvh &bvh, const LightmapSurfacePoint &point, std::uint32_t pointIndex,
                         const LightmapSettings &settings) noexcept
{
    const float length = glm::length(point.normal);
    if (!(length > 0.0f) || !std::isfinite(length) || !std::isfinite(point.position.x) || !std::isfinite(point.position.y) ||
        !std::isfinite(point.position.z))
    {
        return glm::vec3(0.0f);
    }
    Receiver r;
    r.position = point.position;
    r.normal = point.normal / length;
    r.origin = offsetOrigin(r.position, r.normal);
    const Sampler sampler{.seed = settings.seed, .point = pointIndex, .bounce = 0, .sample = 0};
    const glm::vec3 sum = lightsAt(scene, bvh, r, settings.directSamples, sampler, 0);
    const auto dimension = static_cast<std::uint32_t>(2 * scene.lights.size());
    return sum + skyLight(scene, bvh, r, settings, sampler, dimension);
}

core::Result<> CpuLightmapTracer::bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points,
                                       const LightmapSettings &settings, const LightmapBakeTargets &targets)
{
    const auto sized = [&](std::size_t size) { return size == 0 || size == points.size(); };
    const std::span<glm::vec3> radiance = targets.radiance;
    const std::span<std::uint8_t> validity = targets.validity;
    if (radiance.size() != points.size() || !sized(validity.size()) || !sized(targets.indirect.size()) ||
        !sized(targets.indirectVariance.size()))
    {
        return makeError(ErrorCode::kInvalidArgument, "CpuLightmapTracer::bake: an output and the points differ in size");
    }
    if (points.size() > std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kInvalidArgument, "CpuLightmapTracer::bake: 2^32 points at most");
    }
    if (auto valid = settings.validate(); !valid)
    {
        return std::unexpected(valid.error());
    }
    auto bvh = TriangleBvh::build(lightmapBvhTriangles(scene));
    if (!bvh)
    {
        return std::unexpected(bvh.error());
    }
    // Chaque point écrit ses deux cases. `bounces` = 0 : le direct seul, octet pour octet celui de L7c-3 (pas d'ajout de 0).
    // L'indirect (et ses premiers segments, qui donnent le masque de validité) n'est tracé que si quelqu'un le lit : avec
    // `bounces` = 0 et aucune sortie de plus, le direct seul ne paie pas `indirectSamples` rayons par point (revue revuo de #93).
    const bool needIndirect = settings.bounces > 0 || !validity.empty() || !targets.indirect.empty() ||
                              !targets.indirectVariance.empty();
    const auto one = [&](std::size_t i) {
        const auto index = static_cast<std::uint32_t>(i);
        const glm::vec3 direct = lightmapDirect(scene, *bvh, points[i], index, settings);
        if (!needIndirect)
        {
            radiance[i] = direct;
            return;
        }
        const LightmapIndirect indirect = lightmapIndirect(scene, *bvh, points[i], index, settings);
        radiance[i] = settings.bounces > 0 ? direct + indirect.radiance : direct;
        if (!validity.empty())
        {
            validity[i] = indirect.valid ? 1 : 0;
        }
        if (!targets.indirect.empty())
        {
            targets.indirect[i] = indirect.radiance;
        }
        if (!targets.indirectVariance.empty())
        {
            targets.indirectVariance[i] = indirect.variance;
        }
    };
    if (tasks_ != nullptr)
    {
        tasks_->parallelFor(points.size(), 64, one);
    }
    else
    {
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            one(i);
        }
    }
    return {};
}

} // namespace orosmo::renderer
