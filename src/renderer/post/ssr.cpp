// REN-15 (M10 L3) : réflexions écran. Références CPU (même formules et mêmes parcours que shaders/rhi/post/ssr_common.glsl :
// toute modification se reporte dans les deux, tests/renderer/ssr_tests.cpp les compare) et effet `SsrFeature` : pyramides de
// profondeur (la plus proche et la plus lointaine) en compute (marche Hi-Z), puis une passe plein écran qui suit les rayons et
// compose la réflexion dans une copie de la scène, recopiée dans la scène.
#include "orosmo/renderer/ssr.hpp"

#include "orosmo/renderer/gi_feature.hpp"
#include "orosmo/renderer/ibl.hpp"

#include <algorithm>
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

constexpr std::uint32_t kPyramidWorkgroup = 8; // local_size de ssr_hiz.comp
constexpr std::uint32_t kMaxSteps = 256;
constexpr std::uint32_t kRefineSteps = 6; // dichotomie de la marche linéaire

std::uint32_t clampSteps(std::uint32_t steps) noexcept { return std::clamp<std::uint32_t>(steps, 1, kMaxSteps); }

std::uint32_t pyramidLevels(rhi::Extent2D size) noexcept
{
    std::uint32_t levels = 1;
    std::uint32_t largest = std::max(size.width, size.height);
    while (largest > 1)
    {
        largest >>= 1;
        ++levels;
    }
    return levels;
}

std::uint32_t groupsFor(std::uint32_t count, std::uint32_t size) noexcept { return (count + size - 1) / size; }

// Bloc push_constant de ssr.frag (std430 : vec4 seulement).
struct TracePush
{
    glm::vec4 fades; // x : début de l'atténuation par la rugosité, y : rugosité maximale, z : bord, w : intensité
    glm::vec4 ray;   // x : longueur (monde), y : épaisseur (monde), z : pas, w : niveaux de la pyramide
};
static_assert(sizeof(TracePush) == 32);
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
    // Fin dans l'écran : premier bord atteint (dalle [0, 1]²).
    float tMax = 1.0f;
    const glm::vec2 d = ray.s1 - ray.s0;
    for (int axis = 0; axis < 2; ++axis)
    {
        if (ray.s1[axis] > 1.0f)
        {
            tMax = std::min(tMax, (1.0f - ray.s0[axis]) / d[axis]);
        }
        else if (ray.s1[axis] < 0.0f)
        {
            tMax = std::min(tMax, (0.0f - ray.s0[axis]) / d[axis]);
        }
    }
    ray.tMax = std::max(tMax, 0.0f);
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
// Pyramide de réduction : niveau 0 = l'image (0 remplacé par `empty`), niveau i = `reduce` des cases 2x..2x+1 du niveau i - 1, la
// dernière case d'un bord impair prenant aussi le reste (même règle que shaders/rhi/post/ssr_hiz.comp).
template <typename Reduce>
std::vector<SsrDepthImage> buildPyramid(const SsrDepthImage &linearDepth, float empty, float start, Reduce reduce)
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
        next.width = std::max(source.width / 2, 1u);
        next.height = std::max(source.height / 2, 1u);
        next.depth.assign(std::size_t{next.width} * next.height, start);
        for (std::uint32_t y = 0; y < next.height; ++y)
        {
            for (std::uint32_t x = 0; x < next.width; ++x)
            {
                const std::uint32_t x0 = std::min(x * 2, source.width - 1);
                const std::uint32_t y0 = std::min(y * 2, source.height - 1);
                const std::uint32_t x1 = x == next.width - 1 ? source.width - 1 : std::min(x * 2 + 1, source.width - 1);
                const std::uint32_t y1 = y == next.height - 1 ? source.height - 1 : std::min(y * 2 + 1, source.height - 1);
                float value = start;
                for (std::uint32_t sy = y0; sy <= y1; ++sy)
                {
                    for (std::uint32_t sx = x0; sx <= x1; ++sx)
                    {
                        value = reduce(value, source.at(sx, sy));
                    }
                }
                next.depth[std::size_t{y} * next.width + x] = value;
            }
        }
        levels.push_back(std::move(next));
    }
    return levels;
}
} // namespace

std::vector<SsrDepthImage> ssrBuildPyramid(const SsrDepthImage &linearDepth)
{
    return buildPyramid(linearDepth, kSsrFar, kSsrFar, [](float a, float b) { return std::min(a, b); });
}

std::vector<SsrDepthImage> ssrBuildFarthestPyramid(const SsrDepthImage &linearDepth)
{
    return buildPyramid(linearDepth, 0.0f, 0.0f, [](float a, float b) { return std::max(a, b); });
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

SsrHit ssrTraceHiZ(const SsrRay &ray, std::span<const SsrDepthImage> pyramid, std::span<const SsrDepthImage> farthest, std::uint32_t steps,
                   float thickness) noexcept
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
    const glm::vec2 d0 = (ray.s1 - ray.s0) * size0; // texels du niveau 0 par unité de t
    const float onePixel = 1.0f / pixelLength(ray, pyramid[0].width, pyramid[0].height);
    const float nudge = 0.01f * onePixel; // passe la frontière d'une case
    const int maxLevel = static_cast<int>(pyramid.size()) - 1;
    float t = onePixel;
    int level = 0;
    for (std::uint32_t i = 0; i < count && t < ray.tMax; ++i)
    {
        ++result.iterations;
        const SsrDepthImage &image = pyramid[static_cast<std::size_t>(level)];
        const glm::vec2 p = (ray.s0 + (ray.s1 - ray.s0) * t) * size0;
        const glm::uvec2 texel0 = texelOf(p / size0, pyramid[0].width, pyramid[0].height);
        const glm::uvec2 cell = glm::min(texel0 >> glm::uvec2(static_cast<unsigned>(level)), glm::uvec2(image.width - 1, image.height - 1));
        // Bornes de la case en texels du niveau 0 (la dernière case d'un bord prend le reste).
        const glm::vec2 lo = glm::vec2(cell << glm::uvec2(static_cast<unsigned>(level)));
        const glm::vec2 hi(cell.x == image.width - 1 ? size0.x : static_cast<float>((cell.x + 1) << level),
                           cell.y == image.height - 1 ? size0.y : static_cast<float>((cell.y + 1) << level));
        float exit = std::numeric_limits<float>::max();
        for (int axis = 0; axis < 2; ++axis)
        {
            if (d0[axis] > 0.0f)
            {
                exit = std::min(exit, (hi[axis] - p[axis]) / d0[axis]);
            }
            else if (d0[axis] < 0.0f)
            {
                exit = std::min(exit, (lo[axis] - p[axis]) / d0[axis]);
            }
        }
        const float tExit = t + std::max(exit, 0.0f);
        const float tEnd = std::min(tExit, ray.tMax);
        const float closest = image.at(cell.x, cell.y);
        const float r0 = ssrRayDepth(ray, t);
        const float r1 = ssrRayDepth(ray, tEnd);
        // Devant tout ce que couvre la case, ou derrière tout, au-delà de l'épaisseur (pyramide la plus lointaine ; au niveau 0,
        // le texel lui-même) : la case est sautée et le rayon remonte d'un niveau.
        const float farthestDepth =
            !farthest.empty() ? farthest[static_cast<std::size_t>(level)].at(cell.x, cell.y) : (level == 0 ? closest : kSsrFar);
        const bool inFront = std::max(r0, r1) < closest;
        const bool behind = std::min(r0, r1) - farthestDepth > thickness;
        if (inFront || behind)
        {
            t = tExit + nudge;
            if (inFront || !farthest.empty()) // sans pyramide lointaine, derrière : le texel suivant au même niveau
            {
                level = std::min(level + 1, maxLevel);
            }
            continue;
        }
        if (level > 0)
        {
            --level;
            continue;
        }
        const float hitT = std::clamp(ssrRayTAtDepth(ray, closest, t), t, tEnd);
        result.hit = true;
        result.t = hitT;
        result.uv = ray.s0 + (ray.s1 - ray.s0) * hitT;
        result.penetration = std::max(std::min(r0, r1) - closest, 0.0f);
        return result;
    }
    return result;
}

std::uint32_t ssrHiZIterations(std::uint32_t steps) noexcept { return 2 * clampSteps(steps); }

SsrTrace ssrTraceFor(const rhi::Capabilities &capabilities, const SsrSettings &settings) noexcept
{
    return settings.preferHiZ && capabilities.compute ? SsrTrace::kHiZ : SsrTrace::kLinear;
}

// ── SsrFeature ──────────────────────────────────────────────────────────────────────────────────────────────────────

core::Result<std::unique_ptr<SsrFeature>> SsrFeature::create(std::shared_ptr<PostContext> context)
{
    if (context == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "SsrFeature::create: null context");
    }
    std::unique_ptr<SsrFeature> feature(new SsrFeature(std::move(context)));
    if (auto linear = feature->traceProgram(SsrTrace::kLinear, false, false); !linear)
    {
        return std::unexpected(linear.error());
    }
    if (feature->context_->device().capabilities().compute)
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
    return feature;
}

AovSet SsrFeature::requiredAovs() const { return {Aov::kNormals, Aov::kMaterial, Aov::kLinearDepth, Aov::kAlbedo}; }

core::Result<std::shared_ptr<ShaderProgram>> SsrFeature::traceProgram(SsrTrace trace, bool environment, bool probes)
{
    std::shared_ptr<ShaderProgram> &slot = programs_[trace == SsrTrace::kHiZ ? 1 : 0][environment ? 1 : 0][probes ? 1 : 0];
    if (slot != nullptr)
    {
        return slot;
    }
    std::vector<Define> defines;
    if (trace == SsrTrace::kHiZ)
    {
        defines.push_back({"OROSMO_SSR_HIZ", "1"});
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
    auto program = context_->library().loadGraphics(context_->shaderDirectory() / "blit.vert",
                                                    context_->shaderDirectory() / "post" / "ssr.frag", defines);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    slot = *program;
    return slot;
}

std::optional<std::uint64_t> SsrFeature::declareSignature() const
{
    // L'IBL et les sondes lues (`hasFrameBinding`) sont dans les signatures de leurs plugins.
    const SsrSettings &s = settings_;
    const std::uint64_t mixed =
        mixPassSignature(0, {s.roughnessFadeStart, s.maxRoughness, s.edgeFade, s.intensity, s.maxDistance, s.thickness});
    return mixPassSignature(mixed, (std::uint64_t{s.steps} << 1) | (s.preferHiZ ? 1u : 0u));
}

core::Result<> SsrFeature::declare(RenderGraphBuilder &builder)
{
    RenderGraph &graph = builder.graph();
    const RgTexture scene = builder.resources().sceneColor;
    const RgTexture normals = builder.aov(Aov::kNormals);
    const RgTexture material = builder.aov(Aov::kMaterial);
    const RgTexture depth = builder.aov(Aov::kLinearDepth);
    const RgTexture albedo = builder.aov(Aov::kAlbedo);
    if (!normals.valid() || !material.valid() || !depth.valid() || !albedo.valid())
    {
        return makeError(ErrorCode::kInvalidArgument, "SsrFeature: the normals, material, linear-depth and albedo AOVs are not active");
    }
    const rhi::Extent2D size = builder.resources().renderSize;
    const SsrTrace trace = pyramidReduce_ != nullptr ? ssrTraceFor(builder.capabilities(), settings_) : SsrTrace::kLinear;
    const bool environment = builder.hasFrameBinding(kIblEnvironmentBinding) && builder.hasFrameBinding(kIblBrdfLutBinding) &&
                             builder.hasFrameBinding(kIblParamsBinding);
    const bool probes = builder.hasFrameBinding(kGiDataBinding) && builder.hasFrameBinding(kGiReflectionBinding);
    auto program = traceProgram(trace, environment, probes);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    lastTrace_ = trace;
    usedEnvironment_ = environment;
    usedProbes_ = probes;

    const std::uint32_t levels = pyramidLevels(size);
    RgTexture pyramid;
    RgTexture farthest;
    if (trace == SsrTrace::kHiZ)
    {
        // Le niveau 0 serait une copie de la profondeur de l'AOV : la marche la lit elle-même, la pyramide commence au niveau 1 (G1310).
        const RgTextureDesc pyramidDesc{.format = rhi::Format::kR32Float,
                                        .size = {std::max(size.width >> 1, 1u), std::max(size.height >> 1, 1u)},
                                        .mipLevels = std::max(levels - 1, 1u),
                                        .usage = rhi::TextureUsage::kStorage | rhi::TextureUsage::kSampled};
        pyramid = graph.createTexture(kPyramidTexture, pyramidDesc);
        farthest = graph.createTexture(kFarthestPyramidTexture, pyramidDesc);
        graph
            .addPass("post.ssr.hiz", PassType::kGeneric,
                     [this, depth, pyramid, farthest, size, levels](RenderPassContext &ctx) -> core::Result<>
                     {
                         auto fromDepth = context_->pipelines().compute(*pyramidFromDepth_);
                         if (!fromDepth)
                         {
                             return std::unexpected(fromDepth.error());
                         }
                         auto reduce = context_->pipelines().compute(*pyramidReduce_);
                         if (!reduce)
                         {
                             return std::unexpected(reduce.error());
                         }
                         const rhi::TextureHandle texture = ctx.texture(pyramid);
                         const rhi::TextureHandle textureFar = ctx.texture(farthest);
                         rhi::CommandEncoder &e = ctx.encoder();
                         for (std::uint32_t level = 1; level < levels; ++level)
                         {
                             rhi::BindGroupDesc desc;
                             desc.debugName = "post.ssr.hiz";
                             if (level == 1)
                             {
                                 desc.entries.push_back({.binding = 0,
                                                         .type = rhi::BindingType::kSampledTexture,
                                                         .texture = ctx.texture(depth),
                                                         .sampler = context_->nearestSampler()});
                             }
                             else
                             {
                                 desc.entries.push_back(
                                     {.binding = 0, .type = rhi::BindingType::kStorageImage, .texture = texture, .mipLevel = level - 2});
                                 desc.entries.push_back(
                                     {.binding = 2, .type = rhi::BindingType::kStorageImage, .texture = textureFar, .mipLevel = level - 2});
                             }
                             desc.entries.push_back(
                                 {.binding = 1, .type = rhi::BindingType::kStorageImage, .texture = texture, .mipLevel = level - 1});
                             desc.entries.push_back(
                                 {.binding = 3, .type = rhi::BindingType::kStorageImage, .texture = textureFar, .mipLevel = level - 1});
                             auto group = frameGroup(desc);
                             if (!group)
                             {
                                 return std::unexpected(group.error());
                             }
                             const std::uint32_t w = std::max(size.width >> level, 1u);
                             const std::uint32_t h = std::max(size.height >> level, 1u);
                             e.bindComputePipeline(level == 1 ? *fromDepth : *reduce);
                             e.setBindGroup(0, *group);
                             e.dispatch(groupsFor(w, kPyramidWorkgroup), groupsFor(h, kPyramidWorkgroup), 1);
                         }
                         return {};
                     })
            .read(depth)
            .write(pyramid)
            .write(farthest);
    }

    const SsrSettings s = settings_;
    const TracePush push{
        {s.roughnessFadeStart, s.maxRoughness, s.edgeFade, std::max(s.intensity, 0.0f)},
        {std::max(s.maxDistance, 0.0f), std::max(s.thickness, 0.0f), static_cast<float>(clampSteps(s.steps)), static_cast<float>(levels)}};
    const RgTexture out = graph.createTexture("post.ssr.out", {.format = rhi::Format::kRGBA16Float, .size = size});
    auto pass = graph.addPass(
        "post.ssr.trace", PassType::kRaster,
        [this, scene, normals, material, depth, albedo, pyramid, farthest, push,
         shader = *program](RenderPassContext &ctx) -> core::Result<>
        {
            if (ctx.frame() == nullptr || ctx.frame()->group.isNull())
            {
                return makeError(ErrorCode::kInvalidArgument, "post.ssr.trace: the frame has no group 0 (FrameData)");
            }
            auto pipeline = fullscreenPipeline(*shader, rhi::Format::kRGBA16Float);
            if (!pipeline)
            {
                return std::unexpected(pipeline.error());
            }
            rhi::BindGroupDesc desc;
            desc.debugName = "post.ssr.trace";
            const auto sampled = [&ctx, &desc](std::uint32_t binding, RgTexture texture, rhi::SamplerHandle sampler)
            {
                desc.entries.push_back(
                    {.binding = binding, .type = rhi::BindingType::kSampledTexture, .texture = ctx.texture(texture), .sampler = sampler});
            };
            sampled(0, scene, context_->linearSampler());
            sampled(1, normals, context_->nearestSampler());
            sampled(2, material, context_->nearestSampler());
            sampled(3, depth, context_->nearestSampler());
            sampled(4, albedo, context_->nearestSampler());
            if (pyramid.valid())
            {
                sampled(5, pyramid, context_->nearestSampler());
                sampled(6, farthest, context_->nearestSampler());
            }
            auto group = frameGroup(desc);
            if (!group)
            {
                return std::unexpected(group.error());
            }
            rhi::CommandEncoder &e = ctx.encoder();
            e.setPipeline(*pipeline);
            e.setBindGroup(0, ctx.frame()->group); // FrameData 2, IBL 5 à 7
            e.setBindGroup(1, *group);
            e.setPushConstants(asBytes(push));
            e.draw(3);
            return {};
        });
    pass.read(scene).read(normals).read(material).read(depth).read(albedo).writeColor(out, rhi::LoadOp::kDontCare);
    if (pyramid.valid())
    {
        pass.read(pyramid).read(farthest);
    }
    declareCopyToScene(builder, "post.ssr.copy", out);
    return {};
}

} // namespace orosmo::renderer
