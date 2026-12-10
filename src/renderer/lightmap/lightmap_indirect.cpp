// M10 L7c-4 (REN-16) : lumière indirecte des lightmaps (lightmap_tracer.hpp) : path tracing à plusieurs rebonds, albédo et
// émission des matériaux, NEE à chaque impact (briques du direct, lightmap_lights.hpp), roulette russe, ciel des rebonds, texels
// invalides (« Backface Tolerance »). Déterministe (règle 9) : hachage sans état sur (graine, point, rebond, chemin, dimension),
// polynômes de lightmap_sampling.hpp, sqrt, floor, + - * /. Tests : tests/renderer/lightmap_tracer_tests.cpp (« lightmap/tracer »).
#include "orosmo/renderer/lightmap_tracer.hpp"

#include "lightmap_lights.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace orosmo::renderer
{

using namespace lightmap_detail;

namespace
{

// Dimensions du hachage dans un rebond b ≥ 1 (le direct, rebond 0, garde les siennes) : direction du segment b, roulette au b-ième
// impact, NEE des lumières à cet impact.
constexpr std::uint32_t kDirectionDimension = 0;
constexpr std::uint32_t kRouletteDimension = 2;
constexpr std::uint32_t kLightsDimension = 3;
// Roulette russe à partir du 2e rebond : les deux premiers rebonds, qui portent l'essentiel de l'énergie, sont toujours suivis.
constexpr std::uint32_t kRouletteFromBounce = 2;

const LightmapMaterial kDefaultMaterial{};

const LightmapMaterial &materialOf(const LightmapScene &scene, const LightmapTriangle &triangle) noexcept
{
    return triangle.material < scene.materials.size() ? scene.materials[triangle.material] : kDefaultMaterial;
}

std::size_t wrap(std::int64_t i, std::uint32_t n) noexcept
{
    const std::int64_t m = i % static_cast<std::int64_t>(n);
    return static_cast<std::size_t>(m < 0 ? m + n : m);
}

// Texture linéaire, bilinéaire, répétée ; texture vide ou coordonnées non finies : blanc.
glm::vec3 sampleTexture(const LightmapTexture &texture, const glm::vec2 &uv) noexcept
{
    const std::uint32_t w = texture.width;
    const std::uint32_t h = texture.height;
    if (w == 0 || h == 0 || texture.texels.size() < static_cast<std::size_t>(w) * h || !std::isfinite(uv.x) || !std::isfinite(uv.y))
    {
        return glm::vec3(1.0f);
    }
    const float x = (uv.x - std::floor(uv.x)) * static_cast<float>(w) - 0.5f;
    const float y = (uv.y - std::floor(uv.y)) * static_cast<float>(h) - 0.5f;
    const float x0 = std::floor(x);
    const float y0 = std::floor(y);
    const float fx = x - x0;
    const float fy = y - y0;
    const std::size_t xa = wrap(static_cast<std::int64_t>(x0), w);
    const std::size_t xb = wrap(static_cast<std::int64_t>(x0) + 1, w);
    const std::size_t ya = wrap(static_cast<std::int64_t>(y0), h);
    const std::size_t yb = wrap(static_cast<std::int64_t>(y0) + 1, h);
    const auto at = [&](std::size_t px, std::size_t py) { return texture.texels[py * w + px]; };
    const glm::vec3 top = at(xa, ya) * (1.0f - fx) + at(xb, ya) * fx;
    const glm::vec3 bottom = at(xa, yb) * (1.0f - fx) + at(xb, yb) * fx;
    return top * (1.0f - fy) + bottom * fy;
}

float maxComponent(const glm::vec3 &v) noexcept { return std::max(v.x, std::max(v.y, v.z)); }

bool isBlack(const glm::vec3 &v) noexcept { return !(v.x > 0.0f || v.y > 0.0f || v.z > 0.0f); }

// Impact d'un segment : face vue (avant, ou n'importe laquelle d'un matériau doubleSided), normale tournée vers le rayon.
struct Impact
{
    const LightmapTriangle *triangle = nullptr;
    const LightmapMaterial *material = nullptr;
    glm::vec3 normal{0.0f};
    bool front = false;  // face avant (sens trigonométrique vers le rayon)
    bool usable = false; // face qui renvoie la lumière : avant, ou matériau doubleSided
};

Impact impactOf(const LightmapScene &scene, const BvhHit &hit, const glm::vec3 &direction) noexcept
{
    Impact impact;
    impact.triangle = &scene.triangles[hit.primitive];
    impact.material = &materialOf(scene, *impact.triangle);
    const std::array<glm::vec3, 3> &p = impact.triangle->positions;
    const glm::vec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
    const float length = glm::length(n);
    if (!(length > 0.0f))
    {
        return impact;
    }
    const glm::vec3 unit = n / length;
    impact.front = glm::dot(unit, direction) < 0.0f;
    impact.usable = impact.front || impact.material->doubleSided;
    impact.normal = impact.front ? unit : negated(unit);
    return impact;
}

} // namespace

glm::vec3 lightmapAlbedo(const LightmapScene &scene, std::uint32_t triangle, float u, float v) noexcept
{
    if (triangle >= scene.triangles.size())
    {
        return kDefaultMaterial.baseColor;
    }
    const LightmapTriangle &t = scene.triangles[triangle];
    const LightmapMaterial &material = materialOf(scene, t);
    if (material.baseColorTexture >= scene.textures.size())
    {
        return material.baseColor;
    }
    const glm::vec2 uv = t.uvs[0] * (1.0f - u - v) + t.uvs[1] * u + t.uvs[2] * v;
    return material.baseColor * sampleTexture(scene.textures[material.baseColorTexture], uv);
}

LightmapIndirect lightmapIndirect(const LightmapScene &scene, const TriangleBvh &bvh, const LightmapSurfacePoint &point,
                                  std::uint32_t pointIndex, const LightmapSettings &settings) noexcept
{
    const float length = glm::length(point.normal);
    if (!(length > 0.0f) || !std::isfinite(length) || !std::isfinite(point.position.x) || !std::isfinite(point.position.y) ||
        !std::isfinite(point.position.z))
    {
        return {.radiance = glm::vec3(0.0f), .valid = false};
    }
    const glm::vec3 normal = point.normal / length;
    glm::vec3 t;
    glm::vec3 b;
    orthonormalBasis(normal, t, b);
    const glm::vec3 origin = offsetOrigin(point.position, normal);
    const SkyModel sky = skyModel(scene);
    const std::uint64_t seed = settings.seed;
    const std::uint32_t count = settings.indirectSamples;
    const auto random = [&](std::uint32_t bounce, std::uint32_t path, std::uint32_t dimension) {
        return hashedRandom(seed, pointIndex, bounce, path, dimension);
    };

    glm::vec3 sum(0.0f);
    double luminanceSum = 0.0; // variance de la moyenne (L7c-5), en double : sans effet sur `sum`
    double luminanceSquares = 0.0;
    std::uint32_t hits = 0;
    std::uint32_t usableHits = 0;
    for (std::uint32_t path = 0; path < count; ++path)
    {
        // Premier segment : stratifié sur les chemins du point.
        const glm::vec2 jitter(random(1, path, kDirectionDimension), random(1, path, kDirectionDimension + 1));
        const glm::vec2 uv = stratifiedSample(path, count, jitter);
        glm::vec3 rayOrigin = origin;
        glm::vec3 direction = cosineHemisphere(normal, t, b, uv.x, uv.y);
        glm::vec3 throughput(1.0f);
        glm::vec3 radiance(0.0f);
        for (std::uint32_t bounce = 1;; ++bounce)
        {
            const std::optional<BvhHit> hit = bvh.closestHit(BvhRay{.origin = rayOrigin, .direction = direction});
            if (!hit)
            {
                // Le ciel du point lui-même est déjà dans le direct (ombre par rapport).
                if (bounce > 1)
                {
                    radiance += throughput * skyRadiance(sky, scene.sky, direction);
                }
                break;
            }
            const Impact impact = impactOf(scene, *hit, direction);
            if (bounce == 1)
            {
                ++hits;
                usableHits += impact.usable ? 1u : 0u;
                if (settings.bounces == 0)
                {
                    break; // rayon de validité seulement
                }
            }
            if (!impact.usable)
            {
                break; // la lumière ne traverse pas une face arrière
            }
            radiance += throughput * impact.material->emission;
            if (bounce > settings.bounces)
            {
                break; // dernier segment : émission et ciel seulement
            }
            throughput *= lightmapAlbedo(scene, hit->primitive, hit->u, hit->v);
            if (isBlack(throughput))
            {
                break;
            }
            const std::array<glm::vec3, 3> &p = impact.triangle->positions;
            const glm::vec3 position = p[0] * (1.0f - hit->u - hit->v) + p[1] * hit->u + p[2] * hit->v;
            const Receiver receiver{.position = position, .normal = impact.normal, .origin = offsetOrigin(position, impact.normal)};
            const Sampler sampler{.seed = seed, .point = pointIndex, .bounce = bounce, .sample = path};
            radiance += throughput * lightsAt(scene, bvh, receiver, 1, sampler, kLightsDimension);
            if (bounce >= kRouletteFromBounce)
            {
                const float survival = maxComponent(throughput);
                if (survival < 1.0f)
                {
                    if (!(random(bounce, path, kRouletteDimension) < survival))
                    {
                        break;
                    }
                    throughput /= survival;
                }
            }
            glm::vec3 tangent;
            glm::vec3 bitangent;
            orthonormalBasis(impact.normal, tangent, bitangent);
            direction = cosineHemisphere(impact.normal, tangent, bitangent, random(bounce + 1, path, kDirectionDimension),
                                         random(bounce + 1, path, kDirectionDimension + 1));
            rayOrigin = receiver.origin;
        }
        sum += radiance;
        const double luminance = 0.2126 * static_cast<double>(radiance.x) + 0.7152 * static_cast<double>(radiance.y) +
                                 0.0722 * static_cast<double>(radiance.z);
        luminanceSum += luminance;
        luminanceSquares += luminance * luminance;
    }
    LightmapIndirect out;
    out.radiance = settings.bounces > 0 ? sum / static_cast<float>(count) : glm::vec3(0.0f);
    if (settings.bounces > 0)
    {
        const double n = static_cast<double>(count);
        const double variance =
            count > 1 ? (luminanceSquares - luminanceSum * luminanceSum / n) / (n * (n - 1.0)) : luminanceSquares;
        out.variance = static_cast<float>(std::max(variance, 0.0));
    }
    out.valid = hits == 0 || !(static_cast<float>(usableHits) < settings.backfaceTolerance * static_cast<float>(hits));
    return out;
}

} // namespace orosmo::renderer
