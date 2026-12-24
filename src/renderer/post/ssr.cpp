// REN-15 (M10 L3) : réflexions écran. Références CPU (même formules et mêmes parcours que shaders/rhi/post/ssr_common.glsl :
// toute modification se reporte dans les deux, tests/renderer/ssr_tests.cpp les compare) et effet `SsrFeature` : pyramide de
// profondeur (la plus proche et la plus lointaine) en compute (marche Hi-Z), puis une passe plein écran qui suit les rayons et
// écrit la scène avec sa réflexion là où il y en a une, et une passe qui ne reporte que ces pixels dans la scène.
#include "orosmo/renderer/ssr.hpp"

#include "orosmo/renderer/gi_feature.hpp"
#include "orosmo/renderer/ibl.hpp"

#include <orosmo/core/log.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <span>
#include <string>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{
template <typename T> std::span<const std::byte> asBytes(const T &value) { return std::as_bytes(std::span(&value, 1)); }

// ssr_hiz.comp : un groupe fait quatre niveaux d'un carré de 16 × 16 texels de sa source ; deux dispatchs, huit niveaux (1 à 8).
constexpr std::uint32_t kPyramidGroupTexels = 16;
constexpr std::uint32_t kPyramidDispatchLevels = 4;
constexpr std::uint32_t kPyramidLevels = 2 * kPyramidDispatchLevels;
constexpr int kStartLevel = 2;               // niveau de départ de la marche Hi-Z (ssr.frag)
constexpr std::uint32_t kDrawnTileMarks = 4; // carrés marqués par côté d'un carré dessiné (ssr_tiles.vert)
constexpr std::uint32_t kMaxSteps = 256;
constexpr std::uint32_t kRefineSteps = 6; // dichotomie de la marche linéaire

std::uint32_t clampSteps(std::uint32_t steps) noexcept { return std::clamp<std::uint32_t>(steps, 1, kMaxSteps); }

// Taille du niveau 1 de la pyramide : la moitié de `size` agrandie au multiple de 2^kPyramidLevels, pour que chaque niveau soit
// exactement la moitié du précédent (aucun reste au bord).
std::uint32_t pyramidExtent(std::uint32_t size) noexcept
{
    constexpr std::uint32_t kCell = 1u << kPyramidLevels; // côté d'une case du dernier niveau, en pixels
    return (std::max(size, 1u) + kCell - 1) / kCell * (kCell / 2);
}

// Carrés de `side` pixels de côté qui couvrent `size`.
rhi::Extent2D tileCount(rhi::Extent2D size, std::uint32_t side) noexcept
{
    return {(size.width + side - 1) / side, (size.height + side - 1) / side};
}

// Bloc push_constant de ssr.frag (std430 : vec4 seulement).
struct TracePush
{
    glm::vec4 fades;  // x : début de l'atténuation par la rugosité, y : rugosité maximale, z : bord, w : intensité
    glm::vec4 ray;    // x : longueur (monde), y : épaisseur (monde), z : pas, w : dernier niveau de la pyramide
    glm::vec4 size;   // xy : taille de l'image en pixels, zw : son inverse
    glm::vec4 target; // xy : inverse de la taille couverte par la cible, en pixels (ssr_tiles.vert), z : pixels entre deux rayons guides
};
static_assert(sizeof(TracePush) == 64);

// Bloc push_constant de ssr_hiz.comp.
struct PyramidPush
{
    glm::ivec4 source; // xy : taille utile de la source
    glm::vec4 depth;   // x : épaisseur, y : 1 en projection orthographique, z : rugosité à partir de laquelle rien ne reflète
    glm::vec4 terms;   // xy : ssrDepthTerms (ssr_common.glsl)
};
static_assert(sizeof(PyramidPush) == 48);
} // namespace

// ── Références CPU ──────────────────────────────────────────────────────────────────────────────────────────────────

const char *toString(SsrTrace trace) noexcept { return trace == SsrTrace::kHiZ ? "hi-z" : "linear"; }

std::uint32_t ssrStepsFor(SsrQuality quality) noexcept
{
    switch (quality)
    {
        case SsrQuality::kLow:
            return 16;
        case SsrQuality::kMedium:
            return 32;
        case SsrQuality::kHigh:
            return 64;
    }
    return 32;
}

float ssrRoughnessFade(float roughness, float fadeStart, float maxRoughness) noexcept
{
    if (!(maxRoughness > 0.0f) || !(roughness < maxRoughness))
    {
        return 0.0f;
    }
    const float start = std::min(fadeStart, maxRoughness);
    if (roughness <= start)
    {
        return 1.0f;
    }
    return std::clamp((maxRoughness - roughness) / (maxRoughness - start), 0.0f, 1.0f);
}

float ssrEdgeFade(const glm::vec2 &uv, float border) noexcept
{
    if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
    {
        return 0.0f;
    }
    if (!(border > 0.0f))
    {
        return 1.0f;
    }
    const float nearest = std::min(std::min(uv.x, 1.0f - uv.x), std::min(uv.y, 1.0f - uv.y));
    return std::clamp(nearest / border, 0.0f, 1.0f);
}

float ssrDistanceFade(float fraction) noexcept { return std::clamp((1.0f - fraction) * 4.0f, 0.0f, 1.0f); }

namespace
{
float smoothstep01(float x) noexcept
{
    const float c = std::clamp(x, 0.0f, 1.0f);
    return c * c * (3.0f - 2.0f * c);
}
} // namespace

float ssrThicknessFade(float penetration, float thickness) noexcept
{
    if (!(thickness > 0.0f))
    {
        return penetration <= 0.0f ? 1.0f : 0.0f;
    }
    const float half = 0.5f * thickness;
    return 1.0f - smoothstep01((penetration - half) / half);
}

bool ssrOrthographic(const glm::mat4 &projection) noexcept { return projection[3][3] == 1.0f; }

glm::vec2 ssrDepthTerms(const glm::mat4 &projection) noexcept
{
    return ssrOrthographic(projection) ? glm::vec2(-projection[3][2], 1.0f) / projection[2][2]
                                       : glm::vec2(projection[2][2], 1.0f) / projection[3][2];
}

float ssrLinearDepth(float sceneDepth, const glm::vec2 &terms, bool orthographic) noexcept
{
    if (!(sceneDepth > 0.0f))
    {
        return 0.0f;
    }
    const float screen = terms.x + terms.y * sceneDepth;
    return orthographic ? -screen : 1.0f / screen;
}

float ssrTowardCameraFade(float directionZ) noexcept { return 1.0f - smoothstep01((directionZ - 0.25f) / 0.5f); }

float ssrConeRadius(float roughness, float rayPixels) noexcept
{
    const float r = std::clamp(roughness, 0.0f, 1.0f);
    return std::clamp(r * r * std::max(rayPixels, 0.0f), 0.0f, kSsrMaxConeRadius);
}

glm::vec3 ssrEnvBrdfApprox(const glm::vec3 &f0, float roughness, float nDotV) noexcept
{
    const glm::vec4 c0(-1.0f, -0.0275f, -0.572f, 0.022f);
    const glm::vec4 c1(1.0f, 0.0425f, 1.04f, -0.04f);
    const glm::vec4 r = std::clamp(roughness, 0.0f, 1.0f) * c0 + c1;
    const float a004 = std::min(r.x * r.x, std::exp2(-9.28f * std::clamp(nDotV, 0.0f, 1.0f))) * r.x + r.y;
    const float a = -1.04f * a004 + r.z;
    const float b = 1.04f * a004 + r.w;
    return f0 * a + glm::vec3(b);
}

namespace
{
glm::vec2 clipToUv(const glm::vec4 &clip) noexcept
{
    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
    return {ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f}; // blit.vert : v = 0 en haut
}
} // namespace

SsrRay ssrMakeRay(const glm::vec3 &viewPosition, const glm::vec3 &direction, const glm::mat4 &projection, float maxDistance,
                  float nearZ) noexcept
{
    SsrRay ray;
    if (!(viewPosition.z < nearZ) || !(maxDistance > 0.0f))
    {
        return ray;
    }
    float length = maxDistance;
    if (direction.z > 0.0f) // vers la caméra : s'arrête avant le plan proche
    {
        length = std::min(length, 0.99f * (nearZ - viewPosition.z) / direction.z);
    }
    const glm::vec3 end = viewPosition + direction * length;
    const glm::vec4 h0 = projection * glm::vec4(viewPosition, 1.0f);
    const glm::vec4 h1 = projection * glm::vec4(end, 1.0f);
    if (!(h0.w > 0.0f) || !(h1.w > 0.0f))
    {
        return ray;
    }
    ray.k0 = 1.0f / h0.w;
    ray.k1 = 1.0f / h1.w;
    ray.q0 = viewPosition.z * ray.k0;
    ray.q1 = end.z * ray.k1;
    ray.s0 = clipToUv(h0);
    ray.s1 = clipToUv(h1);
    if (ray.s0.x < 0.0f || ray.s0.x > 1.0f || ray.s0.y < 0.0f || ray.s0.y > 1.0f)
    {
        return ray;
    }
    // Fin dans l'écran : premier bord atteint dans le sens du rayon (dalle [0, 1]²).
    float tMax = 1.0f;
    const glm::vec2 d = ray.s1 - ray.s0;
    for (int axis = 0; axis < 2; ++axis)
    {
        if (d[axis] != 0.0f)
        {
            tMax = std::min(tMax, std::abs(((d[axis] > 0.0f ? 1.0f : 0.0f) - ray.s0[axis]) / d[axis]));
        }
    }
    ray.tMax = tMax;
    ray.leavesScreen = tMax < 1.0f;
    ray.valid = true;
    return ray;
}

float ssrRayDepth(const SsrRay &ray, float t) noexcept
{
    const float k = ray.k0 + (ray.k1 - ray.k0) * t;
    const float q = ray.q0 + (ray.q1 - ray.q0) * t;
    return -q / k;
}

float ssrRayTAtDepth(const SsrRay &ray, float depth, float fallback) noexcept
{
    // -(q0 + t dq) = depth (k0 + t dk)  =>  t = -(q0 + depth k0) / (dq + depth dk)
    const float denominator = (ray.q1 - ray.q0) + depth * (ray.k1 - ray.k0);
    if (std::abs(denominator) < 1e-12f)
    {
        return fallback;
    }
    return -(ray.q0 + depth * ray.k0) / denominator;
}

namespace
{
// Pyramide de réduction : niveau 0 = l'image (0 remplacé par `empty`), niveau i = `reduce` des cases 2x..2x+1 du niveau i - 1 qui
// existent. Un niveau a la moitié de la taille du précédent, arrondie au-dessus : la case x du niveau i couvre les pixels de x << i à
// (x + 1) << i, bornés à l'image (mêmes valeurs que shaders/rhi/post/ssr_hiz.comp).
template <typename Reduce> std::vector<SsrDepthImage> buildPyramid(const SsrDepthImage &linearDepth, float empty, Reduce reduce)
{
    std::vector<SsrDepthImage> levels;
    if (linearDepth.width == 0 || linearDepth.height == 0)
    {
        return levels;
    }
    SsrDepthImage first = linearDepth;
    for (float &d : first.depth)
    {
        d = d > 0.0f ? d : empty;
    }
    levels.push_back(std::move(first));
    while (levels.back().width > 1 || levels.back().height > 1)
    {
        const SsrDepthImage &source = levels.back();
        SsrDepthImage next;
        next.width = (source.width + 1) / 2;
        next.height = (source.height + 1) / 2;
        next.depth.reserve(std::size_t{next.width} * next.height);
        for (std::uint32_t y = 0; y < next.height; ++y)
        {
            const std::uint32_t y1 = std::min(y * 2 + 1, source.height - 1);
            for (std::uint32_t x = 0; x < next.width; ++x)
            {
                const std::uint32_t x1 = std::min(x * 2 + 1, source.width - 1);
                next.depth.push_back(
                    reduce(reduce(source.at(x * 2, y * 2), source.at(x1, y * 2)), reduce(source.at(x * 2, y1), source.at(x1, y1))));
            }
        }
        levels.push_back(std::move(next));
    }
    return levels;
}
} // namespace

std::vector<SsrDepthImage> ssrBuildPyramid(const SsrDepthImage &linearDepth)
{
    return buildPyramid(linearDepth, kSsrFar, [](float a, float b) { return std::min(a, b); });
}

std::vector<SsrDepthImage> ssrBuildFarthestPyramid(const SsrDepthImage &linearDepth)
{
    return buildPyramid(linearDepth, 0.0f, [](float a, float b) { return std::max(a, b); });
}

namespace
{
glm::uvec2 texelOf(const glm::vec2 &uv, std::uint32_t width, std::uint32_t height) noexcept
{
    const float x = std::clamp(std::floor(uv.x * static_cast<float>(width)), 0.0f, static_cast<float>(width - 1));
    const float y = std::clamp(std::floor(uv.y * static_cast<float>(height)), 0.0f, static_cast<float>(height - 1));
    return {static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)};
}

// Longueur du rayon entier (t de 0 à 1) en pixels du niveau 0.
float pixelLength(const SsrRay &ray, std::uint32_t width, std::uint32_t height) noexcept
{
    const glm::vec2 d = (ray.s1 - ray.s0) * glm::vec2(static_cast<float>(width), static_cast<float>(height));
    return std::max(std::max(std::abs(d.x), std::abs(d.y)), 1e-6f);
}
} // namespace

SsrHit ssrTraceLinear(const SsrRay &ray, const SsrDepthImage &linearDepth, std::uint32_t steps, float thickness) noexcept
{
    SsrHit result;
    if (!ray.valid || linearDepth.width == 0 || linearDepth.height == 0 || !(ray.tMax > 0.0f))
    {
        return result;
    }
    const std::uint32_t count = clampSteps(steps);
    const float onePixel = 1.0f / pixelLength(ray, linearDepth.width, linearDepth.height);
    const float dt = std::max(ray.tMax / static_cast<float>(count), onePixel); // au moins un pixel par pas
    const auto sceneAt = [&](float t)
    {
        const glm::uvec2 p = texelOf(ray.s0 + (ray.s1 - ray.s0) * t, linearDepth.width, linearDepth.height);
        return linearDepth.at(p.x, p.y);
    };
    float previous = 0.0f;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const float t = std::min(onePixel + dt * static_cast<float>(i), ray.tMax);
        ++result.iterations;
        const float scene = sceneAt(t);
        const float depth = ssrRayDepth(ray, t);
        if (scene > 0.0f && depth >= scene)
        {
            const float stepDepth = std::abs(depth - ssrRayDepth(ray, previous));
            if (depth - scene <= thickness + stepDepth)
            {
                float lo = previous;
                float hi = t;
                for (std::uint32_t r = 0; r < kRefineSteps; ++r)
                {
                    const float mid = 0.5f * (lo + hi);
                    const float s = sceneAt(mid);
                    if (s > 0.0f && ssrRayDepth(ray, mid) >= s)
                    {
                        hi = mid;
                    }
                    else
                    {
                        lo = mid;
                    }
                }
                // Profondeur derrière la surface au point trouvé : au-delà de l'épaisseur (le pas a sauté derrière un bord),
                // le rayon continue.
                const float penetration = std::max(ssrRayDepth(ray, hi) - sceneAt(hi), 0.0f);
                if (penetration <= thickness)
                {
                    result.hit = true;
                    result.t = hi;
                    result.uv = ray.s0 + (ray.s1 - ray.s0) * hi;
                    result.penetration = penetration;
                    return result;
                }
            }
        }
        previous = t;
        if (t >= ray.tMax)
        {
            break;
        }
    }
    return result;
}

SsrGuidedStart ssrGuidedStart(const SsrRay &ray, const std::array<glm::vec2, 4> &guides, const glm::vec2 &size,
                              std::uint32_t spacing) noexcept
{
    glm::vec2 lowest = guides[0];
    glm::vec2 highest = guides[0];
    for (const glm::vec2 &guide : guides)
    {
        lowest = glm::min(lowest, guide);
        highest = glm::max(highest, guide);
    }
    if (lowest == glm::vec2(kSsrGuideMiss) && highest == glm::vec2(kSsrGuideMiss))
    {
        return {.missed = true};
    }
    const glm::vec2 spread = (highest - lowest) * size;
    if (std::min(lowest.x, lowest.y) < 0.0f || std::max(spread.x, spread.y) > kSsrGuideAgreement * static_cast<float>(spacing))
    {
        return {};
    }
    const glm::vec2 p0 = ray.s0 * size;
    const glm::vec2 d = (ray.s1 - ray.s0) * size;
    const float onePixel = 1.0f / std::max(std::max(std::abs(d.x), std::abs(d.y)), 1e-6f);
    float nearest = std::numeric_limits<float>::max();
    for (const glm::vec2 &guide : guides)
    {
        nearest = std::min(nearest, glm::dot(guide * size - p0, d) / glm::dot(d, d));
    }
    return {.t = std::max(nearest - onePixel, onePixel)};
}

SsrHit ssrTraceHiZ(const SsrRay &ray, std::span<const SsrDepthImage> pyramid, std::span<const SsrDepthImage> farthest, std::uint32_t steps,
                   float thickness, float start) noexcept
{
    SsrHit result;
    if (!ray.valid || pyramid.empty() || pyramid[0].width == 0 || !(ray.tMax > 0.0f) ||
        (!farthest.empty() && farthest.size() != pyramid.size()))
    {
        return result;
    }
    // Deux itérations par pas : longer une silhouette coûte une descente et un saut par texel (M10 bis).
    const std::uint32_t count = ssrHiZIterations(steps);
    const glm::vec2 size0(static_cast<float>(pyramid[0].width), static_cast<float>(pyramid[0].height));
    const glm::ivec2 last(static_cast<int>(pyramid[0].width) - 1, static_cast<int>(pyramid[0].height) - 1);
    const glm::vec2 p0 = ray.s0 * size0;
    glm::vec2 d = (ray.s1 - ray.s0) * size0; // texels du niveau 0 par unité de t
    d.x = std::abs(d.x) < 1e-6f ? 1e-6f : d.x;
    d.y = std::abs(d.y) < 1e-6f ? 1e-6f : d.y;
    const glm::vec2 inverseD = 1.0f / d;
    const glm::ivec2 forward(d.x > 0.0f ? 1 : 0, d.y > 0.0f ? 1 : 0); // bord de sortie d'une case : le suivant, ou celui de la case
    const float onePixel = std::min(std::abs(inverseD.x), std::abs(inverseD.y));
    const float nudge = 0.01f * onePixel; // passe la frontière d'une case
    const int maxLevel = static_cast<int>(pyramid.size()) - 1;
    const auto texelAt = [&](float t) { return glm::clamp(glm::ivec2(p0 + d * t), glm::ivec2(0), last); };
    // Profondeur du rayon : (n.x + n.y t) / (k.x + k.y t) ; elle dépasse z quand a.x + a.y t > 0, avec a = n - z k.
    const glm::vec2 n(-ray.q0, ray.q0 - ray.q1);
    const glm::vec2 k(ray.k0, ray.k1 - ray.k0);
    const bool away = ray.q1 * ray.k0 <= ray.q0 * ray.k1; // s'éloigne de la caméra
    float t = std::max(start, onePixel);
    int level = std::min(start > 0.0f ? 1 : kStartLevel, maxLevel);
    bool parentFailed = start > 0.0f; // la case au-dessus a déjà été essayée : inutile d'y remonter avant d'en sortir
    for (std::uint32_t i = 0; i < count && t < ray.tMax; ++i)
    {
        ++result.iterations;
        const SsrDepthImage &image = pyramid[static_cast<std::size_t>(level)];
        const glm::ivec2 texel = texelAt(t);
        const glm::uvec2 cell(texel >> level);
        const glm::vec2 exits = (glm::vec2((glm::ivec2(cell) + forward) << level) - p0) * inverseD;
        const float tExit = std::max(std::min(exits.x, exits.y), t);
        const float tEnd = std::min(tExit, ray.tMax);
        const float closestDepth = image.at(cell.x, cell.y);
        // Sans pyramide lointaine, une case n'est sautée par derrière qu'au niveau 0 (le texel lui-même).
        const float farthestDepth =
            !farthest.empty() ? farthest[static_cast<std::size_t>(level)].at(cell.x, cell.y) : (level == 0 ? closestDepth : kSsrFar);
        const glm::vec2 closestPlane = n - closestDepth * k;
        const glm::vec2 farthestPlane = n - (farthestDepth + thickness) * k;
        const float tNear = away ? t : tEnd; // le bout du rayon le plus près de la caméra, dans la case
        const float tFar = away ? tEnd : t;
        // Devant tout ce que couvre la case, ou derrière tout, au-delà de l'épaisseur : la case est sautée et le rayon remonte d'un
        // niveau, sauf si la case au-dessus a déjà échoué et qu'il y est encore.
        const bool inFront = closestPlane.x + closestPlane.y * tFar < 0.0f;
        const bool behind = farthestPlane.x + farthestPlane.y * tNear > 0.0f;
        if (inFront || behind)
        {
            t = tExit + nudge;
            parentFailed = parentFailed && (texelAt(t) >> (level + 1)) == (texel >> (level + 1));
            if (!parentFailed && (inFront || !farthest.empty())) // sans pyramide lointaine, derrière : le texel suivant au même niveau
            {
                level = std::min(level + 1, maxLevel);
            }
            continue;
        }
        if (level == 0)
        {
            result.hit = true;
            result.t = std::clamp(ssrRayTAtDepth(ray, closestDepth, t), t, tEnd); // bornée à la traversée du texel
            result.uv = ray.s0 + (ray.s1 - ray.s0) * result.t;
            result.penetration = std::max(ssrRayDepth(ray, tNear) - closestDepth, 0.0f);
            return result;
        }
        // Rien à toucher avant que le rayon n'atteigne la plus proche (ou, en revenant, la plus lointaine) : il y va tout droit.
        const float plane = away ? closestDepth : farthestDepth + thickness;
        t = std::clamp(ssrRayTAtDepth(ray, plane, t), t, tEnd);
        --level;
        parentFailed = true;
    }
    return result;
}

std::uint32_t ssrHiZIterations(std::uint32_t steps) noexcept { return 2 * clampSteps(steps); }

std::uint32_t ssrGuideSpacing(std::uint32_t spacing) noexcept { return std::bit_floor(std::clamp<std::uint32_t>(spacing, 1, 8)); }

SsrTrace ssrTraceFor(const rhi::Capabilities &capabilities, const SsrSettings &settings) noexcept
{
    return settings.preferHiZ && capabilities.compute ? SsrTrace::kHiZ : SsrTrace::kLinear;
}

// ── SsrFeature ──────────────────────────────────────────────────────────────────────────────────────────────────────

namespace
{
// Règle 11 : écrire du RG32F en compute est facultatif sous Vulkan (shaderStorageImageExtendedFormats). Refusé : marche linéaire.
bool pyramidFormatSupported(rhi::Device &device)
{
    auto texture = device.createTexture({.format = rhi::Format::kRG32Float,
                                         .size = {1, 1, 1},
                                         .usage = rhi::TextureUsage::kStorage | rhi::TextureUsage::kSampled,
                                         .debugName = "post.ssr.hiz (format probe)"});
    if (!texture)
    {
        LOG_INFO("SsrFeature: no RG32F storage image (", texture.error().message, "); the linear march is used");
        return false;
    }
    device.destroy(*texture);
    return true;
}
} // namespace

core::Result<std::unique_ptr<SsrFeature>> SsrFeature::create(std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "SsrFeature::create: null context");
    }
    std::unique_ptr<SsrFeature> feature(new SsrFeature(std::move(context)));
    if (auto linear = feature->traceProgram(March::kLinear, false, false); !linear)
    {
        return std::unexpected(linear.error());
    }
    if (feature->context_->device().capabilities().compute && pyramidFormatSupported(feature->context_->device()))
    {
        auto fromDepth = feature->context_->library().loadCompute(feature->context_->shaderDirectory() / "post" / "ssr_hiz.comp",
                                                                  {{"OROSMO_SSR_FROM_DEPTH", "1"}});
        if (!fromDepth)
        {
            return std::unexpected(fromDepth.error());
        }
        auto reduce = feature->context_->computeProgram("ssr_hiz.comp");
        if (!reduce)
        {
            return std::unexpected(reduce.error());
        }
        feature->pyramidFromDepth_ = *fromDepth;
        feature->pyramidReduce_ = *reduce;
    }
    for (const SsrTrace trace : {SsrTrace::kLinear, SsrTrace::kHiZ})
    {
        auto composite = feature->context_->library().loadGraphics(feature->vertexShader(trace),
                                                                   feature->context_->shaderDirectory() / "post" / "ssr_composite.frag");
        if (!composite)
        {
            return std::unexpected(composite.error());
        }
        feature->composite_[trace == SsrTrace::kHiZ ? 1 : 0] = *composite;
    }
    return feature;
}

AovSet SsrFeature::requiredAovs() const { return {Aov::kNormals, Aov::kReflectance}; }

core::Result<> SsrFeature::prepare(const FrameData &frame)
{
    orthographic_ = ssrOrthographic(frame.proj);
    depthTerms_ = ssrDepthTerms(frame.proj);
    return {};
}

std::filesystem::path SsrFeature::vertexShader(SsrTrace trace) const
{
    const std::filesystem::path &directory = context_->shaderDirectory();
    return trace == SsrTrace::kHiZ ? directory / "post" / "ssr_tiles.vert" : directory / "blit.vert";
}

core::Result<std::shared_ptr<ShaderProgram>> SsrFeature::traceProgram(March march, bool environment, bool probes)
{
    std::shared_ptr<ShaderProgram> &slot = programs_[static_cast<std::size_t>(march)][environment ? 1 : 0][probes ? 1 : 0];
    if (slot != nullptr)
    {
        return slot;
    }
    std::vector<Define> defines;
    if (march != March::kLinear)
    {
        defines.push_back({"OROSMO_SSR_HIZ", "1"});
    }
    if (march == March::kGuide)
    {
        defines.push_back({"OROSMO_SSR_GUIDE", "1"});
    }
    if (march == March::kGuided)
    {
        defines.push_back({"OROSMO_SSR_GUIDED", "1"});
    }
    if (environment)
    {
        defines.push_back({"OROSMO_SSR_IBL", "1"});
    }
    if (probes)
    {
        const std::vector<Define> gi = giDefines();
        defines.insert(defines.end(), gi.begin(), gi.end());
    }
    auto program = context_->library().loadGraphics(vertexShader(march == March::kLinear ? SsrTrace::kLinear : SsrTrace::kHiZ),
                                                    context_->shaderDirectory() / "post" / "ssr.frag", defines);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    slot = *program;
    return slot;
}

SsrFeature::HiZTextures SsrFeature::declareHiZ(RenderGraph &graph, RgTexture depth, RgTexture reflectance, rhi::Extent2D size)
{
    // Le niveau 0 serait une copie de la profondeur de la scène : la marche la lit elle-même, la pyramide commence au niveau 1 (G1310).
    const RgTexture pyramid = graph.createTexture(kPyramidTexture, {.format = rhi::Format::kRG32Float,
                                                                    .size = {pyramidExtent(size.width), pyramidExtent(size.height)},
                                                                    .mipLevels = kPyramidLevels,
                                                                    .usage = rhi::TextureUsage::kStorage | rhi::TextureUsage::kSampled});
    const RgTexture tiles = graph.createTexture(kTilesTexture, {.format = rhi::Format::kR32Uint,
                                                                .size = tileCount(size, kPyramidGroupTexels),
                                                                .usage = rhi::TextureUsage::kStorage | rhi::TextureUsage::kSampled});
    const float thickness = std::max(settings_.thickness, 0.0f);
    const float maxRoughness = settings_.intensity > 0.0f ? settings_.maxRoughness : 0.0f; // 0 : rien ne reflète, aucun carré
    const auto execute = [this, depth, reflectance, pyramid, tiles, size, thickness, maxRoughness](RenderPassContext &ctx) -> core::Result<>
    {
        const rhi::TextureHandle texture = ctx.texture(pyramid);
        rhi::CommandEncoder &e = ctx.encoder();
        rhi::Extent2D source = size;
        for (std::uint32_t first = 0; first < kPyramidLevels; first += kPyramidDispatchLevels)
        {
            auto pipeline = context_->pipelines().compute(first == 0 ? *pyramidFromDepth_ : *pyramidReduce_);
            if (!pipeline)
            {
                return std::unexpected(pipeline.error());
            }
            rhi::BindGroupDesc desc;
            desc.debugName = "post.ssr.hiz";
            const auto image = [&desc](std::uint32_t binding, rhi::TextureHandle target, std::uint32_t mip)
            { desc.entries.push_back({.binding = binding, .type = rhi::BindingType::kStorageImage, .texture = target, .mipLevel = mip}); };
            if (first == 0)
            {
                desc.entries.push_back({.binding = 0,
                                        .type = rhi::BindingType::kSampledTexture,
                                        .texture = ctx.texture(depth),
                                        .sampler = context_->nearestSampler()});
                image(5, ctx.texture(tiles), 0);
                desc.entries.push_back({.binding = 6,
                                        .type = rhi::BindingType::kSampledTexture,
                                        .texture = ctx.texture(reflectance),
                                        .sampler = context_->nearestSampler()});
            }
            else
            {
                image(0, texture, first - 1);
            }
            for (std::uint32_t i = 0; i < kPyramidDispatchLevels; ++i)
            {
                image(1 + i, texture, first + i);
            }
            auto group = frameGroup(desc);
            if (!group)
            {
                return std::unexpected(group.error());
            }
            const PyramidPush push{{static_cast<int>(source.width), static_cast<int>(source.height), 0, 0},
                                   {thickness, orthographic_ ? 1.0f : 0.0f, maxRoughness, 0.0f},
                                   {depthTerms_, 0.0f, 0.0f}};
            e.bindComputePipeline(*pipeline);
            e.setBindGroup(0, *group);
            e.setPushConstants(asBytes(push));
            // Le quatrième niveau écrit a un texel par groupe : c'est la source, et sa taille utile, du dispatch suivant.
            source = tileCount(source, kPyramidGroupTexels);
            e.dispatch(source.width, source.height, 1);
        }
        return {};
    };
    graph.addPass("post.ssr.hiz", PassType::kGeneric, execute).read(depth).read(reflectance).write(pyramid).write(tiles);
    return {.pyramid = pyramid, .tiles = tiles};
}

std::optional<std::uint64_t> SsrFeature::declareSignature() const
{
    // L'IBL et les sondes lues (`hasFrameBinding`) sont dans les signatures de leurs plugins.
    const SsrSettings &s = settings_;
    const std::uint64_t mixed =
        mixPassSignature(0, {s.roughnessFadeStart, s.maxRoughness, s.edgeFade, s.intensity, s.maxDistance, s.thickness});
    return mixPassSignature(mixPassSignature(mixed, std::uint64_t{s.guideSpacing}),
                            (std::uint64_t{s.steps} << 1) | (s.preferHiZ ? 1u : 0u));
}

core::Result<> SsrFeature::declare(RenderGraphBuilder &builder)
{
    RenderGraph &graph = builder.graph();
    const RgTexture scene = builder.resources().sceneColor;
    const RgTexture normals = builder.aov(Aov::kNormals);
    const RgTexture reflectance = builder.aov(Aov::kReflectance);
    const RgTexture depth = builder.resources().sceneDepth;
    if (!normals.valid() || !reflectance.valid() || !depth.valid())
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "SsrFeature: the normals and reflectance AOVs are not active, or the scene has no depth");
    }
    const rhi::Extent2D size = builder.resources().renderSize;
    const SsrTrace trace = pyramidReduce_ != nullptr ? ssrTraceFor(builder.capabilities(), settings_) : SsrTrace::kLinear;
    const bool environment = builder.hasFrameBinding(kIblEnvironmentBinding) && builder.hasFrameBinding(kIblBrdfLutBinding) &&
                             builder.hasFrameBinding(kIblParamsBinding);
    const bool probes = builder.hasFrameBinding(kGiDataBinding) && builder.hasFrameBinding(kGiReflectionBinding);
    const std::uint32_t spacing = trace == SsrTrace::kHiZ ? ssrGuideSpacing(settings_.guideSpacing) : 1;
    auto program = traceProgram(trace == SsrTrace::kLinear ? March::kLinear
                                : spacing > 1              ? March::kGuided
                                                           : March::kHiZ,
                                environment, probes);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    lastTrace_ = trace;
    usedEnvironment_ = environment;
    usedProbes_ = probes;

    HiZTextures hiZ;
    if (trace == SsrTrace::kHiZ)
    {
        hiZ = declareHiZ(graph, depth, reflectance, size);
    }
    // Hi-Z : seulement les carrés qui peuvent refléter (six sommets par carré, ssr_tiles.vert) ; sinon un triangle plein écran.
    const rhi::Extent2D drawn = tileCount(size, kPyramidGroupTexels * kDrawnTileMarks);
    const std::uint32_t vertices = hiZ.tiles.valid() ? 6 * drawn.width * drawn.height : 3;

    const SsrSettings s = settings_;
    const glm::vec2 pixels(static_cast<float>(size.width), static_cast<float>(size.height));
    const TracePush push{{s.roughnessFadeStart, s.maxRoughness, s.edgeFade, std::max(s.intensity, 0.0f)},
                         {std::max(s.maxDistance, 0.0f), std::max(s.thickness, 0.0f), static_cast<float>(clampSteps(s.steps)),
                          static_cast<float>(kPyramidLevels)},
                         {pixels, 1.0f / pixels},
                         {1.0f / pixels, static_cast<float>(spacing), 0.0f}};
    // Une passe de ssr.frag : les rayons guides (`guides` nul, cible à taille réduite) ou les reflets.
    const auto march = [this, scene, normals, reflectance, depth, hiZ, vertices](std::shared_ptr<ShaderProgram> shader, TracePush constants,
                                                                                 rhi::Format format, RgTexture guides)
    {
        return [=, this](RenderPassContext &ctx) -> core::Result<>
        {
            if (ctx.frame() == nullptr || ctx.frame()->group.isNull())
            {
                return makeError(ErrorCode::kInvalidArgument, "post.ssr: the frame has no group 0 (FrameData)");
            }
            auto pipeline = fullscreenPipeline(*shader, format);
            if (!pipeline)
            {
                return std::unexpected(pipeline.error());
            }
            rhi::BindGroupDesc desc;
            desc.debugName = "post.ssr.trace";
            const auto sampled = [&ctx, &desc](std::uint32_t binding, RgTexture texture, rhi::SamplerHandle sampler)
            {
                if (texture.valid())
                {
                    desc.entries.push_back({.binding = binding,
                                            .type = rhi::BindingType::kSampledTexture,
                                            .texture = ctx.texture(texture),
                                            .sampler = sampler});
                }
            };
            sampled(0, scene, context_->linearSampler());
            sampled(1, normals, context_->nearestSampler());
            sampled(2, reflectance, context_->nearestSampler());
            sampled(3, depth, context_->nearestSampler());
            sampled(5, hiZ.pyramid, context_->nearestSampler());
            sampled(6, hiZ.tiles, context_->nearestSampler());
            sampled(7, guides, context_->nearestSampler());
            auto group = frameGroup(desc);
            if (!group)
            {
                return std::unexpected(group.error());
            }
            rhi::CommandEncoder &e = ctx.encoder();
            e.setPipeline(*pipeline);
            e.setBindGroup(0, ctx.frame()->group); // FrameData 2, IBL 5 à 7
            e.setBindGroup(1, *group);
            e.setPushConstants(asBytes(constants));
            e.draw(vertices);
            return {};
        };
    };
    RgTexture guides;
    if (spacing > 1)
    {
        auto guide = traceProgram(March::kGuide, false, false);
        if (!guide)
        {
            return std::unexpected(guide.error());
        }
        const rhi::Extent2D guideSize = tileCount(size, spacing);
        TracePush constants = push;
        constants.target.x = 1.0f / static_cast<float>(guideSize.width * spacing);
        constants.target.y = 1.0f / static_cast<float>(guideSize.height * spacing);
        guides = graph.createTexture(kGuidesTexture, {.format = rhi::Format::kRG32Float, .size = guideSize});
        graph.addPass("post.ssr.guide", PassType::kRaster, march(*guide, constants, rhi::Format::kRG32Float, {}))
            .read(scene)
            .read(normals)
            .read(reflectance)
            .read(depth)
            .read(hiZ.pyramid)
            .read(hiZ.tiles)
            .writeColor(guides, rhi::LoadOp::kClear, {-2.0f, -2.0f, 0.0f, 0.0f}); // −2 : ne reflète pas
    }
    const RgTexture out = graph.createTexture("post.ssr.out", {.format = rhi::Format::kRGBA16Float, .size = size});
    auto pass = graph.addPass("post.ssr.trace", PassType::kRaster, march(*program, push, rhi::Format::kRGBA16Float, guides));
    pass.read(scene)
        .read(normals)
        .read(reflectance)
        .read(depth)
        .writeColor(out, rhi::LoadOp::kClear, {0.0f, 0.0f, 0.0f, 0.0f}); // alpha 0 : pas de reflet à ce pixel
    if (hiZ.pyramid.valid())
    {
        pass.read(hiZ.pyramid).read(hiZ.tiles);
    }
    if (guides.valid())
    {
        pass.read(guides);
    }
    auto composite = graph.addPass("post.ssr.composite", PassType::kRaster,
                                   [this, scene, out, hiZ, vertices, push,
                                    shader = composite_[trace == SsrTrace::kHiZ ? 1 : 0]](RenderPassContext &ctx) -> core::Result<>
                                   {
                                       auto pipeline =
                                           fullscreenPipeline(*shader, ctx.desc(scene).format, {},
                                                              rhi::ColorWriteMask::kR | rhi::ColorWriteMask::kG | rhi::ColorWriteMask::kB);
                                       if (!pipeline)
                                       {
                                           return std::unexpected(pipeline.error());
                                       }
                                       rhi::BindGroupDesc desc;
                                       desc.debugName = "post.ssr.composite";
                                       desc.entries.push_back({.binding = 0,
                                                               .type = rhi::BindingType::kSampledTexture,
                                                               .texture = ctx.texture(out),
                                                               .sampler = context_->nearestSampler()});
                                       if (hiZ.tiles.valid())
                                       {
                                           desc.entries.push_back({.binding = 6,
                                                                   .type = rhi::BindingType::kSampledTexture,
                                                                   .texture = ctx.texture(hiZ.tiles),
                                                                   .sampler = context_->nearestSampler()});
                                       }
                                       auto group = frameGroup(desc);
                                       if (!group)
                                       {
                                           return std::unexpected(group.error());
                                       }
                                       rhi::CommandEncoder &e = ctx.encoder();
                                       e.setPipeline(*pipeline);
                                       e.setBindGroup(1, *group);
                                       if (hiZ.tiles.valid())
                                       {
                                           e.setPushConstants(asBytes(push)); // la taille de l'image (ssr_tiles.vert)
                                       }
                                       e.draw(vertices);
                                       return {};
                                   });
    composite.read(out).writeColor(scene, rhi::LoadOp::kLoad);
    if (hiZ.tiles.valid())
    {
        composite.read(hiZ.tiles);
    }
    return {};
}

} // namespace orosmo::renderer
