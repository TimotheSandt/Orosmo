#include "orosmo/renderer/shadows.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace orosmo::renderer
{

LightBakeRole lightBakeRole(LightMobility mobility, ShadowMode mode) noexcept
{
    if (mobility == LightMobility::kDynamic)
    {
        return LightBakeRole::kNone;
    }
    return mode == ShadowMode::kBaked ? LightBakeRole::kFull : LightBakeRole::kIndirect;
}

ShadowBehavior resolveShadowBehavior(LightMobility mobility, ShadowMode mode, BakedLightingState baked) noexcept
{
    ShadowBehavior b;
    b.mayMove = mobility == LightMobility::kDynamic;
    b.mayRecolor = mobility != LightMobility::kStatic;
    const LightBakeRole role = lightBakeRole(mobility, mode);
    if ((baked == BakedLightingState::kLoaded && role == LightBakeRole::kFull) ||
        (baked == BakedLightingState::kBaking && role == LightBakeRole::kNone))
    {
        // Chargée : tout son apport (direct, ombre, rebonds) est dans les données cuites. En cuisson : une lumière mobile n'est pas
        // cuite, elle n'éclaire pas les captures.
        b.lights = false;
        b.status = baked == BakedLightingState::kLoaded ? ShadowStatus::kBaked : ShadowStatus::kNone;
        return b;
    }
    switch (mode)
    {
        case ShadowMode::kNone:
            b.status = ShadowStatus::kNone;
            break;
        case ShadowMode::kBaked:
            // Sans données cuites chargées (REN-16, ou pendant la cuisson, où elle éclaire les captures) : une lumière fixe retombe sur le
            // cache temps réel (la géométrie fixe y est dessinée une fois) ; une lumière mobile ne se cuit pas : temps réel sans cache.
            b.realtime = true;
            b.cacheStatic = mobility != LightMobility::kDynamic;
            b.status = mobility == LightMobility::kDynamic ? ShadowStatus::kInvalidCombination : ShadowStatus::kBakedFallback;
            break;
        case ShadowMode::kDynamic:
            b.realtime = true;
            b.status = ShadowStatus::kRealtime;
            break;
        case ShadowMode::kCached:
            b.realtime = true;
            b.cacheStatic = true;
            b.status = ShadowStatus::kRealtime;
            break;
    }
    return b;
}

std::vector<float> cascadeSplits(float nearPlane, float farPlane, std::uint32_t count, float lambda)
{
    std::vector<float> splits;
    if (count == 0)
    {
        return splits;
    }
    nearPlane = std::max(nearPlane, 1e-4f);
    farPlane = std::max(farPlane, nearPlane * 1.001f);
    lambda = std::clamp(lambda, 0.0f, 1.0f);
    splits.reserve(count);
    for (std::uint32_t i = 1; i <= count; ++i)
    {
        const float p = static_cast<float>(i) / static_cast<float>(count);
        const float logSplit = nearPlane * std::pow(farPlane / nearPlane, p);
        const float uniformSplit = nearPlane + (farPlane - nearPlane) * p;
        splits.push_back(i == count ? farPlane : lambda * logSplit + (1.0f - lambda) * uniformSplit);
    }
    return splits;
}

CameraShape cameraShapeFrom(const glm::mat4 &view, const glm::mat4 &projection, const glm::vec3 &origin) noexcept
{
    CameraShape c;
    const glm::mat4 invView = glm::inverse(view);
    c.right = glm::normalize(glm::vec3(invView[0]));
    c.up = glm::normalize(glm::vec3(invView[1]));
    c.forward = -glm::normalize(glm::vec3(invView[2]));
    c.position = glm::vec3(invView[3]) + origin;
    // Perspective : w_clip = -z_vue (projection[2][3] = -1). Le jitter (projection[2][0..1] ou [3][0..1]) n'entre pas ici.
    c.orthographic = projection[2][3] == 0.0f;
    c.halfX = projection[0][0] != 0.0f ? 1.0f / std::abs(projection[0][0]) : 1.0f;
    c.halfY = projection[1][1] != 0.0f ? 1.0f / std::abs(projection[1][1]) : 1.0f;
    // Plan proche : profondeur 1 en reverse-Z. z_ndc = (A z + B) / w ; perspective w = -z, orthographique w = 1.
    const float a = projection[2][2];
    const float b = projection[3][2];
    if (c.orthographic)
    {
        c.nearPlane = a != 0.0f ? -(1.0f - b) / a : 0.1f; // A z + B = 1
    }
    else
    {
        c.nearPlane = (a + 1.0f) != 0.0f ? b / (a + 1.0f) : 0.1f; // (A z + B) / -z = 1  =>  z = -B / (A + 1)
    }
    if (!std::isfinite(c.nearPlane) || c.nearPlane <= 0.0f)
    {
        c.nearPlane = 0.1f;
    }
    return c;
}

std::array<glm::vec3, 8> sliceCorners(const CameraShape &camera, float nearDistance, float farDistance) noexcept
{
    std::array<glm::vec3, 8> corners{};
    const float distances[2] = {nearDistance, farDistance};
    std::size_t i = 0;
    for (const float d : distances)
    {
        const float hx = camera.orthographic ? camera.halfX : camera.halfX * d;
        const float hy = camera.orthographic ? camera.halfY : camera.halfY * d;
        const glm::vec3 center = camera.position + camera.forward * d;
        for (const glm::vec2 s : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)})
        {
            corners[i++] = center + camera.right * (s.x * hx) + camera.up * (s.y * hy);
        }
    }
    return corners;
}

namespace
{
glm::vec3 stableUp(const glm::vec3 &direction) noexcept
{
    return std::abs(direction.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
}
} // namespace

ShadowViewFit fitCascade(const CameraShape &camera, float nearDistance, float farDistance, const glm::vec3 &toLight,
                         std::uint32_t resolution, float depthExtension) noexcept
{
    ShadowViewFit fit;
    resolution = std::max(resolution, 1u);
    // Sphère englobant la tranche, de rayon indépendant de l'orientation de la caméra. Perspective : centre à la distance c le long
    // de l'axe, équidistant des coins proches et lointains : (c - n)^2 + n^2 k^2 = (f - c)^2 + f^2 k^2, k^2 = tx^2 + ty^2.
    const float n = nearDistance;
    const float f = std::max(farDistance, nearDistance + 1e-3f);
    float centerDistance = 0.0f;
    float radius = 0.0f;
    if (camera.orthographic)
    {
        centerDistance = 0.5f * (n + f);
        const float h = 0.5f * (f - n);
        radius = std::sqrt(h * h + camera.halfX * camera.halfX + camera.halfY * camera.halfY);
    }
    else
    {
        const float k2 = camera.halfX * camera.halfX + camera.halfY * camera.halfY;
        centerDistance = 0.5f * (f + n) * (1.0f + k2);
        if (centerDistance >= f)
        {
            centerDistance = f;
            radius = f * std::sqrt(k2);
        }
        else
        {
            const float dn = centerDistance - n;
            radius = std::sqrt(dn * dn + n * n * k2);
        }
    }
    // Arrondi du rayon au 1/16 de mètre supérieur : il reste constant même si le champ varie d'un epsilon d'une image à l'autre.
    radius = std::ceil(radius * 16.0f) / 16.0f;
    const glm::vec3 center = camera.position + camera.forward * centerDistance;

    const glm::vec3 lightDir = glm::length(toLight) > 0.0f ? glm::normalize(toLight) : glm::vec3(0.0f, 1.0f, 0.0f);
    // Repère de la lumière : rotation seule (origine du monde), regard dans le sens de propagation (-toLight).
    const glm::mat4 rotation = glm::lookAtRH(glm::vec3(0.0f), -lightDir, stableUp(lightDir));
    glm::vec3 c = glm::vec3(rotation * glm::vec4(center, 1.0f));
    // Marge d'un texel de chaque côté : l'ancrage (floor) décale le centre de moins d'un texel, la sphère reste couverte. La grille
    // reste stable : le texel dépend du rayon et de la résolution seulement, jamais de la position de la caméra ou de la lumière.
    const float usable = std::max(static_cast<float>(resolution) - 2.0f, 1.0f);
    const float texel = 2.0f * radius / usable;
    const float half = 0.5f * texel * static_cast<float>(resolution); // demi-côté de la projection : rayon + 1 texel
    // Ancrage sur la grille de texels (x, y) et de profondeur (z) du repère de la lumière.
    c.x = std::floor(c.x / texel) * texel;
    c.y = std::floor(c.y / texel) * texel;
    c.z = std::floor(c.z / texel) * texel;
    const float nearPlane = -c.z - radius - texel - std::max(depthExtension, 0.0f); // le repère regarde vers -z
    const float farPlane = -c.z + radius + texel;
    fit.view = rotation;
    fit.projection = glm::orthoRH_ZO(c.x - half, c.x + half, c.y - half, c.y + half, nearPlane, farPlane);
    fit.viewProjection = fit.projection * fit.view;
    fit.center = center;
    fit.radius = radius;
    fit.texelWorld = texel;
    fit.depthRange = farPlane - nearPlane;
    fit.nearPlane = nearPlane;
    fit.farPlane = farPlane;
    fit.lightCenter = c;
    fit.lightHalf = half;
    return fit;
}

std::optional<glm::ivec3> cascadeCacheOffset(const ShadowViewFit &cached, const ShadowViewFit &fine) noexcept
{
    // La profondeur couverte (far - near) dépend de la position par l'arrondi des plans : égale à quelques ulp près seulement.
    if (cached.view != fine.view || cached.texelWorld != fine.texelWorld || cached.lightHalf != fine.lightHalf ||
        !(cached.texelWorld > 0.0f) || !(std::abs(cached.depthRange - fine.depthRange) <= 1e-5f * cached.depthRange))
    {
        return std::nullopt;
    }
    const glm::dvec3 delta = (glm::dvec3(fine.lightCenter) - glm::dvec3(cached.lightCenter)) / static_cast<double>(cached.texelWorld);
    constexpr double kLimit = 1 << 24; // au-delà, plus rien de commun (et l'arrondi en int reste défini)
    if (!(std::abs(delta.x) < kLimit && std::abs(delta.y) < kLimit && std::abs(delta.z) < kLimit))
    {
        return std::nullopt;
    }
    // Colonne : x vers la droite dans les deux vues ; rangée : y du repère de la lumière vers le haut, rangées vers le bas.
    return glm::ivec3(static_cast<int>(std::llround(delta.x)), -static_cast<int>(std::llround(delta.y)),
                      static_cast<int>(std::llround(delta.z)));
}

ShadowViewFit lightRegionView(const ShadowViewFit &fit, float x0, float x1, float y0, float y1, float nearPlane, float farPlane) noexcept
{
    ShadowViewFit region = fit;
    region.projection = glm::orthoRH_ZO(x0, x1, y0, y1, nearPlane, farPlane);
    region.viewProjection = region.projection * region.view;
    region.nearPlane = nearPlane;
    region.farPlane = farPlane;
    region.depthRange = farPlane - nearPlane;
    region.lightCenter = glm::vec3(0.5f * (x0 + x1), 0.5f * (y0 + y1), fit.lightCenter.z);
    region.lightHalf = 0.5f * std::max(x1 - x0, y1 - y0);
    return region;
}

ShadowViewFit cascadeCacheCell(const ShadowViewFit &cached, std::uint32_t margin) noexcept
{
    const float m = static_cast<float>(margin) * cached.texelWorld;
    const glm::vec3 c = cached.lightCenter;
    const float h = cached.lightHalf + m;
    return lightRegionView(cached, c.x - h, c.x + h, c.y - h, c.y + h, cached.nearPlane - m, cached.farPlane + m);
}

std::uint32_t cascadeCacheStrips(const glm::ivec3 &offset, std::uint32_t size, std::array<TileRect, 2> &strips) noexcept
{
    std::uint32_t count = 0;
    const auto clampWidth = [size](int k) { return std::min(static_cast<std::uint32_t>(std::abs(k)), size); };
    const std::uint32_t columns = clampWidth(offset.x);
    const std::uint32_t rows = clampWidth(offset.y);
    // Colonnes sans source : à droite si la vue est allée vers +x (le cache n'a rien au-delà de son bord droit), à gauche sinon.
    std::uint32_t freeX = 0;
    std::uint32_t freeWidth = size;
    if (columns > 0)
    {
        strips[count++] = {offset.x > 0 ? size - columns : 0u, 0u, columns, size};
        freeX = offset.x > 0 ? 0u : columns;
        freeWidth = size - columns;
    }
    if (rows > 0 && freeWidth > 0)
    {
        strips[count++] = {freeX, offset.y > 0 ? size - rows : 0u, freeWidth, rows};
    }
    return count;
}

ShadowViewFit cascadeStripView(const ShadowViewFit &fine, const TileRect &rect) noexcept
{
    const float t = fine.texelWorld;
    const float left = fine.lightCenter.x - fine.lightHalf;
    const float top = fine.lightCenter.y + fine.lightHalf;
    const float x0 = left + static_cast<float>(rect.x) * t - t;
    const float x1 = left + static_cast<float>(rect.x + rect.width) * t + t;
    const float y1 = top - static_cast<float>(rect.y) * t + t;
    const float y0 = top - static_cast<float>(rect.y + rect.height) * t - t;
    return lightRegionView(fine, x0, x1, y0, y1, fine.nearPlane, fine.farPlane);
}

float cascadeCacheDepthBias(const ShadowViewFit &cached, int offsetZ) noexcept
{
    return cached.depthRange > 0.0f ? static_cast<float>(offsetZ) * cached.texelWorld / cached.depthRange : 0.0f;
}

float cascadeCacheCopyDepth(float stored, float bias) noexcept { return stored >= 1.0f ? 1.0f : std::clamp(stored + bias, 0.0f, 1.0f); }

ShadowViewFit fitSphere(const glm::vec3 &center, float radius, const glm::vec3 &toLight, std::uint32_t resolution) noexcept
{
    ShadowViewFit fit;
    resolution = std::max(resolution, 16u);
    radius = std::max(radius, 0.01f);
    const glm::vec3 lightDir = glm::length(toLight) > 0.0f ? glm::normalize(toLight) : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::mat4 rotation = glm::lookAtRH(glm::vec3(0.0f), -lightDir, stableUp(lightDir));
    glm::vec3 c = glm::vec3(rotation * glm::vec4(center, 1.0f));
    const float texel = 2.0f * radius / static_cast<float>(resolution - 10u); // 5 texels de chaque côté
    const float half = 0.5f * texel * static_cast<float>(resolution);
    c.x = std::floor(c.x / texel) * texel;
    c.y = std::floor(c.y / texel) * texel;
    const float nearPlane = -c.z - radius - texel; // le repère regarde vers -z
    const float farPlane = -c.z + radius + texel;
    fit.view = rotation;
    fit.projection = glm::orthoRH_ZO(c.x - half, c.x + half, c.y - half, c.y + half, nearPlane, farPlane);
    fit.viewProjection = fit.projection * fit.view;
    fit.center = center;
    fit.radius = radius;
    fit.texelWorld = texel;
    fit.depthRange = farPlane - nearPlane;
    return fit;
}

ShadowViewFit fitSphereFromPoint(const glm::vec3 &position, const glm::vec3 &center, float radius, float nearPlane, float farPlane,
                                 std::uint32_t resolution) noexcept
{
    resolution = std::max(resolution, 16u);
    radius = std::max(radius, 0.01f);
    const float distance = glm::length(center - position);
    const float sine = distance > 0.0f ? radius / distance : 2.0f;
    // Demi-angle de la sphère vue de la lumière, élargi de 5 texels de chaque côté (PCF et marge du récepteur, comme fitSphere).
    const float widen = static_cast<float>(resolution) / static_cast<float>(resolution - 10u);
    const float tanHalf = sine < 1.0f ? sine / std::sqrt(1.0f - sine * sine) * widen : 0.0f;
    if (!(sine < 1.0f) || !(tanHalf <= std::tan(glm::radians(60.0f))))
    {
        ShadowViewFit refused;
        refused.valid = false;
        return refused;
    }
    // Plan proche de la lumière (`spotNear`) au-delà de la surface de la sphère : il couperait l'objet dans sa vue dédiée (alors
    // qu'il a quitté les vues ordinaires) ; refusée, l'objet garde l'ombre ordinaire.
    if (nearPlane > distance - radius)
    {
        ShadowViewFit refused;
        refused.valid = false;
        return refused;
    }
    const float closest = std::max(nearPlane, 0.95f * (distance - radius));
    return fitSpot(position, center - position, std::atan(tanHalf), closest, std::max(farPlane, distance + radius), resolution);
}

ShadowViewFit fitSpot(const glm::vec3 &position, const glm::vec3 &direction, float halfAngle, float nearPlane, float farPlane,
                      std::uint32_t resolution) noexcept
{
    ShadowViewFit fit;
    const glm::vec3 dir = glm::length(direction) > 0.0f ? glm::normalize(direction) : glm::vec3(0.0f, -1.0f, 0.0f);
    // Le cône complet doit se projeter : au-delà de 85 degrés la vue est refusée plutôt que tronquée ; en deçà de 1 degré elle est élargie.
    if (!(halfAngle <= kMaxSpotShadowHalfAngle))
    {
        fit.valid = false;
        return fit;
    }
    halfAngle = std::max(halfAngle, glm::radians(1.0f));
    nearPlane = std::max(nearPlane, 1e-3f);
    farPlane = std::max(farPlane, nearPlane * 2.0f);
    // Base de la vue construite depuis `dir` (jamais position + dir en simple précision) ; translation calculée en double précision.
    const glm::vec3 up = stableUp(dir);
    const glm::vec3 side = glm::normalize(glm::cross(dir, up));
    const glm::vec3 realUp = glm::cross(side, dir);
    const glm::dvec3 p(position);
    glm::mat4 view(1.0f);
    view[0][0] = side.x;
    view[1][0] = side.y;
    view[2][0] = side.z;
    view[0][1] = realUp.x;
    view[1][1] = realUp.y;
    view[2][1] = realUp.z;
    view[0][2] = -dir.x;
    view[1][2] = -dir.y;
    view[2][2] = -dir.z;
    view[3][0] = static_cast<float>(-glm::dot(glm::dvec3(side), p));
    view[3][1] = static_cast<float>(-glm::dot(glm::dvec3(realUp), p));
    view[3][2] = static_cast<float>(glm::dot(glm::dvec3(dir), p));
    fit.view = view;
    fit.projection = glm::perspectiveRH_ZO(2.0f * halfAngle, 1.0f, nearPlane, farPlane);
    fit.viewProjection = fit.projection * fit.view;
    fit.nearPlane = nearPlane;
    fit.farPlane = farPlane;
    fit.center = position;
    fit.radius = farPlane;
    fit.texelWorld = 2.0f * std::tan(halfAngle) / static_cast<float>(std::max(resolution, 1u));
    fit.depthRange = farPlane - nearPlane;
    return fit;
}

PointFaceBasis pointFaceBasis(std::uint32_t face) noexcept
{
    // +X, -X, +Y, -Y, +Z, -Z ; `up` : +Y pour les faces horizontales, +Z pour les faces verticales (même table que shadow_receiver.glsl).
    static constexpr std::array<std::array<float, 6>, kPointShadowFaces> kTable{{
        {1, 0, 0, 0, 1, 0},
        {-1, 0, 0, 0, 1, 0},
        {0, 1, 0, 0, 0, 1},
        {0, -1, 0, 0, 0, 1},
        {0, 0, 1, 0, 1, 0},
        {0, 0, -1, 0, 1, 0},
    }};
    const auto &row = kTable[std::min(face, kPointShadowFaces - 1)];
    PointFaceBasis basis;
    basis.forward = {row[0], row[1], row[2]};
    basis.up = {row[3], row[4], row[5]};
    basis.right = glm::cross(basis.forward, basis.up);
    return basis;
}

std::uint32_t pointShadowFace(const glm::vec3 &fromLight) noexcept
{
    const glm::vec3 a = glm::abs(fromLight);
    if (a.x >= a.y && a.x >= a.z)
    {
        return fromLight.x >= 0.0f ? 0u : 1u;
    }
    if (a.y >= a.z)
    {
        return fromLight.y >= 0.0f ? 2u : 3u;
    }
    return fromLight.z >= 0.0f ? 4u : 5u;
}

float pointShadowTanHalf(std::uint32_t resolution, std::uint32_t guardTexels) noexcept
{
    const float n = static_cast<float>(std::max(resolution, 1u));
    // La région dominante (90 degrés) occupe n - 2 × garde texels ; une garde trop grande pour la tuile est ramenée au quart.
    const float guard = std::min(static_cast<float>(guardTexels), n * 0.25f);
    return n / (n - 2.0f * guard);
}

ShadowViewFit fitPointFace(const glm::vec3 &position, std::uint32_t face, float nearPlane, float farPlane, std::uint32_t resolution,
                           std::uint32_t guardTexels) noexcept
{
    ShadowViewFit fit;
    const PointFaceBasis basis = pointFaceBasis(face);
    nearPlane = std::max(nearPlane, 1e-3f);
    farPlane = std::max(farPlane, nearPlane * 2.0f);
    const float tanHalf = pointShadowTanHalf(resolution, guardTexels);
    const glm::dvec3 p(position);
    glm::mat4 view(1.0f);
    for (int i = 0; i < 3; ++i)
    {
        view[i][0] = basis.right[i];
        view[i][1] = basis.up[i];
        view[i][2] = -basis.forward[i];
    }
    view[3][0] = static_cast<float>(-glm::dot(glm::dvec3(basis.right), p));
    view[3][1] = static_cast<float>(-glm::dot(glm::dvec3(basis.up), p));
    view[3][2] = static_cast<float>(glm::dot(glm::dvec3(basis.forward), p));
    fit.view = view;
    fit.projection = glm::perspectiveRH_ZO(2.0f * std::atan(tanHalf), 1.0f, nearPlane, farPlane);
    fit.viewProjection = fit.projection * fit.view;
    fit.nearPlane = nearPlane;
    fit.farPlane = farPlane;
    fit.center = position;
    fit.radius = farPlane;
    fit.texelWorld = 2.0f * tanHalf / static_cast<float>(std::max(resolution, 1u));
    fit.depthRange = farPlane - nearPlane;
    return fit;
}

glm::vec3 pointFaceNdc(const glm::vec3 &fromLight, std::uint32_t face, float tanHalf) noexcept
{
    const PointFaceBasis basis = pointFaceBasis(face);
    const float depth = glm::dot(fromLight, basis.forward);
    const float scale = 1.0f / (std::max(depth, 1e-6f) * tanHalf);
    return {glm::dot(fromLight, basis.right) * scale, glm::dot(fromLight, basis.up) * scale, depth};
}

std::uint32_t pointShadowFacesForCone(const glm::vec3 &direction, float halfAngle) noexcept
{
    const float length = glm::length(direction);
    if (!(halfAngle < glm::pi<float>()) || !(length > 0.0f) || !std::isfinite(length))
    {
        return kAllPointShadowFaces;
    }
    const glm::vec3 axis = direction / length;
    // Une région dominante s'étend jusqu'à atan(sqrt(2)) de l'axe de sa face (ses coins) : le cône la touche si l'angle entre les axes
    // est plus petit que la somme des deux demi-angles (marge d'un dixième de degré pour l'arrondi).
    const float corner = std::atan(std::sqrt(2.0f)) + glm::radians(0.1f);
    std::uint32_t mask = 0;
    for (std::uint32_t face = 0; face < kPointShadowFaces; ++face)
    {
        const float angle = std::acos(std::clamp(glm::dot(axis, pointFaceBasis(face).forward), -1.0f, 1.0f));
        if (angle < halfAngle + corner)
        {
            mask |= 1u << face;
        }
    }
    return mask;
}

float pcssPerspectivePenumbra(float radius, float receiver, float blocker, float texelAt1m) noexcept
{
    if (!(radius > 0.0f) || !(texelAt1m > 0.0f) || !(blocker > 0.0f) || !(blocker < receiver))
    {
        return 0.0f;
    }
    return radius * (receiver - blocker) / (blocker * texelAt1m * receiver);
}

float pcssPerspectiveBlocker(float radius, float receiver, float texels, float texelAt1m) noexcept
{
    if (!(radius > 0.0f))
    {
        return receiver;
    }
    return receiver / (1.0f + std::max(texels, 0.0f) * texelAt1m * receiver / radius);
}

float pcssPerspectiveLinearDepth(float atlasDepth, float nearPlane, float farPlane) noexcept
{
    return nearPlane * farPlane / (farPlane - atlasDepth * (farPlane - nearPlane));
}

std::optional<float> pcssAverageBlockerDepth(std::span<const glm::vec2> samples) noexcept
{
    float sum = 0.0f;
    float blockers = 0.0f;
    for (const glm::vec2 &s : samples)
    {
        if (s.x < s.y)
        {
            sum += s.x;
            blockers += 1.0f;
        }
    }
    if (!(blockers > 0.0f))
    {
        return std::nullopt;
    }
    return sum / blockers;
}

float pcssOrthoPenumbra(float tanAngle, float height, float texelWorld) noexcept
{
    if (!(tanAngle > 0.0f) || !(texelWorld > 0.0f) || !(height > 0.0f))
    {
        return 0.0f;
    }
    return tanAngle * height / texelWorld;
}

float pcssOrthoHeight(float tanAngle, float texels, float texelWorld) noexcept
{
    if (!(tanAngle > 0.0f))
    {
        return std::numeric_limits<float>::infinity();
    }
    return std::max(texels, 0.0f) * texelWorld / tanAngle;
}

float pcssFilterRadius(float penumbra, float minTexels, float maxTexels) noexcept
{
    const float lo = std::max(minTexels, 0.0f);
    return std::clamp(std::isfinite(penumbra) ? penumbra : lo, lo, std::max(lo, maxTexels));
}

glm::vec2 vogelDiskSample(std::uint32_t index, std::uint32_t count, float rotation) noexcept
{
    constexpr float kGoldenAngle = 2.39996323f; // π (3 − √5)
    const float r = std::sqrt((static_cast<float>(index) + 0.5f) / static_cast<float>(std::max(count, 1u)));
    const float theta = static_cast<float>(index) * kGoldenAngle + rotation;
    return r * glm::vec2(std::cos(theta), std::sin(theta));
}

std::uint32_t pointShadowGuardTexels(int pcfRadius, bool soft, float softMaxRadius) noexcept
{
    std::uint32_t kernel = static_cast<std::uint32_t>(std::max(pcfRadius, 0));
    if (soft && std::isfinite(softMaxRadius))
    {
        kernel = std::max(kernel, static_cast<std::uint32_t>(std::ceil(std::clamp(softMaxRadius, 0.0f, 64.0f))));
    }
    return kernel + 2u;
}

float pointShadowGuardOf(float resolution, float tanHalf) noexcept
{
    if (!(tanHalf > 1.0f) || !(resolution > 0.0f))
    {
        return 0.0f;
    }
    return 0.5f * resolution * (1.0f - 1.0f / tanHalf);
}

float pointShadowKernelBound(float guardTexels) noexcept { return std::max(guardTexels - 1.5f, 0.0f); }

glm::mat4 atlasTileMatrix(const AtlasTile &tile, std::uint32_t atlasSize) noexcept
{
    const float s = static_cast<float>(tile.size) / static_cast<float>(atlasSize);
    glm::mat4 m(1.0f);
    m[0][0] = 0.5f * s;
    m[1][1] = -0.5f * s; // NDC y = +1 en haut, v = 0 en haut
    m[3][0] = (static_cast<float>(tile.x) + 0.5f * static_cast<float>(tile.size)) / static_cast<float>(atlasSize);
    m[3][1] = (static_cast<float>(tile.y) + 0.5f * static_cast<float>(tile.size)) / static_cast<float>(atlasSize);
    return m;
}

std::uint32_t nextPowerOfTwo(std::uint32_t value) noexcept
{
    constexpr std::uint32_t kLargest = 1u << 31;
    return value <= 1 ? 1u : (value > kLargest ? kLargest : std::bit_ceil(value));
}

bool shadowServiceBefore(const ShadowServiceKey &a, const ShadowServiceKey &b, std::uint64_t deadlineFrames) noexcept
{
    if (a.rendered != b.rendered)
    {
        return !a.rendered;
    }
    const bool overdueA = a.rendered && a.age >= deadlineFrames;
    const bool overdueB = b.rendered && b.age >= deadlineFrames;
    if (overdueA != overdueB)
    {
        return overdueA;
    }
    if (overdueA && a.age != b.age)
    {
        return a.age > b.age; // en retard : la plus ancienne d'abord
    }
    if (a.priority != b.priority)
    {
        return a.priority > b.priority;
    }
    return a.age > b.age;
}

ShadowAtlasAllocator::ShadowAtlasAllocator(std::uint32_t atlasSize, std::uint32_t minTile) { reset(atlasSize, minTile); }

void ShadowAtlasAllocator::reset(std::uint32_t atlasSize, std::uint32_t minTile)
{
    atlasSize_ = nextPowerOfTwo(std::max(atlasSize, 1u));
    minTile_ = std::min(nextPowerOfTwo(std::max(minTile, 1u)), atlasSize_);
    free_.assign(static_cast<std::size_t>(std::countr_zero(atlasSize_) - std::countr_zero(minTile_)) + 1, {});
    free_[0].push_back({0, 0, atlasSize_});
}

std::uint32_t ShadowAtlasAllocator::levelOf(std::uint32_t size) const noexcept
{
    return static_cast<std::uint32_t>(std::countr_zero(atlasSize_) - std::countr_zero(size));
}

namespace
{
bool tileBefore(const AtlasTile &a, const AtlasTile &b) noexcept { return a.y != b.y ? a.y < b.y : a.x < b.x; }
void insertSorted(std::vector<AtlasTile> &list, const AtlasTile &tile)
{
    list.insert(std::lower_bound(list.begin(), list.end(), tile, tileBefore), tile);
}
} // namespace

std::optional<AtlasTile> ShadowAtlasAllocator::allocate(std::uint32_t size)
{
    if (size > atlasSize_)
    {
        return std::nullopt; // refusé avant l'arrondi (qui ne serait pas représentable au-delà de 2^31)
    }
    const std::uint32_t s = std::max(nextPowerOfTwo(std::max(size, 1u)), minTile_);
    if (s > atlasSize_)
    {
        return std::nullopt;
    }
    const std::uint32_t level = levelOf(s);
    // Niveau libre le plus proche au-dessus (tuiles plus grandes), découpé ensuite en quatre jusqu'à la taille voulue.
    std::int64_t from = static_cast<std::int64_t>(level);
    while (from >= 0 && free_[static_cast<std::size_t>(from)].empty())
    {
        --from;
    }
    if (from < 0)
    {
        return std::nullopt;
    }
    AtlasTile tile = free_[static_cast<std::size_t>(from)].front();
    free_[static_cast<std::size_t>(from)].erase(free_[static_cast<std::size_t>(from)].begin());
    for (auto l = static_cast<std::uint32_t>(from); l < level; ++l)
    {
        const std::uint32_t half = tile.size / 2;
        insertSorted(free_[l + 1], {tile.x + half, tile.y, half});
        insertSorted(free_[l + 1], {tile.x, tile.y + half, half});
        insertSorted(free_[l + 1], {tile.x + half, tile.y + half, half});
        tile.size = half;
    }
    return tile;
}

void ShadowAtlasAllocator::release(const AtlasTile &tile)
{
    if (tile.size < minTile_ || tile.size > atlasSize_ || !std::has_single_bit(tile.size))
    {
        return;
    }
    // Déjà libre (elle-même ou une tuile libre plus grande qui la contient, après fusion) : sans effet.
    for (std::uint32_t l = 0; l <= levelOf(tile.size); ++l)
    {
        for (const AtlasTile &f : free_[l])
        {
            if (tile.x >= f.x && tile.y >= f.y && tile.x + tile.size <= f.x + f.size && tile.y + tile.size <= f.y + f.size)
            {
                return;
            }
        }
    }
    AtlasTile current = tile;
    std::uint32_t level = levelOf(current.size);
    while (true)
    {
        auto &list = free_[level];
        if (level == 0)
        {
            insertSorted(list, current);
            return;
        }
        const std::uint32_t parent = current.size * 2;
        const AtlasTile p{current.x - current.x % parent, current.y - current.y % parent, parent};
        const std::uint32_t h = current.size;
        const std::array<AtlasTile, 4> siblings{AtlasTile{p.x, p.y, h}, AtlasTile{p.x + h, p.y, h}, AtlasTile{p.x, p.y + h, h},
                                                AtlasTile{p.x + h, p.y + h, h}};
        bool allFree = true;
        for (const AtlasTile &s : siblings)
        {
            if (s != current && std::find(list.begin(), list.end(), s) == list.end())
            {
                allFree = false;
            }
        }
        if (!allFree)
        {
            insertSorted(list, current);
            return;
        }
        std::erase_if(list,
                      [&](const AtlasTile &t) { return t != current && std::find(siblings.begin(), siblings.end(), t) != siblings.end(); });
        current = p;
        --level;
    }
}

std::uint64_t ShadowAtlasAllocator::freeArea() const noexcept
{
    std::uint64_t area = 0;
    for (const auto &list : free_)
    {
        for (const AtlasTile &t : list)
        {
            area += static_cast<std::uint64_t>(t.size) * t.size;
        }
    }
    return area;
}

void ShadowHash::bytes(std::span<const std::byte> data) noexcept
{
    // Par mots de 8 octets : des milliers de matrices par image.
    const auto mix = [this](std::uint64_t word)
    {
        state_ = (state_ ^ word) * 0x9E3779B97F4A7C15ull;
        state_ ^= state_ >> 32;
    };
    for (; data.size() >= sizeof(std::uint64_t); data = data.subspan(sizeof(std::uint64_t)))
    {
        std::uint64_t word = 0;
        std::memcpy(&word, data.data(), sizeof word);
        mix(word);
    }
    if (!data.empty())
    {
        std::uint64_t word = 0;
        std::memcpy(&word, data.data(), data.size());
        mix(word);
    }
}

} // namespace orosmo::renderer
