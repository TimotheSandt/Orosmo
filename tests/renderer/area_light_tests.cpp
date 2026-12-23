// REN-42 (M10 L2) : lumières de surface rectangle et disque. Références CPU (area_light.hpp) contre les facteurs de forme
// analytiques et une intégration numérique, table LTC contre une intégration de la BRDF GGX, borne de culling, disposition GPU ;
// puis area_lights.glsl contre les références CPU, et un plan éclairé par un rectangle (Vulkan et OpenGL, forward et forward+)
// comparé au facteur de forme analytique.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"

#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/forward_plus.hpp>
#include <orosmo/renderer/glow_light.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }

constexpr double kPi = 3.14159265358979323846;

// Élément plan parallèle à un rectangle a × b, à la distance c, sa normale passant par un coin (facteur de forme classique).
double cornerFormFactor(double a, double b, double c)
{
    const double x = a / c;
    const double y = b / c;
    const double sx = std::sqrt(1.0 + x * x);
    const double sy = std::sqrt(1.0 + y * y);
    return (x / sx * std::atan(y / sx) + y / sy * std::atan(x / sy)) / (2.0 * kPi);
}

// Point sous le centre d'un rectangle w × h parallèle, à la distance c : quatre coins.
double centeredRectFormFactor(double w, double h, double c) { return 4.0 * cornerFormFactor(w / 2.0, h / 2.0, c); }

// Intégrale numérique (point milieu, n × n) de f(q) dA sur la surface d'un rectangle.
template <typename F> double integrateRect(const rd::Light &light, int n, F &&f)
{
    const glm::dvec3 t(light.axis);
    const glm::dvec3 b = glm::cross(t, glm::dvec3(light.direction));
    const double w = 2.0 * light.halfWidth;
    const double h = 2.0 * light.halfHeight;
    const double dA = (w / n) * (h / n);
    double sum = 0.0;
    for (int i = 0; i < n; ++i)
    {
        for (int j = 0; j < n; ++j)
        {
            const double u = (i + 0.5) / n - 0.5;
            const double v = (j + 0.5) / n - 0.5;
            sum += f(glm::dvec3(light.position) + t * (u * w) + b * (v * h)) * dA;
        }
    }
    return sum;
}

// Facteur de forme par intégration directe : cos(récepteur) cos(émetteur) / (π d²), face éclairée seulement (sauf double face).
double numericFormFactor(const rd::Light &light, const glm::dvec3 &p, const glm::dvec3 &n)
{
    const glm::dvec3 ln(light.direction);
    return integrateRect(light, 600,
                         [&](const glm::dvec3 &q)
                         {
                             const glm::dvec3 d = p - q;
                             const double r2 = glm::dot(d, d);
                             const double r = std::sqrt(r2);
                             const double cosLight = glm::dot(ln, d) / r;
                             const double cosReceiver = -glm::dot(n, d) / r;
                             if (cosReceiver <= 0.0 || (cosLight <= 0.0 && !light.twoSided))
                             {
                                 return 0.0;
                             }
                             return cosReceiver * std::abs(cosLight) / (kPi * r2);
                         });
}

double ggxLambda(double alpha, double cosTheta)
{
    const double c2 = cosTheta * cosTheta;
    return 0.5 * (-1.0 + std::sqrt(1.0 + alpha * alpha * (1.0 - c2) / c2));
}

// BRDF GGX × cos(l), Fresnel = 1, Smith corrélé (le modèle ajusté par tools/ltc_fit.py), repère n = z.
double ggxCos(const glm::dvec3 &v, const glm::dvec3 &l, double alpha)
{
    if (l.z <= 0.0 || v.z <= 0.0)
    {
        return 0.0;
    }
    const glm::dvec3 h = glm::normalize(v + l);
    const double a2 = alpha * alpha;
    const double d0 = h.z * h.z * (a2 - 1.0) + 1.0;
    const double d = a2 / (kPi * d0 * d0);
    const double g2 = 1.0 / (1.0 + ggxLambda(alpha, v.z) + ggxLambda(alpha, l.z));
    return d * g2 / (4.0 * v.z);
}

// Spéculaire GGX (Fresnel = 1) d'un rectangle, intégré sur sa surface : ∫ BRDF cos dω.
double numericSpecular(const rd::Light &light, const glm::dvec3 &p, const glm::dvec3 &n, const glm::dvec3 &toEye, double roughness)
{
    const glm::dvec3 t1 = glm::normalize(toEye - n * glm::dot(toEye, n));
    const glm::dvec3 t2 = glm::cross(n, t1);
    const auto local = [&](const glm::dvec3 &w) { return glm::dvec3(glm::dot(w, t1), glm::dot(w, t2), glm::dot(w, n)); };
    const glm::dvec3 v = local(glm::normalize(toEye));
    const double alpha = roughness * roughness;
    const glm::dvec3 ln(light.direction);
    return integrateRect(light, 800,
                         [&](const glm::dvec3 &q)
                         {
                             const glm::dvec3 d = q - p;
                             const double r2 = glm::dot(d, d);
                             const glm::dvec3 l = d / std::sqrt(r2);
                             const double cosLight = -glm::dot(ln, l);
                             if (cosLight <= 0.0)
                             {
                                 return 0.0;
                             }
                             return ggxCos(v, local(l), alpha) * cosLight / r2;
                         });
}

// Intégrale de la distribution LTC elle-même sur le rectangle (D(ω) = D₀(M⁻¹ω) |det M⁻¹| / |M⁻¹ω|³, D₀ = cos⁺ / π) :
// mesure l'intégration par polygone seule, indépendamment de la qualité de l'ajustement.
double numericLtcIntegral(const rd::Light &light, const glm::dvec3 &p, const glm::dvec3 &n, const glm::dvec3 &toEye, double roughness)
{
    const glm::dvec3 t1 = glm::normalize(toEye - n * glm::dot(toEye, n));
    const glm::dvec3 t2 = glm::cross(n, t1);
    const rd::LtcCoefficients c = rd::ltcCoefficients(static_cast<float>(roughness), static_cast<float>(glm::dot(n, toEye)));
    const glm::dmat3 m = glm::dmat3(c.inverse) * glm::transpose(glm::dmat3(t1, t2, n));
    const double det = std::abs(glm::determinant(glm::dmat3(c.inverse)));
    const glm::dvec3 ln(light.direction);
    return integrateRect(light, 800,
                         [&](const glm::dvec3 &q)
                         {
                             const glm::dvec3 d = q - p;
                             const double r2 = glm::dot(d, d);
                             const glm::dvec3 l = d / std::sqrt(r2);
                             const double cosLight = -glm::dot(ln, l);
                             if (cosLight <= 0.0)
                             {
                                 return 0.0;
                             }
                             const glm::dvec3 w = m * l;
                             const double len = glm::length(w);
                             const double cosO = w.z / len;
                             if (cosO <= 0.0)
                             {
                                 return 0.0;
                             }
                             return cosO / kPi * det / (len * len * len) * cosLight / r2;
                         });
}

// Norme de la table (∫ BRDF cos sur l'hémisphère, Fresnel = 1) par intégration numérique en (θ, φ).
double numericNorm(double roughness, double cosTheta)
{
    const double alpha = roughness * roughness;
    const glm::dvec3 v(std::sqrt(1.0 - cosTheta * cosTheta), 0.0, cosTheta);
    constexpr int kN = 1000;
    double sum = 0.0;
    for (int i = 0; i < kN; ++i)
    {
        const double theta = (i + 0.5) / kN * kPi / 2.0;
        for (int j = 0; j < kN; ++j)
        {
            const double phi = (j + 0.5) / kN * 2.0 * kPi;
            const glm::dvec3 l(std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta));
            sum += ggxCos(v, l, alpha) * std::sin(theta);
        }
    }
    return sum * (kPi / 2.0 / kN) * (2.0 * kPi / kN);
}

// Plafonnier 2 × 1 m à 1,5 m au-dessus de l'origine, tourné vers le bas.
rd::Light ceilingPanel()
{
    return rd::rectLight(
        {.position = {0.0f, 1.5f, 0.0f}, .direction = {0, -1, 0}, .width = 2.0f, .height = 1.0f, .intensity = 1.0f, .range = 100.0f});
}

// ltcIntegrate (area_lights.glsl) sur le GPU. Trois vec4 par surface : centre (w : 1 rectangle, 0 disque), T (w : deux faces), B, dans le
// repère où l'horizon est z = 0.
std::vector<float> gpuIntegrals(Gpu &gpu, std::span<const glm::vec4> frames)
{
    const char *cs = R"(#version 450
#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
layout(local_size_x = 1) in;
layout(set = 0, binding = 0, std430) buffer Out { float o[]; };
layout(set = 0, binding = 2, std430) readonly buffer In { vec4 f[]; };
void main()
{
    for (int k = 0; k < f.length() / 3; ++k)
    {
    AreaLightFrame frame = AreaLightFrame(f[3 * k].xyz, f[3 * k + 1].xyz, f[3 * k + 2].xyz);
    o[k] = ltcIntegrate(frame, f[3 * k].w > 0.5, f[3 * k + 1].w > 0.5);
    }
}
)";
    const std::size_t count = frames.size() / 3;
    CompileOptions options;
    options.name = "area-lights-far";
    options.includeResolver = fileIncludeResolver({shaderDir()});
    auto shader = createShaderFromGlsl(*gpu.device, ShaderStage::kCompute, cs, options);
    INFO((shader ? std::string() : shader.error().message));
    REQUIRE(shader.has_value());
    auto pipe = gpu->createComputePipeline({.compute = *shader});
    REQUIRE(pipe.has_value());
    const BufferHandle in = gpu.buffer(BufferUsage::kStorage, std::as_bytes(frames), frames.size_bytes());
    const BufferHandle out = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, count * 4);
    auto lights = rd::LightManager::create(*gpu.device, 1); // le bloc des lumières reste déclaré par area_lights.glsl
    REQUIRE(lights.has_value());
    REQUIRE(lights->upload().has_value());
    BindGroupDesc g;
    g.entries = {{.binding = 0, .type = BindingType::kStorageBuffer, .buffer = out},
                 {.binding = 1, .type = BindingType::kStorageBuffer, .buffer = lights->buffer().handle()},
                 {.binding = 2, .type = BindingType::kStorageBuffer, .buffer = in}};
    auto group = gpu->createBindGroup(g);
    REQUIRE(group.has_value());
    gpu.run(
        [&](CommandEncoder &e)
        {
            e.bindComputePipeline(*pipe);
            e.setBindGroup(0, *group);
            e.dispatch(1, 1, 1);
        });
    auto data = gpu->readBuffer(out, 0, count * 4);
    REQUIRE(data.has_value());
    std::vector<float> values(count);
    std::memcpy(values.data(), data->data(), count * 4);
    return values;
}

// La même surface intégrée sur le CPU : arêtes du polygone, exactes.
float cpuIntegral(std::span<const glm::vec4, 3> frame)
{
    const glm::vec3 c(frame[0]);
    const glm::vec3 t(frame[1]);
    const glm::vec3 b(frame[2]);
    std::vector<glm::vec3> polygon;
    if (frame[0].w > 0.5f)
        polygon = {c - t - b, c + t - b, c + t + b, c - t + b};
    else
        for (int i = 0; i < 16; ++i)
        {
            const float angle = 6.28318531f * static_cast<float>(i) / 16.0f;
            polygon.push_back(c + std::cos(angle) * t + std::sin(angle) * b);
        }
    return rd::ltcIntegrate(polygon, frame[1].w > 0.5f);
}

// Intégrale normalisée du cosinus sur la lumière, en double et sans borne sur l'angle des arêtes (rd::ltcIntegrate borne leur cosinus :
// faux tout près d'un bord). `lobe` : matrice LTC inverse, repère local x vers la vue, z normale.
double exactIntegral(const rd::Light &light, const glm::dvec3 &p, const glm::dvec3 &n, const glm::dvec3 &toEye, const glm::dmat3 &lobe)
{
    const glm::dvec3 t1 = glm::normalize(toEye - n * glm::dot(toEye, n));
    const glm::dmat3 toCosine = lobe * glm::transpose(glm::dmat3(t1, glm::cross(n, t1), n));
    std::vector<glm::dvec3> kept;
    const std::vector<glm::vec3> polygon = rd::areaLightPolygon(light);
    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        const glm::dvec3 a = toCosine * (glm::dvec3(polygon[i]) - p);
        const glm::dvec3 b = toCosine * (glm::dvec3(polygon[(i + 1) % polygon.size()]) - p);
        if (a.z >= 0.0)
        {
            kept.push_back(glm::normalize(a));
        }
        if ((a.z >= 0.0) != (b.z >= 0.0))
        {
            kept.push_back(glm::normalize(a + (b - a) * (a.z / (a.z - b.z))));
        }
    }
    double sum = 0.0;
    for (std::size_t i = 0; i < kept.size(); ++i)
    {
        const glm::dvec3 &a = kept[i];
        const glm::dvec3 &b = kept[(i + 1) % kept.size()];
        const glm::dvec3 c = glm::cross(a, b);
        const double sine = glm::length(c);
        sum += sine > 1e-12 ? c.z * std::atan2(sine, glm::dot(a, b)) / sine : 0.0;
    }
    return light.twoSided ? std::abs(sum) / (2.0 * kPi) : std::max(sum, 0.0) / (2.0 * kPi);
}

// Lumières d'un pavé qui luit (REN-43) : six rectangles à une face.
std::vector<rd::Light> glowingBox(const glm::mat4 &transform, const glm::vec3 &half, const glm::vec3 &emission)
{
    std::vector<rd::Light> lights;
    rd::appendGlowLights({.shape = rd::GlowShape::kBox, .transform = transform, .bounds = {-half, half}, .emission = emission}, true,
                         lights);
    return lights;
}

glm::mat4 placedBox()
{
    return glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(0.4f, 1.2f, -0.3f)), 0.7f, glm::normalize(glm::vec3(0.2f, 1.0f, 0.3f)));
}

} // namespace

TEST_SUITE("renderer/area-light")
{
    TEST_CASE("G1361 the six faces of a glowing box are packed as one box light; the lights that shine are chained, area lights last")
    {
        const glm::vec3 half(0.5f, 0.2f, 0.3f);
        const std::vector<rd::Light> box = glowingBox(placedBox(), half, {1.6f, 0.8f, 0.2f});
        REQUIRE(box.size() == 6u);
        rd::GpuLight g{};
        REQUIRE(rd::boxLightFromFaces(box, g));
        CHECK(g.type == rd::kGpuBoxLight);
        CHECK(glm::length(glm::vec3(g.position[0], g.position[1], g.position[2]) - glm::vec3(0.4f, 1.2f, -0.3f)) < 1e-5f);
        CHECK(g.halfDepth == doctest::Approx(half.x));
        CHECK(g.halfWidth == doctest::Approx(half.y));
        CHECK(g.halfHeight == doctest::Approx(half.z));
        CHECK(g.strength == doctest::Approx(1.6f));
        float range = 0.0f;
        for (const rd::Light &face : box)
        {
            range = std::max(range, rd::areaLightRange(face));
        }
        CHECK(g.range == doctest::Approx(range));
        CHECK(g.reach == doctest::Approx(g.range + glm::length(half))); // G1421

        // Le rang des lumières ne change pas ; les cinq autres faces sont vides ; la chaîne saute ce qui n'éclaire pas.
        std::vector<rd::Light> lights = {ceilingPanel(), rd::pointLight({0, 1, 0}, glm::vec3(1.0f), 1.0f, 1.0f, 0.0f)};
        lights.insert(lights.end(), box.begin(), box.end());
        lights.push_back(rd::pointLight({0, 1, 0}, glm::vec3(1.0f), 0.0f, 1.0f, 0.0f)); // portée nulle
        lights.push_back(rd::directionalLight(glm::vec3(0, 1, 0), glm::vec3(1.0f), 0.5f));
        lights.push_back(rd::diskLight({.position = {0, 2, 0}}));
        rd::GpuLightHeader header{};
        std::vector<rd::GpuLight> packed;
        const auto chain = [&]
        {
            std::vector<int> out;
            for (std::int32_t i = header.first; i != header.size; i = packed[static_cast<std::size_t>(i)].next)
            {
                REQUIRE(out.size() < packed.size());
                out.push_back(i);
            }
            return out;
        };
        rd::packLights(lights, rd::BakedLightingState::kNone, true, header, packed);
        REQUIRE(packed.size() == lights.size());
        CHECK(header.size == static_cast<std::int32_t>(lights.size()));
        CHECK(packed[2].type == rd::kGpuBoxLight);
        for (std::size_t i = 3; i < 8; ++i)
        {
            CHECK(packed[i].type == 0);
        }
        CHECK(chain() == std::vector<int>{9, 1, 0, 2, 10}); // la directionnelle, la ponctuelle sans ombre (G1470), les surfaces
        CHECK(header.firstLocal == 1);
        CHECK(header.firstArea == 0);
        // G1421 : distance au centre au-delà de laquelle une lumière est écartée : portée, plus sa demi-diagonale ; partout pour un soleil.
        CHECK(packed[0].reach == doctest::Approx(rd::lightRange(lights[0]) + rd::areaLightBoundingRadius(lights[0])));
        CHECK(packed[1].reach == doctest::Approx(rd::lightRange(lights[1])));
        CHECK(packed[9].reach == rd::kGpuEndlessReach);

        // Lumières cuites (Baked, données chargées) : vides et hors de la chaîne.
        lights[1].mobility = rd::LightMobility::kStatic;
        lights[1].shadowMode = rd::ShadowMode::kBaked;
        rd::packLights(lights, rd::BakedLightingState::kLoaded, true, header, packed);
        CHECK(packed[1].type == 0);
        CHECK(chain() == std::vector<int>{9, 0, 2, 10});
        rd::packLights({}, rd::BakedLightingState::kNone, true, header, packed);
        CHECK(chain().empty());
        CHECK(header.firstArea == 0);

        // Pas un pavé entier, ou des faces qui ne se valent pas : six rectangles, comme avant.
        const auto merges = [&g](std::vector<rd::Light> faces) { return rd::boxLightFromFaces(faces, g); };
        CHECK(merges(box));
        CHECK_FALSE(merges({box.begin(), box.begin() + 5}));
        const auto changed = [&box](auto &&change)
        {
            std::vector<rd::Light> faces = box;
            change(faces);
            return faces;
        };
        CHECK_FALSE(merges(changed([](auto &f) { f[3].shadowMode = rd::ShadowMode::kDynamic; })));
        CHECK_FALSE(merges(changed([](auto &f) { f[4].strength *= 1.1f; })));
        CHECK_FALSE(merges(changed([](auto &f) { f[5].color.y += 0.01f; })));
        CHECK_FALSE(merges(changed([](auto &f) { f[0].twoSided = true; })));
        CHECK_FALSE(merges(changed([](auto &f) { f[2].position.x += 0.05f; })));
        CHECK_FALSE(merges(changed([](auto &f) { f[1].halfWidth *= 1.2f; })));
        CHECK_FALSE(merges(changed([](auto &f) { f[1].a *= 4.0f; }))); // portées différentes de part et d'autre (revue de #194)
        CHECK_FALSE(merges(changed([](auto &f) { std::swap(f[1], f[2]); })));
        glm::mat4 sheared(1.0f);
        sheared[1][0] = 0.4f; // parallélépipède penché : ses faces ne sont pas des rectangles
        CHECK_FALSE(merges(glowingBox(sheared, half, glm::vec3(1.0f))));
    }

    TEST_CASE("G1422 LightManager: the area lights without a shadow are counted as the GPU walks them; hadAreaLight never goes back")
    {
        rd::LightManager lights;
        CHECK_FALSE(lights.hadAreaLight());
        lights.addLight(rd::pointLight({0, 1, 0}, glm::vec3(1.0f), 1.0f, 1.0f, 0.0f));
        CHECK(lights.unshadowedAreaLightCount() == 0u);
        CHECK_FALSE(lights.hadAreaLight());
        lights.addLights(glowingBox(placedBox(), {0.5f, 0.2f, 0.3f}, {1.6f, 0.8f, 0.2f}));
        CHECK(lights.unshadowedAreaLightCount() == 1u); // six rectangles, une lumière pour le GPU
        CHECK(lights.hadAreaLight());
        lights.addLight(ceilingPanel());
        rd::Light shadowed = ceilingPanel();
        shadowed.shadowMode = rd::ShadowMode::kDynamic;
        lights.addLight(shadowed);
        CHECK(lights.unshadowedAreaLightCount() == 2u);
        lights.setRealtimeShadows(false); // aucun plugin d'ombres : la lampe ombrée compte aussi
        CHECK(lights.unshadowedAreaLightCount() == 3u);
        lights.setRealtimeShadows(true);
        rd::Light off = ceilingPanel();
        off.strength = 0.0f;
        REQUIRE(lights.setLight(7, off).has_value());
        CHECK(lights.unshadowedAreaLightCount() == 1u);
        while (!lights.lights().empty())
        {
            lights.removeLight(0);
        }
        CHECK(lights.unshadowedAreaLightCount() == 0u);
        CHECK(lights.hadAreaLight());

        // Une lumière du gestionnaire lui-même, ajoutée pendant que son tableau grandit (ASan).
        rd::LightManager copies;
        copies.addLight(rd::pointLight({0, 1, 0}, glm::vec3(1.0f), 1.0f, 1.0f, 0.0f));
        for (int i = 0; i < 20; ++i)
        {
            copies.addLight(copies.lights().front());
        }
        CHECK(copies.lights().size() == 21u);
        CHECK_FALSE(copies.hadAreaLight());
    }

    TEST_CASE("G1400 packLights: the area lights with a real-time shadow come before those without one, at the end of the chain")
    {
        const auto disk = [](rd::ShadowMode mode)
        {
            rd::Light l = rd::diskLight({.position = {0, 2, 0}});
            l.shadowMode = mode;
            return l;
        };
        std::vector<rd::Light> lights = {disk(rd::ShadowMode::kNone), disk(rd::ShadowMode::kDynamic),
                                         rd::directionalLight(glm::vec3(0, 1, 0), glm::vec3(1.0f), 0.5f), disk(rd::ShadowMode::kNone),
                                         disk(rd::ShadowMode::kDynamic)};
        rd::GpuLightHeader header{};
        std::vector<rd::GpuLight> packed;
        const auto chain = [&]
        {
            std::vector<int> out;
            for (std::int32_t i = header.first; i != header.size; i = packed[static_cast<std::size_t>(i)].next)
            {
                REQUIRE(out.size() < packed.size());
                out.push_back(i);
            }
            return out;
        };
        rd::packLights(lights, rd::BakedLightingState::kNone, true, header, packed);
        CHECK(chain() == std::vector<int>{2, 1, 4, 0, 3});
        CHECK(header.firstArea == 1);
        CHECK(header.firstUnshadowedArea == 0);

        // Aucun plugin d'ombres : aucune n'en a, dans l'ordre des rangs.
        rd::packLights(lights, rd::BakedLightingState::kNone, false, header, packed);
        CHECK(chain() == std::vector<int>{2, 0, 1, 3, 4});
        CHECK(header.firstArea == 0);
        CHECK(header.firstUnshadowedArea == 0);

        // Toutes ombrées : la dernière partie est vide ; une cuite chargée n'éclaire plus, ni ici ni là.
        lights[0] = lights[3] = lights[1];
        lights[4].mobility = rd::LightMobility::kStatic;
        lights[4].shadowMode = rd::ShadowMode::kBaked;
        rd::packLights(lights, rd::BakedLightingState::kLoaded, true, header, packed);
        CHECK(chain() == std::vector<int>{2, 0, 1, 3});
        CHECK(header.firstArea == 0);
        CHECK(header.firstUnshadowedArea == header.size);
    }

    TEST_CASE("G1470 packLights: the point and spot lights without a real-time shadow follow each other, just before the area lights; "
              "LightManager counts them")
    {
        const auto local = [](bool spot, rd::ShadowMode mode)
        {
            rd::Light l = spot ? rd::spotLight(rd::SpotLightDesc{.position = {0, 2, 0}}) : rd::pointLight(rd::PointLightDesc{});
            l.shadowMode = mode;
            return l;
        };
        std::vector<rd::Light> lights = {local(false, rd::ShadowMode::kNone),
                                         rd::rectLight({.position = {0, 2, 0}}),
                                         local(true, rd::ShadowMode::kDynamic),
                                         local(true, rd::ShadowMode::kNone),
                                         rd::directionalLight(glm::vec3(0, 1, 0), glm::vec3(1.0f), 0.5f),
                                         local(false, rd::ShadowMode::kDynamic)};
        rd::GpuLightHeader header{};
        std::vector<rd::GpuLight> packed;
        const auto chain = [&]
        {
            std::vector<int> out;
            for (std::int32_t i = header.first; i != header.size; i = packed[static_cast<std::size_t>(i)].next)
            {
                REQUIRE(out.size() < packed.size());
                out.push_back(i);
            }
            return out;
        };
        rd::packLights(lights, rd::BakedLightingState::kNone, true, header, packed);
        CHECK(chain() == std::vector<int>{2, 4, 5, 0, 3, 1});
        CHECK(header.firstLocal == 0);
        CHECK(header.firstArea == 1);
        // Aucun plugin d'ombres : toutes sont sans ombre.
        rd::packLights(lights, rd::BakedLightingState::kNone, false, header, packed);
        CHECK(chain() == std::vector<int>{4, 0, 2, 3, 5, 1});
        CHECK(header.firstLocal == 0);
        // Aucune sans ombre : la partie est vide, son rang est celui de la suivante.
        lights[0] = lights[3] = lights[2];
        rd::packLights(lights, rd::BakedLightingState::kNone, true, header, packed);
        CHECK(chain() == std::vector<int>{0, 2, 3, 4, 5, 1});
        CHECK(header.firstLocal == header.firstArea);
        rd::packLights({}, rd::BakedLightingState::kNone, true, header, packed);
        CHECK(header.firstLocal == 0);

        // G1473 : les mêmes par groupes de quatre, à la suite des lumières : position, carré de la portée, rang ; places vides à zéro.
        lights.clear();
        for (int i = 0; i < 6; ++i)
        {
            lights.push_back(local(i % 2 == 1, i == 2 ? rd::ShadowMode::kDynamic : rd::ShadowMode::kNone));
            lights.back().position = {static_cast<float>(i), 1.0f, 2.0f};
        }
        rd::packLights(lights, rd::BakedLightingState::kNone, true, header, packed);
        rd::appendLightGroups(header, packed);
        REQUIRE(header.localGroups == 2);
        REQUIRE(packed.size() == lights.size() + 2);
        const auto group = std::bit_cast<rd::GpuLightGroup>(packed[6]);
        const std::array ranks{0, 1, 3, 4};
        const std::array bounds{group.bounds0, group.bounds1, group.bounds2, group.bounds3};
        for (std::size_t k = 0; k < 4; ++k)
        {
            const auto rank = static_cast<std::size_t>(ranks[k]);
            CHECK(group.ranks[k] == static_cast<float>(ranks[k]));
            CHECK(bounds[k][0] == lights[rank].position.x);
            CHECK(bounds[k][2] == 2.0f);
            CHECK(bounds[k][3] == doctest::Approx(packed[rank].reach * packed[rank].reach));
        }
        const auto last = std::bit_cast<rd::GpuLightGroup>(packed[7]);
        CHECK(last.ranks[0] == 5.0f);
        CHECK(last.bounds0[3] > 0.0f);
        CHECK(last.bounds1[3] == 0.0f);
        CHECK(last.bounds3[3] == 0.0f);
        rd::packLights({}, rd::BakedLightingState::kNone, true, header, packed);
        rd::appendLightGroups(header, packed);
        CHECK(header.localGroups == 0);
        CHECK(packed.empty());

        rd::LightManager counted;
        counted.addLight(local(false, rd::ShadowMode::kNone));
        counted.addLight(local(true, rd::ShadowMode::kNone));
        counted.addLight(local(true, rd::ShadowMode::kDynamic));
        counted.addLight(rd::directionalLight(glm::vec3(0, 1, 0), glm::vec3(1.0f), 0.5f));
        counted.addLight(rd::rectLight({.position = {0, 2, 0}}));
        CHECK(counted.unshadowedLocalLightCount() == 2u);
        CHECK(counted.unshadowedAreaLightCount() == 1u);
        counted.setRealtimeShadows(false);
        CHECK(counted.unshadowedLocalLightCount() == 3u);
        rd::Light off = local(false, rd::ShadowMode::kNone);
        off.strength = 0.0f; // portée nulle : elle n'éclaire rien
        REQUIRE(counted.setLight(0, off).has_value());
        CHECK(counted.unshadowedLocalLightCount() == 2u);
    }

    TEST_CASE("REN-42 rectLight / diskLight descriptors: readable units, orthonormal frame, range as for a point light")
    {
        const rd::Light rect = rd::rectLight({.position = {1, 2, 3},
                                              .direction = {0, -2, 0},
                                              .widthAxis = {1, 1, 0},
                                              .width = 4.0f,
                                              .height = 2.0f,
                                              .color = {1, 0.5f, 0.25f},
                                              .intensity = 3.0f,
                                              .range = 12.0f,
                                              .twoSided = true});
        CHECK((rect.type == rd::LightType::kRect));
        CHECK(rd::isAreaLight(rect.type));
        CHECK_FALSE(rd::isAreaLight(rd::LightType::kSpot));
        CHECK(rect.position == glm::vec3(1, 2, 3));
        CHECK(rect.direction == glm::vec3(0, -1, 0)); // normalisée
        CHECK(rd::lightDirection(rect) == glm::vec3(0, -1, 0));
        CHECK(rect.axis.x == doctest::Approx(1.0f)); // projetée perpendiculairement à la normale
        CHECK(std::abs(rect.axis.y) < 1e-6f);
        CHECK(rect.halfWidth == 2.0f);
        CHECK(rect.halfHeight == 1.0f);
        CHECK(rect.strength == 3.0f);
        CHECK(rect.twoSided);
        CHECK(rd::areaLightRange(rect) == doctest::Approx(12.0f).epsilon(1e-5));
        CHECK(rd::areaLightBoundingRadius(rect) == doctest::Approx(std::sqrt(5.0f)));

        // Largeur parallèle à la normale : un axe perpendiculaire est choisi.
        const rd::Light up = rd::rectLight({.direction = {0, 1, 0}, .widthAxis = {0, 3, 0}});
        CHECK(std::abs(glm::dot(up.axis, up.direction)) < 1e-6f);
        CHECK(glm::length(up.axis) == doctest::Approx(1.0f));
        // Tailles refusées : 0 (n'éclaire rien) ; direction nulle : vers le bas.
        const rd::Light bad = rd::rectLight({.direction = {0, 0, 0}, .width = -1.0f, .height = std::nanf("")});
        CHECK(bad.halfWidth == 0.0f);
        CHECK(bad.halfHeight == 0.0f);
        CHECK(bad.direction == glm::vec3(0, -1, 0));
        CHECK(rd::areaLightFormFactor(bad, {0, -1, 0}, {0, 1, 0}) == 0.0f);

        const rd::Light disk = rd::diskLight({.position = {0, 3, 0}, .direction = {0, -1, 0}, .radius = 0.75f});
        CHECK((disk.type == rd::LightType::kDisk));
        CHECK(disk.halfWidth == 0.75f);
        CHECK(disk.halfHeight == 0.75f);
        CHECK(rd::areaLightPolygon(disk).size() == static_cast<std::size_t>(rd::kDiskLightSides));
        CHECK(rd::areaLightPolygon(rect).size() == 4u);
        CHECK(rd::areaLightPolygon(rd::pointLight(rd::PointLightDesc{})).empty());

        // Égalité : la forme et le côté comptent.
        CHECK(rect == rd::rectLight({.position = {1, 2, 3},
                                     .direction = {0, -2, 0},
                                     .widthAxis = {1, 1, 0},
                                     .width = 4.0f,
                                     .height = 2.0f,
                                     .color = {1, 0.5f, 0.25f},
                                     .intensity = 3.0f,
                                     .range = 12.0f,
                                     .twoSided = true}));
        rd::Light other = rect;
        other.halfHeight = 0.5f;
        CHECK_FALSE(rect == other);
        other = rect;
        other.twoSided = false;
        CHECK_FALSE(rect == other);
    }

    TEST_CASE("REN-42 std430 layout: GpuLight is 112 bytes, the LTC table sits between the header and the lights")
    {
        CHECK(sizeof(rd::GpuLight) == 112);
        CHECK(offsetof(rd::GpuLight, axis) == 80);
        CHECK(offsetof(rd::GpuLight, halfWidth) == 92);
        CHECK(offsetof(rd::GpuLight, halfHeight) == 96);
        CHECK(offsetof(rd::GpuLight, twoSided) == 100);
        CHECK(rd::kLightTableOffset == 48);
        CHECK(rd::kLtcTableFloats == 32u * 32u * 8u);
        CHECK(rd::kLightArrayOffset == 48 + 32 * 32 * 8 * 4);
    }

    TEST_CASE("REN-42 form factor of a rectangle and a disk = the analytic values; nothing behind a one-sided light")
    {
        const rd::Light panel = ceilingPanel();
        // Sous le centre, récepteur parallèle : 4 × facteur de forme d'un coin.
        const double analytic = centeredRectFormFactor(2.0, 1.0, 1.5);
        CHECK(rd::areaLightFormFactor(panel, {0, 0, 0}, {0, 1, 0}) == doctest::Approx(analytic).epsilon(1e-4).scale(0));
        // Hors du centre : somme et différences de coins (point sous x = 0,5 : rectangles 1,5 et 0,5 de large).
        const double offCenter = 2.0 * (cornerFormFactor(1.5, 0.5, 1.5) + cornerFormFactor(0.5, 0.5, 1.5));
        CHECK(rd::areaLightFormFactor(panel, {0.5f, 0, 0}, {0, 1, 0}) == doctest::Approx(offCenter).epsilon(1e-4).scale(0));
        // Très grand et très proche : tout le ciel, 1.
        const rd::Light huge = rd::rectLight({.position = {0, 0.01f, 0}, .direction = {0, -1, 0}, .width = 1000.0f, .height = 1000.0f});
        CHECK(rd::areaLightFormFactor(huge, {0, 0, 0}, {0, 1, 0}) == doctest::Approx(1.0).epsilon(1e-3));

        // Récepteur incliné, lumière à moitié sous son horizon (coupe de Sutherland-Hodgman) : intégration numérique.
        const glm::vec3 tilted = glm::normalize(glm::vec3(1.0f, 0.4f, 0.2f));
        for (const glm::vec3 p : {glm::vec3(0, 0, 0), glm::vec3(0.8f, 0.6f, -0.3f), glm::vec3(-1.5f, 0.2f, 0.4f)})
        {
            INFO("point ", p.x, ", ", p.y, ", ", p.z);
            const double expected = numericFormFactor(panel, glm::dvec3(p), glm::dvec3(tilted));
            CHECK(expected > 0.0);
            CHECK(rd::areaLightFormFactor(panel, p, tilted) == doctest::Approx(expected).epsilon(2e-3).scale(0));
        }

        // Derrière une lumière à une face : rien ; double face : la même valeur que devant (symétrie).
        CHECK(rd::areaLightFormFactor(panel, {0, 3, 0}, {0, -1, 0}) == 0.0f);
        rd::Light both = panel;
        both.twoSided = true;
        CHECK(rd::areaLightFormFactor(both, {0, 3, 0}, {0, -1, 0}) == doctest::Approx(analytic).epsilon(1e-4).scale(0));
        // Un récepteur tourné vers le bas ne voit pas le plafonnier.
        CHECK(rd::areaLightFormFactor(panel, {0, 0, 0}, {0, -1, 0}) == 0.0f);

        // Disque coaxial : r² / (r² + h²), à la précision du polygone de même aire (16 côtés).
        const rd::Light disk = rd::diskLight({.position = {0, 2, 0}, .direction = {0, -1, 0}, .radius = 1.0f});
        CHECK(rd::areaLightFormFactor(disk, {0, 0, 0}, {0, 1, 0}) == doctest::Approx(1.0 / (1.0 + 4.0)).epsilon(5e-3).scale(0));
        const rd::Light wideDisk = rd::diskLight({.position = {0, 0.5f, 0}, .direction = {0, -1, 0}, .radius = 2.0f});
        CHECK(rd::areaLightFormFactor(wideDisk, {0, 0, 0}, {0, 1, 0}) == doctest::Approx(4.0 / (4.0 + 0.25)).epsilon(5e-3).scale(0));
    }

    TEST_CASE("REN-42 culling bound: sphere of range + half diagonal, and the half-space in front of a one-sided light")
    {
        const rd::Light panel =
            rd::rectLight({.position = {0, 2, 0}, .direction = {0, -1, 0}, .width = 2.0f, .height = 2.0f, .range = 5.0f});
        const float reach = 5.0f + std::sqrt(2.0f);
        CHECK(rd::areaLightTouchesBox(panel, {-1, -1, -1}, {1, 1, 1}));                     // dessous, à portée
        CHECK_FALSE(rd::areaLightTouchesBox(panel, {-1, 3, -1}, {1, 4, 1}));                // entièrement derrière
        CHECK(rd::areaLightTouchesBox(panel, {-1, 1.5f, -1}, {1, 2.5f, 1}));                // à cheval sur le plan
        CHECK(rd::areaLightTouchesBox(panel, {reach - 0.01f, 1, 0}, {reach + 1, 1.9f, 1})); // juste à portée, devant
        CHECK_FALSE(rd::areaLightTouchesBox(panel, {reach + 0.01f, 1, 0}, {reach + 1, 1.9f, 1}));
        rd::Light both = panel;
        both.twoSided = true;
        CHECK(rd::areaLightTouchesBox(both, {-1, 3, -1}, {1, 4, 1}));
        // Sous le seuil de 1/256 : portée nulle, aucun cluster.
        const rd::Light dim = rd::rectLight({.color = {0.001f, 0.001f, 0.001f}, .intensity = 0.5f});
        CHECK(rd::areaLightRange(dim) == 0.0f);
        CHECK_FALSE(rd::areaLightTouchesBox(dim, {-1, -1, -1}, {1, 1, 1}));

        // Fenêtre : 1 au contact de la sphère englobante, 0 à la portée au-delà, décroissante entre les deux.
        CHECK(rd::areaLightWindow(panel, {0, 2, 0}) == 1.0f);
        CHECK(rd::areaLightWindow(panel, {0, 2 - reach, 0}) == 0.0f);
        CHECK(rd::areaLightWindow(panel, {0, -1, 0}) < rd::areaLightWindow(panel, {0, 0, 0}));
        CHECK(rd::areaLightWindow(ceilingPanel(), {0, 0, 0}) == doctest::Approx(1.0f).epsilon(1e-6));
    }

    TEST_CASE("REN-42 LTC table: the norm is the GGX albedo, the specular integral follows the GGX lobe over a rectangle")
    {
        // Aux nœuds de la table (sans interpolation) : rugosité a / 31, cos θ = 1 - (t / 31)².
        struct Node
        {
            int a;
            int t;
        };
        for (const Node node : {Node{16, 0}, Node{31, 0}, Node{20, 12}, Node{31, 20}})
        {
            const double roughness = node.a / 31.0;
            const double x = node.t / 31.0;
            const double cosTheta = 1.0 - x * x;
            INFO("roughness ", roughness, ", cos ", cosTheta);
            const rd::LtcCoefficients c = rd::ltcCoefficients(static_cast<float>(roughness), static_cast<float>(cosTheta));
            CHECK(c.norm == doctest::Approx(numericNorm(roughness, cosTheta)).epsilon(0.02).scale(0));
            CHECK(c.fresnel >= 0.0f);
            CHECK(c.fresnel < c.norm);
        }
        // Lisse, vue normale : un miroir parfait (norme 1) et un lobe étroit (l'inverse écrase z).
        const rd::LtcCoefficients mirror = rd::ltcCoefficients(0.0f, 1.0f);
        CHECK(mirror.norm == doctest::Approx(1.0f).epsilon(1e-3));
        CHECK(mirror.inverse[2][2] < 1e-3f);
        CHECK(mirror.inverse[0][0] == doctest::Approx(1.0f));

        // Spéculaire d'un rectangle : norme × intégrale LTC contre l'intégration directe de la BRDF.
        const rd::Light panel = ceilingPanel();
        struct Config
        {
            glm::vec3 point;
            glm::vec3 eye;
            float roughness;
            double tolerance; // relative
        };
        // Les trois premières : le reflet du plafonnier tombe dans le lobe (cas visibles à l'écran), écart mesuré 1 à 10 %.
        // La dernière : rétrodiffusion rasante (le reflet est derrière le point, 2 % du pic) ; la queue du lobe GGX y est mal
        // ajustée par une LTC isotrope en z (G912), mesuré 0,0080 contre 0,0189 : seul l'ordre de grandeur est garanti.
        for (const Config config : {Config{{0.0f, 0, 0.0f}, {0, 3, 3}, 0.5f, 0.12}, Config{{0.0f, 0, 0.0f}, {1, 3, 4}, 0.8f, 0.12},
                                    Config{{-0.5f, 0, 0.5f}, {0, 4, 0.5f}, 0.3f, 0.12}, Config{{0.3f, 0, 0.8f}, {0, 2, -4}, 0.5f, 0.7}})
        {
            INFO("point ", config.point.x, ", ", config.point.z, ", roughness ", config.roughness);
            const glm::vec3 toEye = glm::normalize(config.eye - config.point);
            const rd::LtcCoefficients c = rd::ltcCoefficients(config.roughness, toEye.y);
            const double integral = rd::areaLightSpecularIntegral(panel, config.point, {0, 1, 0}, toEye, config.roughness);
            const double ltc = c.norm * integral;
            const double expected = numericSpecular(panel, glm::dvec3(config.point), {0, 1, 0}, glm::dvec3(toEye), config.roughness);
            MESSAGE("LTC ", ltc, " numeric ", expected);
            CHECK(expected > 0.005);
            CHECK(ltc == doctest::Approx(expected).epsilon(config.tolerance).scale(0));
            // L'intégration par polygone (coupe à l'horizon comprise) est exacte : elle rend l'intégrale de la LTC elle-même.
            const double exact = numericLtcIntegral(panel, glm::dvec3(config.point), {0, 1, 0}, glm::dvec3(toEye), config.roughness);
            CHECK(integral == doctest::Approx(exact).epsilon(2e-3).scale(0));
        }
    }

    TEST_CASE("REN-42 area_lights.glsl and the light block read on the GPU match the CPU references")
    {
        const char *cs = R"(#version 450
#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
layout(local_size_x = 1) in;
layout(set = 0, binding = 0, std430) buffer Out { float o[]; };
void main()
{
    vec3 points[3] = vec3[3](vec3(0.0, 0.0, 0.0), vec3(0.4, 0.2, -0.3), vec3(-1.2, 0.5, 0.7));
    vec3 normals[3] = vec3[3](vec3(0.0, 1.0, 0.0), normalize(vec3(0.3, 1.0, 0.1)), normalize(vec3(1.0, 0.4, 0.2)));
    const vec3 eye = vec3(0.5, 3.0, 4.0);
    for (int k = 0; k < 2; ++k)
    {
        LightStruct l = lights.lights[k];
        for (int j = 0; j < 3; ++j)
        {
            float formFactor;
            float specular;
            vec2 magnitude;
            areaLightIntegrals(l, l.position, points[j], normals[j], normalize(eye - points[j]), 0.45, formFactor, specular, magnitude);
            int base = (k * 3 + j) * 5;
            o[base] = formFactor;
            o[base + 1] = specular;
            o[base + 2] = magnitude.x;
            o[base + 3] = magnitude.y;
            o[base + 4] = areaLightWindow(l, l.position, points[j]);
        }
    }
    o[30] = float(lights.lights[0].type);
    o[31] = lights.lights[0].axis.x;
    o[32] = lights.lights[0].axis.z;
    o[33] = lights.lights[0].halfWidth;
    o[34] = lights.lights[0].halfHeight;
    o[35] = lights.lights[0].twoSided;
    o[36] = lights.lights[1].twoSided;
    o[37] = lights.ltcTable[2 * (5 * OROSMO_LTC_TABLE_SIZE + 7)].y;
    o[38] = lights.ltcTable[2 * (20 * OROSMO_LTC_TABLE_SIZE + 31) + 1].x;
    o[39] = float(lights.size);
}
)";
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            CompileOptions options;
            options.name = "area-lights-values";
            options.includeResolver = fileIncludeResolver({shaderDir()});
            auto shader = createShaderFromGlsl(*gpu.device, ShaderStage::kCompute, cs, options);
            INFO((shader ? std::string() : shader.error().message));
            REQUIRE(shader.has_value());
            auto pipe = gpu->createComputePipeline({.compute = *shader});
            REQUIRE(pipe.has_value());

            auto lights = rd::LightManager::create(*gpu.device, 1); // grandit : la table est réécrite dans le nouveau tampon
            REQUIRE(lights.has_value());
            const rd::Light rect = rd::rectLight({.position = {0.2f, 1.5f, -0.1f},
                                                  .direction = {0.1f, -1.0f, 0.2f},
                                                  .widthAxis = {1, 0, 1},
                                                  .width = 2.0f,
                                                  .height = 0.8f,
                                                  .range = 6.0f,
                                                  .twoSided = true});
            const rd::Light disk =
                rd::diskLight({.position = {-0.5f, 2.0f, 0.5f}, .direction = {0.2f, -1.0f, 0.0f}, .radius = 0.6f, .range = 3.0f});
            lights->addLight(rect);
            REQUIRE(lights->upload().has_value());
            lights->addLight(disk);
            REQUIRE(lights->upload().has_value());

            const BufferHandle out = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, 40 * 4);
            BindGroupDesc g;
            g.entries = {{.binding = 0, .type = BindingType::kStorageBuffer, .buffer = out},
                         {.binding = 1, .type = BindingType::kStorageBuffer, .buffer = lights->buffer().handle()}};
            auto group = gpu->createBindGroup(g);
            REQUIRE(group.has_value());
            gpu.run(
                [&](CommandEncoder &e)
                {
                    e.bindComputePipeline(*pipe);
                    e.setBindGroup(0, *group);
                    e.dispatch(1, 1, 1);
                });
            auto data = gpu->readBuffer(out, 0, 40 * 4);
            REQUIRE(data.has_value());
            float v[40];
            std::memcpy(v, data->data(), sizeof v);

            const glm::vec3 points[3] = {{0.0f, 0.0f, 0.0f}, {0.4f, 0.2f, -0.3f}, {-1.2f, 0.5f, 0.7f}};
            const glm::vec3 normals[3] = {
                {0.0f, 1.0f, 0.0f}, glm::normalize(glm::vec3(0.3f, 1.0f, 0.1f)), glm::normalize(glm::vec3(1.0f, 0.4f, 0.2f))};
            const glm::vec3 eye(0.5f, 3.0f, 4.0f);
            const rd::Light both[2] = {rect, disk};
            for (int k = 0; k < 2; ++k)
            {
                for (int j = 0; j < 3; ++j)
                {
                    INFO("light ", k, ", point ", j);
                    const int base = (k * 3 + j) * 5;
                    const glm::vec3 toEye = glm::normalize(eye - points[j]);
                    const rd::LtcCoefficients c = rd::ltcCoefficients(0.45f, glm::dot(normals[j], toEye));
                    CHECK(v[base] == doctest::Approx(rd::areaLightFormFactor(both[k], points[j], normals[j])).epsilon(1e-3).scale(1e-3));
                    CHECK(v[base + 1] == doctest::Approx(rd::areaLightSpecularIntegral(both[k], points[j], normals[j], toEye, 0.45f))
                                             .epsilon(2e-3)
                                             .scale(1e-3));
                    CHECK(v[base + 2] == doctest::Approx(c.norm).epsilon(1e-4));
                    CHECK(v[base + 3] == doctest::Approx(c.fresnel).epsilon(1e-4).scale(1e-4));
                    CHECK(v[base + 4] == doctest::Approx(rd::areaLightWindow(both[k], points[j])).epsilon(1e-4));
                }
            }
            CHECK(v[0] > 0.1f); // le point sous le rectangle est éclairé
            CHECK(v[30] == 5.0f);
            CHECK(v[31] == doctest::Approx(rect.axis.x));
            CHECK(v[32] == doctest::Approx(rect.axis.z));
            CHECK(v[33] == 1.0f);
            CHECK(v[34] == doctest::Approx(0.4f));
            CHECK(v[35] == 1.0f);
            CHECK(v[36] == 0.0f);
            CHECK(v[37] == rd::kLtcTable[(5 * 32 + 7) * 8 + 1]);
            CHECK(v[38] == rd::kLtcTable[(20 * 32 + 31) * 8 + 4]);
            CHECK(v[39] == 2.0f);
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "G1363 area lights seen from afar (second order) and close (polygon) match the CPU integrals: rectangle, long rectangle, disk; "
        "G1361 a box light gives the sum of its six faces, none on itself; G1362 the polynomial matrix of mesh.frag follows the table")
    {
        const char *cs = R"(#version 450
#include "../include/orosmo/math.glsl"
#include "../include/orosmo/lights.glsl"
#include "light_block.glsl"
#include "area_lights.glsl"
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) buffer Out { float o[]; };
layout(set = 0, binding = 2, std430) readonly buffer In { vec4 f[]; };
void main()
{
    const int k = int(gl_GlobalInvocationID.x);
    const LightStruct l = lights.lights[int(f[3 * k].w)];
    const vec3 p = f[3 * k].xyz;
    const vec3 n = f[3 * k + 1].xyz;
    const vec3 v = f[3 * k + 2].xyz;
    const mat3 wide = ltcInversePhong16(dot(n, v));
    float formFactor;
    float specular;
    vec2 magnitude;
    areaLightIntegrals(l, l.position, p, n, v, 0.45, formFactor, specular, magnitude);
    o[10 * k] = formFactor;
    o[10 * k + 1] = specular;
    o[10 * k + 2] = areaLightFormFactor(l, l.position, p, n);
    o[10 * k + 3] = areaLightWindow(l, l.position, p);
    areaLightLobes(l, l.position, p, areaView(n, v, wide), OROSMO_LOBE_POINT, formFactor, specular);
    o[10 * k + 4] = areaLightFacesAway(l, l.position, p) ? 0.0 : specular;
    vec2 unused;
    o[10 * k + 5] = areaLightFar(l, l.position - p, areaView(n, v, wide), OROSMO_LOBE_POINT, unused) ? 1.0 : 0.0;
    o[10 * k + 6] = wide[0][0];
    o[10 * k + 7] = wide[0][2];
    o[10 * k + 8] = wide[2][0];
    o[10 * k + 9] = wide[2][2];
}
)";
        const glm::vec3 half(0.5f, 0.2f, 0.3f);
        const std::vector<rd::Light> box = glowingBox(placedBox(), half, glm::vec3(1.0f));
        const glm::vec3 at(placedBox()[3]);
        // Rangs dans le tampon : 0 carré, 1 néon (plus haut que large : retourné à l'envoi), 2 disque à deux faces, 3 à 8 le pavé.
        std::vector<rd::Light> lights = {
            rd::rectLight({.position = at, .direction = {0.3f, -1.0f, 0.2f}, .width = 0.8f, .height = 0.7f}),
            rd::rectLight({.position = at, .direction = {0.0f, -0.4f, 1.0f}, .width = 0.1f, .height = 1.4f}),
            rd::diskLight({.position = at, .direction = {-0.2f, 0.1f, 1.0f}, .radius = 0.4f, .twoSided = true})};
        lights.insert(lights.end(), box.begin(), box.end());
        constexpr std::size_t kPoints = 4096;
        std::vector<glm::vec4> in;
        std::uint32_t seed = 7;
        const auto random = [&seed] { return static_cast<float>((seed = seed * 1664525u + 1013904223u) >> 8) / 16777216.0f * 2.0f - 1.0f; };
        const auto direction = [&random] { return glm::normalize(glm::vec3(random(), random(), random()) + glm::vec3(1e-3f)); };
        for (std::size_t k = 0; k < kPoints; ++k)
        {
            // Un quart des points par lumière, de 0,05 à 6 m ; les premiers du pavé sont sur le pavé lui-même : rien.
            const std::size_t light = k % 4;
            glm::vec3 p = at + direction() * (0.05f * std::exp2(7.0f * (0.5f + 0.5f * random())));
            if (light == 3)
            {
                glm::vec3 local = direction();
                local /= std::max({std::abs(local.x) / half.x, std::abs(local.y) / half.y, std::abs(local.z) / half.z}); // sur le pavé
                local *= k < 128 ? 1.0f : 1.0f + 0.05f * std::exp2(8.0f * (0.5f + 0.5f * random()));
                p = glm::vec3(placedBox() * glm::vec4(local, 1.0f));
            }
            else if (const float height = glm::dot(p - at, lights[light].direction); std::abs(height) < 0.01f)
            {
                // Dans le plan de la lampe, presque sur elle : l'arête qui ferme le polygone sur l'horizon vaut un demi-tour, que ltcEdge
                // ne sait pas mesurer en simple précision (G1365).
                p += lights[light].direction * 0.02f;
            }
            glm::vec3 n = direction();
            const glm::vec3 v = direction();
            if (light != 3 && k < 256)
            {
                // Devant la lampe, à peine assez loin pour le calcul de loin, horizon au travers de son centre : la moitié éclaire (revue
                // de #194).
                const rd::Light &l = lights[light];
                const float across = std::sqrt(20.0f * (l.halfWidth * l.halfWidth + l.halfHeight * l.halfHeight));
                p = at + l.direction * across * (1.01f + 0.2f * static_cast<float>(k) / 256.0f);
                n = glm::normalize(glm::cross(l.direction, n));
            }
            in.emplace_back(p, static_cast<float>(light));
            in.emplace_back(n, 0.0f);
            in.emplace_back(glm::dot(n, v) < 0.0f ? -v : v, 0.0f);
        }
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            CompileOptions options;
            options.name = "area-lights-shapes";
            options.includeResolver = fileIncludeResolver({shaderDir()});
            auto shader = createShaderFromGlsl(*gpu.device, ShaderStage::kCompute, cs, options);
            INFO((shader ? std::string() : shader.error().message));
            REQUIRE(shader.has_value());
            auto pipe = gpu->createComputePipeline({.compute = *shader});
            REQUIRE(pipe.has_value());
            auto manager = rd::LightManager::create(*gpu.device);
            REQUIRE(manager.has_value());
            manager->addLights(lights);
            REQUIRE(manager->upload().has_value());
            constexpr std::size_t kValues = 10;
            const BufferHandle input = gpu.buffer(BufferUsage::kStorage, std::as_bytes(std::span(in)), in.size() * sizeof(glm::vec4));
            const BufferHandle out = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, kPoints * kValues * 4);
            BindGroupDesc g;
            g.entries = {{.binding = 0, .type = BindingType::kStorageBuffer, .buffer = out},
                         {.binding = 1, .type = BindingType::kStorageBuffer, .buffer = manager->buffer().handle()},
                         {.binding = 2, .type = BindingType::kStorageBuffer, .buffer = input}};
            auto group = gpu->createBindGroup(g);
            REQUIRE(group.has_value());
            gpu.run(
                [&](CommandEncoder &e)
                {
                    e.bindComputePipeline(*pipe);
                    e.setBindGroup(0, *group);
                    e.dispatch(static_cast<std::uint32_t>(kPoints / 64), 1, 1);
                });
            auto data = gpu->readBuffer(out, 0, kPoints * kValues * 4);
            REQUIRE(data.has_value());
            std::vector<float> values(kPoints * kValues);
            std::memcpy(values.data(), data->data(), values.size() * 4);
            // Écarts les plus grands : facteur de forme, lobe PBR (rugosité 0,45), facteur de forme seul, fenêtre, lobe large, matrice.
            float worst[4][6] = {};
            int far[4] = {};
            int lit[4] = {};
            for (std::size_t k = 0; k < kPoints; ++k)
            {
                const float *value = values.data() + k * kValues;
                const std::size_t light = k % 4;
                const glm::vec3 p(in[3 * k]);
                const glm::vec3 n(in[3 * k + 1]);
                const glm::vec3 v(in[3 * k + 2]);
                double formFactor = 0.0;
                double specular = 0.0;
                double wide = 0.0;
                float window = 0.0f;
                const glm::mat3 wideMatrix = rd::ltcCoefficients(0.58f, glm::dot(n, v)).inverse;
                const glm::dmat3 lobe(rd::ltcCoefficients(0.45f, glm::dot(n, v)).inverse);
                for (std::size_t face = light; face < (light == 3 ? 9u : light + 1u); ++face)
                {
                    formFactor += exactIntegral(lights[face], p, n, v, glm::dmat3(1.0));
                    specular += exactIntegral(lights[face], p, n, v, lobe);
                    wide += exactIntegral(lights[face], p, n, v, glm::dmat3(wideMatrix));
                    window = std::max(window, rd::areaLightWindow(lights[face], p));
                }
                const float errors[6] = {static_cast<float>(std::abs(value[0] - formFactor)),
                                         static_cast<float>(std::abs(value[1] - specular)),
                                         static_cast<float>(std::abs(value[2] - formFactor)),
                                         std::abs(value[3] - window),
                                         static_cast<float>(std::abs(value[4] - wide)),
                                         std::max({std::abs(value[6] - wideMatrix[0][0]), std::abs(value[7] - wideMatrix[0][2]),
                                                   std::abs(value[8] - wideMatrix[2][0]), std::abs(value[9] - wideMatrix[2][2])})};
                for (int e = 0; e < 6; ++e)
                {
                    CHECK(std::isfinite(errors[e]));
                    worst[light][e] = std::max(worst[light][e], errors[e]);
                }
                far[light] += value[5] > 0.5f ? 1 : 0;
                lit[light] += formFactor > 0.01 ? 1 : 0;
                if (light == 3 && k < 128)
                {
                    CHECK(value[0] == 0.0f);
                }
            }
            const std::string names[4] = {"square", "neon", "disk", "box"};
            for (int light = 0; light < 4; ++light)
            {
                const float *w = worst[light];
                MESSAGE(names[light], ": form factor ", w[0], ", lobe ", w[1], ", form factor alone ", w[2], ", window ", w[3],
                        ", wide lobe ", w[4], ", matrix ", w[5], ", far ", far[light], ", lit ", lit[light]);
                CHECK(w[0] < 2e-4f);
                CHECK(w[1] < 6e-4f);
                CHECK(w[2] < 2e-4f);
                CHECK(w[3] < (light == 3 ? 0.03f : 1e-4f)); // pavé : distance prise à sa sphère, plus à celle de chaque face
                CHECK(w[4] < 1e-2f);                        // compte pour 1/17 dans mesh.frag
                CHECK(w[5] < 6.5e-3f);
                CHECK(far[light] > 150); // les deux calculs sont essayés
                CHECK(far[light] < 900);
                CHECK(lit[light] > 100);
            }
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1308 ltcIntegrate on the GPU: the polygon of a distant light, clipped or not, stays within 3e-5 of the "
              "CPU integral, above the horizon, on it and across it")
    {
        // Centre (w : 1 rectangle, 0 disque), T (w : deux faces), B, dans le repère où l'horizon est z = 0.
        const glm::vec4 frames[8 * 3] = {
            {3.07f, 0.0f, 0.7601f, 1.0f}, {0.6f, 0.0f, 0.8f, 0.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // traverse l'horizon : découpé (revue de #189)
            {3.07f, 0.0f, 0.7995f, 1.0f}, {0.6f, 0.0f, 0.8f, 0.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // dépasse à peine : polygone
            {3.10f, 0.0f, 0.8f, 1.0f},    {0.6f, 0.0f, 0.8f, 0.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // posé sur l'horizon : polygone
            {1.0f, 2.0f, 3.0f, 1.0f},     {0.5f, 0.0f, 0.1f, 0.0f},
            {0.0f, 0.4f, 0.2f, 0.0f}, // au-dessus
            {0.3f, 0.2f, 1.2f, 1.0f},     {0.5f, 0.0f, 0.1f, 0.0f},
            {0.0f, 0.4f, 0.2f, 0.0f}, // proche : polygone
            {4.1f, 0.0f, 0.7995f, 0.0f},  {0.6f, 0.0f, 0.8f, 0.0f},
            {0.0f, -1.0f, 0.0f, 0.0f}, // disque qui dépasse à peine
            {1.0f, 1.0f, 3.0f, 0.0f},     {0.5f, 0.0f, 0.0f, 1.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // disque vu de dos, deux faces
            {1.0f, 1.0f, 3.0f, 0.0f},     {0.5f, 0.0f, 0.0f, 0.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // le même, une seule face : 0
        };
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            const std::vector<float> v = gpuIntegrals(gpu, frames);
            for (std::size_t k = 0; k < 8; ++k)
            {
                INFO("frame ", k);
                const float reference = cpuIntegral(std::span<const glm::vec4, 3>(frames + 3 * k, 3));
                CHECK(std::abs(v[k] - reference) < 3e-5f);
                if (k != 7)
                    CHECK(reference > 1e-3f);
            }
            CHECK(v[7] == 0.0f);
            gpu.expectNoValidationErrors();
        }
    }
}

namespace
{

constexpr std::uint32_t kWidth = 96;
constexpr std::uint32_t kHeight = 64;
constexpr float kGround = 0.8f; // couleur du sol (sommets)

rd::MeshData groundData(float half)
{
    rd::MeshData d;
    d.vertices = {-half, 0, -half, 0, 1, 0, kGround, kGround, kGround, //
                  half,  0, -half, 0, 1, 0, kGround, kGround, kGround, //
                  half,  0, half,  0, 1, 0, kGround, kGround, kGround, //
                  -half, 0, half,  0, 1, 0, kGround, kGround, kGround};
    d.indices = {0, 1, 2, 0, 2, 3};
    d.attributeSizes = {3, 3, 3};
    d.name = "ground";
    return d;
}

// Sol (mesh.frag, forward et forward+) vu depuis (0, 3, 6) : le centre de l'image est l'origine du sol.
struct Plane
{
    Gpu gpu;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::shared_ptr<rd::ShaderProgram> forward;
    std::shared_ptr<rd::ShaderProgram> forwardPlus;
    std::optional<rd::Mesh> ground;
    std::optional<rd::Mesh> object; // dessiné après le sol, avec le programme du renderer
    std::optional<rd::LightManager> lights;
    TextureHandle output;
    rd::Camera camera;

    explicit Plane(Backend backend) : gpu(backend, {kWidth, kHeight})
    {
        if (!gpu.device)
        {
            return;
        }
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        auto created = rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()});
        REQUIRE(created.has_value());
        renderer = std::move(*created);
        auto f = library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag");
        INFO((f ? std::string() : f.error().message));
        REQUIRE(f.has_value());
        forward = *f;
        auto fp = library->loadGraphics(shaderDir() / "mesh.vert", shaderDir() / "mesh.frag", rd::forwardPlusDefines());
        INFO((fp ? std::string() : fp.error().message));
        REQUIRE(fp.has_value());
        forwardPlus = *fp;
        auto mesh = rd::Mesh::create(*gpu.device, groundData(10.0f));
        REQUIRE(mesh.has_value());
        ground.emplace(std::move(*mesh));
        auto l = rd::LightManager::create(*gpu.device);
        REQUIRE(l.has_value());
        lights.emplace(std::move(*l));
        output = gpu.target(Format::kRGBA8Unorm, {kWidth, kHeight}, "output");
        camera.setAspect(kWidth, kHeight);
        camera.setNearPlane(0.1f);
        camera.setPosition({0.0f, 3.0f, 6.0f});
        camera.setOrientation(glm::normalize(glm::vec3(0.0f, -3.0f, -6.0f)));
        renderer->setOutputResolution(static_cast<int>(kWidth), static_cast<int>(kHeight));
    }
    ~Plane() { renderer.reset(); }

    // `program` nul : celui que le renderer choisit (définitions de la scène). `midFrame` : appelé entre setCamera et le dessin.
    rd::Image render(const std::shared_ptr<rd::ShaderProgram> &program, const std::function<void()> &midFrame = {})
    {
        ground->setProgram(program);
        REQUIRE(lights->upload().has_value());
        renderer->setLights(&*lights);
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                if (midFrame)
                {
                    midFrame();
                }
                auto drawn = program != nullptr ? renderer->drawMesh(*ground, camera) : renderer->drawMesh(*ground);
                INFO((drawn ? std::string() : drawn.error().message));
                REQUIRE(drawn.has_value());
                if (object)
                {
                    REQUIRE(renderer->drawMesh(*object).has_value());
                }
                auto ended = renderer->endFrame({output, Format::kRGBA8Unorm, {kWidth, kHeight}});
                INFO((ended ? std::string() : ended.error().message));
                REQUIRE(ended.has_value());
            });
        auto image = rd::readImage(*gpu.device, renderer->sceneTarget().color(0));
        REQUIRE(image.has_value());
        return *image;
    }
};

// Moyenne du canal rouge des quatre pixels du centre de l'image (le centre du sol), en [0, 1].
double centerValue(const rd::Image &image)
{
    double sum = 0.0;
    for (std::uint32_t y = kHeight / 2 - 1; y <= kHeight / 2; ++y)
    {
        for (std::uint32_t x = kWidth / 2 - 1; x <= kWidth / 2; ++x)
        {
            sum += image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4];
        }
    }
    return sum / 4.0 / 255.0;
}

std::uint8_t maxRed(const rd::Image &image)
{
    std::uint8_t m = 0;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
    {
        m = std::max(m, image.rgba[i]);
    }
    return m;
}

} // namespace

TEST_SUITE("renderer/area-light")
{
    TEST_CASE("REN-42 a plane lit by a rectangle: the centre matches the analytic form factor (Vulkan, OpenGL; forward and forward+)")
    {
        FOR_EACH_BACKEND(backend)
        {
            Plane f(backend);
            REQUIRE(f.gpu.device);
            const rd::Light panel = ceilingPanel();
            f.lights->addLight(panel);
            const rd::Image forward = f.render(f.forward);
            // mesh.frag : sol × intensité × (facteur de forme + spéculaire de Phong intégré / 17), fenêtre ≈ 1.
            const double formFactor = centeredRectFormFactor(2.0, 1.0, 1.5);
            const glm::vec3 toEye = glm::normalize(glm::vec3(0.0f, 3.0f, 6.0f));
            const double specular = rd::areaLightSpecularIntegral(panel, {0, 0, 0}, {0, 1, 0}, toEye, 0.58f) / 17.0;
            const double expected = kGround * (formFactor + specular);
            const double centre = centerValue(forward);
            INFO("centre ", centre, ", expected ", expected, " (form factor ", formFactor, ", specular ", specular, ")");
            CHECK(specular < 0.05 * formFactor); // presque tout est diffus : c'est bien le facteur de forme qu'on mesure
            CHECK(std::abs(centre - expected) <= 2.5 / 255.0);
            CHECK(std::abs(centre - kGround * formFactor) <= 0.05 * kGround * formFactor);

            // Forward+ : même image (le culling garde le rectangle dans les clusters qu'il éclaire).
            auto fp = rd::enableForwardPlus(*f.renderer, *f.gpu.device, *f.library, *f.pipelines, shaderDir());
            REQUIRE(fp.has_value());
            const rd::Image clustered = f.render(f.forwardPlus);
            auto diff = rd::compareImages(forward, clustered, 1);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);
            rd::disableForwardPlus(*f.renderer);

            // Tourné vers le haut : le sol est derrière, rien ; double face : éclairé comme avant.
            rd::Light up = panel;
            up.direction = {0, 1, 0};
            REQUIRE(f.lights->setLight(0, up).has_value());
            CHECK(maxRed(f.render(f.forward)) == 0);
            up.twoSided = true;
            REQUIRE(f.lights->setLight(0, up).has_value());
            CHECK(std::abs(centerValue(f.render(f.forward)) - kGround * formFactor) <= 0.05 * kGround * formFactor);

            // Disque coaxial : r² / (r² + h²).
            REQUIRE(
                f.lights->setLight(0, rd::diskLight({.position = {0, 1.0f, 0}, .direction = {0, -1, 0}, .radius = 0.8f, .range = 100.0f}))
                    .has_value());
            const double diskFactor = 0.64 / (0.64 + 1.0);
            CHECK(std::abs(centerValue(f.render(f.forward)) - kGround * diskFactor) <= 0.05 * kGround * diskFactor);

            // G1361, G1364 : un pavé lumineux, un néon et une ponctuelle ; le forward calcule les surfaces dans leur boucle, le forward+
            // avec les autres lumières.
            for (const rd::Light &face : glowingBox(placedBox(), {0.5f, 0.2f, 0.3f}, {1.6f, 0.8f, 0.2f}))
            {
                f.lights->addLight(face);
            }
            f.lights->addLight(rd::rectLight({.position = {-2, 1, 0}, .direction = {0.5f, -1, 0}, .width = 2.0f, .height = 0.1f}));
            f.lights->addLight(rd::pointLight({.position = {2, 1, 1}, .intensity = 0.3f, .range = 6.0f}));
            const rd::Image mixed = f.render(f.forward);
            CHECK(maxRed(mixed) > 60);
            fp = rd::enableForwardPlus(*f.renderer, *f.gpu.device, *f.library, *f.pipelines, shaderDir());
            REQUIRE(fp.has_value());
            diff = rd::compareImages(mixed, f.render(f.forwardPlus), 1);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);
            rd::disableForwardPlus(*f.renderer);
            f.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1420 without an area light the mesh programs do not hold their computation; the first one brings it back, in its own frame")
    {
        FOR_EACH_BACKEND(backend)
        {
            Plane f(backend);
            REQUIRE(f.gpu.device);
            const auto bare = [](const rd::SceneRenderer &r)
            { return std::ranges::any_of(r.shaderDefines(), [](const auto &d) { return d.first == "OROSMO_NO_AREA_LIGHTS"; }); };
            f.lights->setAmbientLight({1, 1, 1}, 0.05f);
            f.lights->addLight(rd::pointLight({.position = {1, 1, 1}, .intensity = 0.5f, .range = 6.0f}));
            // Programme résolu au dessin (définitions de la scène) contre programme complet, imposé.
            const rd::Image points = f.render(nullptr);
            CHECK(bare(*f.renderer));
            auto diff = rd::compareImages(points, f.render(f.forward), 0);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);

            // Une lumière de surface ajoutée entre beginFrame et le dessin : déjà vue par cette image.
            const std::uint64_t before = f.renderer->revision();
            const rd::Image lit = f.render(nullptr,
                                           [&]
                                           {
                                               f.lights->addLight(ceilingPanel());
                                               REQUIRE(f.lights->upload().has_value());
                                           });
            CHECK(maxRed(lit) > maxRed(points));
            CHECK_FALSE(bare(*f.renderer));
            CHECK(f.renderer->revision() != before);
            diff = rd::compareImages(lit, f.render(f.forward), 0);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);

            // Retirée : les programmes gardent le calcul (pas de recompilation à chaque aller-retour).
            f.lights->removeLight(1);
            const std::uint64_t kept = f.renderer->revision();
            diff = rd::compareImages(points, f.render(nullptr), 0);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);
            CHECK(f.renderer->revision() == kept);

            // D'autres lumières choisies pendant l'image, et keepAreaLights d'avance.
            auto other = rd::LightManager::create(*f.gpu.device);
            REQUIRE(other.has_value());
            other->addLight(ceilingPanel());
            REQUIRE(other->upload().has_value());
            auto fresh = rd::SceneRenderer::create(*f.gpu.device, *f.library, *f.pipelines, {.shaderDirectory = shaderDir()});
            REQUIRE(fresh.has_value());
            CHECK(bare(**fresh));
            (*fresh)->setLights(&*other);
            CHECK_FALSE(bare(**fresh));
            fresh = rd::SceneRenderer::create(*f.gpu.device, *f.library, *f.pipelines, {.shaderDirectory = shaderDir()});
            REQUIRE(fresh.has_value());
            (*fresh)->keepAreaLights();
            CHECK_FALSE(bare(**fresh));
            f.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "G1423 forward+: the area lights end the list of a cluster, and their half-resolution tile follows it; G1422 the tile is made "
        "from a number of lights on")
    {
        FOR_EACH_BACKEND(backend)
        {
            Plane f(backend);
            REQUIRE(f.gpu.device);
            f.lights->setAmbientLight({1, 1, 1}, 0.05f);
            for (int i = 0; i < 6; ++i) // rangs 0, 2, 4... : surfaces ; 1, 3, 5... : ponctuelles
            {
                const float x = -2.5f + static_cast<float>(i);
                f.lights->addLight(rd::rectLight({.position = {x, 1.2f, 0.5f * static_cast<float>(i % 2)},
                                                  .direction = {0.2f, -1, 0},
                                                  .width = 0.8f,
                                                  .height = 0.2f,
                                                  .intensity = 5.0f,
                                                  .range = 3.0f}));
                f.lights->addLight(rd::pointLight({.position = {x, 0.8f, 1.5f}, .intensity = 0.1f, .range = 1.5f}));
            }
            const rd::Image forward = f.render(nullptr);
            const auto passes = [&](const char *name) { return std::ranges::count(f.renderer->renderGraph().executionOrder(), name); };
            CHECK(maxRed(forward) > 60);
            CHECK(passes(rd::kHalfAreaPass) == 0); // éteinte par défaut

            auto fp = rd::enableForwardPlus(*f.renderer, *f.gpu.device, *f.library, *f.pipelines, shaderDir());
            REQUIRE(fp.has_value());
            const rd::Image clustered = f.render(nullptr);
            auto diff = rd::compareImages(forward, clustered, 1);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);
            std::size_t mixed = 0;
            for (std::uint32_t c = 0; c < (*fp)->settings().clusterCount(); c += 7)
            {
                auto list = (*fp)->readClusterLights(c);
                REQUIRE(list.has_value());
                CHECK(std::ranges::is_partitioned(*list, [](std::uint32_t i) { return i % 2 == 1; }));
                mixed += std::ranges::any_of(*list, [](std::uint32_t i) { return i % 2 == 0; }) &&
                                 std::ranges::any_of(*list, [](std::uint32_t i) { return i % 2 == 1; })
                             ? 1u
                             : 0u;
            }
            CHECK(mixed > 0u);

            // La tuile, en forward+ puis en forward : la même image, à peu de chose près.
            constexpr std::uint32_t kNever = 0x80000000u; // les six ponctuelles ne comptent pas ici : voir G1470
            f.renderer->setHalfAreaMinimum({.alone = 6, .shared = 1, .localsAlone = kNever, .localsShared = kNever});
            f.renderer->setHalfAreaLights(true);
            (void)f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 0); // six lampes, en forward+ il en faut le double
            f.renderer->setHalfAreaMinimum({.alone = kNever, .shared = kNever, .localsAlone = kNever, .localsShared = kNever});
            (void)f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 0);
            f.renderer->setHalfAreaMinimum({.alone = 3, .shared = 1, .localsAlone = kNever, .localsShared = kNever});
            const rd::Image tile = f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 1);
            diff = rd::compareImages(clustered, tile, 2);
            REQUIRE(diff.has_value());
            INFO("forward+ tile: max delta ", int(diff->maxDelta), ", more than 2/255 apart: ", diff->outOfTolerance);
            CHECK(int(diff->maxDelta) <= 8);
            CHECK(diff->outOfTolerance < static_cast<std::uint64_t>(kWidth) * kHeight / 100);
            diff = rd::compareImages(clustered, tile, 0);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance > 0); // elle est bien lue
            rd::disableForwardPlus(*f.renderer);
            f.renderer->setHalfAreaMinimum({.alone = 6, .shared = 1, .localsAlone = kNever, .localsShared = kNever});
            const rd::Image tileForward = f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 1);
            diff = rd::compareImages(tile, tileForward, 1);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);

            // Une de moins : au-dessus du quart de marge, elle reste. Deux de moins : elle part, un moment après.
            f.lights->removeLight(0);
            (void)f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 1);
            for (std::uint32_t i = 0; i < rd::SceneRenderer::kHalfAreaKeptFrames + 2; ++i)
            {
                (void)f.render(nullptr);
            }
            CHECK(passes(rd::kHalfAreaPass) == 1);
            f.lights->removeLight(1);
            (void)f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 1);
            for (std::uint32_t i = 0; i < rd::SceneRenderer::kHalfAreaKeptFrames; ++i)
            {
                (void)f.render(nullptr);
            }
            CHECK(passes(rd::kHalfAreaPass) == 0);
            // Cinq ne suffisent pas à la rallumer ; six, tout de suite.
            f.lights->addLight(ceilingPanel());
            (void)f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 0);
            f.lights->addLight(ceilingPanel());
            (void)f.render(nullptr);
            CHECK(passes(rd::kHalfAreaPass) == 1);
            f.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("G1380 a frame whose draws use two LightManagers: no refusal, the picture of every pixel computed, no tile afterwards")
    {
        FOR_EACH_BACKEND(backend)
        {
            for (const bool edges : {false, true}) // les bords à part écrivent aussi dans la texture des tuiles
            {
                CAPTURE(edges);
                Plane f(backend);
                REQUIRE(f.gpu.device);
                auto other = rd::LightManager::create(*f.gpu.device);
                REQUIRE(other.has_value());
                for (int i = 0; i < 4; ++i)
                {
                    const float x = -2.0f + 1.3f * static_cast<float>(i);
                    f.lights->addLight(
                        rd::rectLight({.position = {x, 1.2f, 0.5f}, .direction = {0.2f, -1, 0}, .width = 0.8f, .intensity = 3.0f}));
                    other->addLight(rd::pointLight({.position = {x, 1.5f, 1.0f}, .color = {0, 1, 0}, .intensity = 1.0f, .range = 8.0f}));
                }
                REQUIRE(f.lights->upload().has_value());
                REQUIRE(other->upload().has_value());
                rd::MeshBuilder ball(rd::MeshLayout::kColored);
                ball.addSphere(glm::vec3(0.5f), glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), {0.3f, 0.5f, 0.6f});
                auto mesh = ball.create(*f.gpu.device);
                REQUIRE(mesh.has_value());
                f.renderer->setHalfAreaMinimum({.alone = 2, .edges = edges ? 2u : 100u});
                const auto picture = [&](bool two)
                {
                    f.gpu.run(
                        [&](CommandEncoder &e)
                        {
                            f.renderer->setLights(&*f.lights);
                            REQUIRE(f.renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                            REQUIRE(f.renderer->setCamera(f.camera).has_value());
                            REQUIRE(f.renderer->drawMesh(*f.ground).has_value());
                            if (two)
                            {
                                f.renderer->setLights(&*other);
                            }
                            REQUIRE(f.renderer->drawMesh(*mesh).has_value());
                            f.renderer->setLights(&*f.lights);
                            auto ended = f.renderer->endFrame({f.output, Format::kRGBA8Unorm, {kWidth, kHeight}});
                            INFO((ended ? std::string() : ended.error().message));
                            REQUIRE(ended.has_value());
                        });
                    auto image = rd::readImage(*f.gpu.device, f.renderer->sceneTarget().color(0));
                    REQUIRE(image.has_value());
                    return std::move(*image);
                };
                const rd::Image whole = picture(true);
                f.renderer->setHalfAreaLights(true);
                (void)picture(false);
                CHECK(f.renderer->halfLightingTiles() != 0); // un seul : la tuile
                for (int i = 0; i < 2; ++i)                  // l'image où on le découvre, puis une image sans tuile
                {
                    const auto diff = rd::compareImages(whole, picture(true), 1);
                    REQUIRE(diff.has_value());
                    CHECK(diff->outOfTolerance == 0);
                }
                CHECK(f.renderer->halfLightingTiles() == 0);
                (void)picture(false);
                CHECK(f.renderer->halfLightingTiles() == 0); // elle ne revient pas d'elle-même
                f.renderer->setHalfAreaLights(true);
                (void)picture(false);
                CHECK(f.renderer->halfLightingTiles() != 0);
                f.gpu.expectNoValidationErrors();
            }
        }
    }

    TEST_CASE("G1470 half resolution also holds the point and spot lights without a shadow: almost the same picture, forward and forward+, "
              "with and without area lights; both kinds add up towards the number of lights the tile is made from")
    {
        FOR_EACH_BACKEND(backend)
        {
            Plane f(backend);
            REQUIRE(f.gpu.device);
            f.lights->setAmbientLight({1, 1, 1}, 0.05f);
            f.lights->addLight(rd::directionalLight(glm::normalize(glm::vec3(0.3f, 1, 0.2f)), glm::vec3(1.0f), 0.1f));
            for (int i = 0; i < 8; ++i)
            {
                const float x = -2.8f + 0.8f * static_cast<float>(i);
                if (i % 2 == 0)
                {
                    f.lights->addLight(rd::pointLight({.position = {x, 1.0f, 0.4f}, .intensity = 1.6f, .range = 12.0f}));
                }
                else
                {
                    f.lights->addLight(
                        rd::spotLight({.position = {x, 1.6f, 0.0f}, .direction = {0.1f, -1, 0.2f}, .intensity = 1.8f, .range = 14.0f}));
                }
            }
            // Une boule posée sur le sol : un contour rond, des triangles de quelques pixels, une ombre propre (G1471).
            rd::MeshBuilder ball(rd::MeshLayout::kColored);
            ball.addSphere(glm::vec3(0.5f), glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), {0.3f, 0.5f, 0.6f});
            auto mesh = ball.create(*f.gpu.device);
            REQUIRE(mesh.has_value());
            f.object.emplace(std::move(*mesh));
            bool edges = false; // les bords de la tuile sont calculés à part
            const auto passes = [&]
            {
                const std::vector<std::string> order = f.renderer->renderGraph().executionOrder();
                const auto rank = [&order](const char *name) { return std::ranges::find(order, name) - order.begin(); };
                const auto count = std::ranges::count(order, rd::kHalfAreaPass);
                CHECK(std::ranges::count(order, rd::kHalfEdgesPass) == (edges ? count : 0));
                CHECK((!edges || (rank(rd::kHalfAreaPass) < rank(rd::kHalfEdgesPass) && rank(rd::kHalfEdgesPass) < rank("scene"))));
                return count;
            };
            const auto close = [&](const rd::Image &whole, const rd::Image &tile)
            {
                auto diff = rd::compareImages(whole, tile, 2);
                REQUIRE(diff.has_value());
                INFO("max delta ", int(diff->maxDelta), ", more than 2/255 apart: ", diff->outOfTolerance);
                CHECK(int(diff->maxDelta) <= 8);
                CHECK(diff->outOfTolerance < static_cast<std::uint64_t>(kWidth) * kHeight / 100);
                diff = rd::compareImages(whole, tile, 0);
                REQUIRE(diff.has_value());
                CHECK(diff->outOfTolerance > 0); // elle est bien lue
            };
            // Huit lumières locales : la tuile à partir de huit, pas de neuf ; le double en forward+.
            const rd::Image whole = f.render(nullptr);
            CHECK(maxRed(whole) > 60);
            CHECK(passes() == 0);
            f.renderer->setHalfAreaLights(true);
            f.renderer->setHalfAreaMinimum({.localsAlone = 9});
            (void)f.render(nullptr);
            CHECK(passes() == 0);
            f.renderer->setHalfAreaMinimum({.localsAlone = 8});
            const rd::Image tile = f.render(nullptr);
            CHECK(passes() == 1);
            close(whole, tile);
            auto fp = rd::enableForwardPlus(*f.renderer, *f.gpu.device, *f.library, *f.pipelines, shaderDir());
            REQUIRE(fp.has_value());
            f.renderer->setHalfAreaMinimum({.localsAlone = 4});
            const rd::Image clustered = f.render(nullptr);
            CHECK(passes() == 1);
            auto diff = rd::compareImages(tile, clustered, 1);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);
            // Liste d'un cluster : la directionnelle, puis les locales sans ombre ; les bits ne sortent pas de `readClusterLights`.
            for (std::uint32_t c = 0; c < (*fp)->settings().clusterCount(); c += 11)
            {
                auto list = (*fp)->readClusterLights(c);
                REQUIRE(list.has_value());
                REQUIRE_FALSE(list->empty());
                CHECK(list->front() == 0u);
                CHECK(std::ranges::is_sorted(*list));
                CHECK(list->back() < f.lights->lights().size());
            }
            rd::disableForwardPlus(*f.renderer);
            f.renderer->setHalfAreaLights(false);
            (void)f.render(nullptr);
            CHECK(passes() == 0);

            // Avec deux lumières de surface : 2 sur 4 et 8 sur 16 font le compte, 8 sur 17 non.
            f.lights->addLight(ceilingPanel());
            f.lights->addLight(rd::diskLight({.position = {-1.5f, 1.2f, -0.5f}, .radius = 0.4f, .intensity = 2.0f}));
            const rd::Image mixed = f.render(nullptr);
            f.renderer->setHalfAreaLights(true);
            f.renderer->setHalfAreaMinimum({.alone = 4, .localsAlone = 17});
            (void)f.render(nullptr);
            CHECK(passes() == 0);
            f.renderer->setHalfAreaMinimum({.alone = 4, .localsAlone = 16});
            const rd::Image inScene = f.render(nullptr);
            CHECK(passes() == 1);
            close(mixed, inScene);
            // G1471 : les bords à part, à partir de deux lumières de surface : la même image que calculés dans la scène, en forward+ aussi.
            f.renderer->setHalfAreaMinimum({.alone = 4, .localsAlone = 16, .edges = 3});
            (void)f.render(nullptr);
            CHECK(passes() == 1);
            CHECK(f.renderer->halfLightingTiles() == rd::halfTileBit(rd::kHalfAreaTile));
            f.renderer->setHalfAreaMinimum({.alone = 4, .localsAlone = 16, .edges = 2});
            edges = true;
            const rd::Image apart = f.render(nullptr);
            CHECK(passes() == 1);
            CHECK(f.renderer->halfLightingTiles() == (rd::halfTileBit(rd::kHalfAreaTile) | rd::halfTileBit(rd::kHalfEdgeTiles)));
            close(mixed, apart);
            diff = rd::compareImages(inScene, apart, 1);
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);
            fp = rd::enableForwardPlus(*f.renderer, *f.gpu.device, *f.library, *f.pipelines, shaderDir());
            REQUIRE(fp.has_value());
            f.renderer->setHalfAreaMinimum({.alone = 2, .localsAlone = 8, .edgesClustered = 2});
            diff = rd::compareImages(apart, f.render(nullptr), 1);
            CHECK(f.renderer->halfLightingTiles() == (rd::halfTileBit(rd::kHalfAreaTile) | rd::halfTileBit(rd::kHalfEdgeTiles)));
            REQUIRE(diff.has_value());
            CHECK(diff->outOfTolerance == 0);
            CHECK(passes() == 1);
            // Jamais à part en forward+, par défaut (tuile éteinte puis rallumée : sinon la passe reste encore un moment).
            f.renderer->setHalfAreaLights(false);
            (void)f.render(nullptr);
            f.renderer->setHalfAreaLights(true);
            f.renderer->setHalfAreaMinimum({.alone = 2, .localsAlone = 8, .edges = 2});
            (void)f.render(nullptr);
            CHECK(f.renderer->halfLightingTiles() == rd::halfTileBit(rd::kHalfAreaTile));
            rd::disableForwardPlus(*f.renderer);
            f.gpu.expectNoValidationErrors();
        }
    }
}
