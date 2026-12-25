// M10 bis L8 (REN-12b) : vernis (KHR_materials_clearcoat), tissu (KHR_materials_sheen, Charlie, albédo analytique) et parallax
// occlusion mapping. Références CPU de chaque lobe (intégrales numériques, valeurs fermées, conservation de l'énergie), mêmes
// fonctions exécutées sur le GPU (compute), sphères rendues par SceneRenderer comparées pixel à pixel à la même formule évaluée sur
// le CPU, plan incliné avec carte de hauteur (décalage d'UV attendu), budget de textures (A139 Q4), non-régression d'un matériau
// sans extension, import d'un glTF écrit à la main. Suites `renderer/materials-advanced` (sans GPU) et `.../gpu`.
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "rhi/gpu_fixture.hpp"
#include "support/result_support.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/assets/model.hpp>
#include <orosmo/assets/render_model.hpp>
#include <orosmo/assets/texture_cache.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/gpu_timer.hpp>
#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/mesh_builder.hpp>
#include <orosmo/renderer/pipeline_cache.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/renderer/shader_library.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rd = orosmo::renderer;
namespace as = orosmo::assets;

namespace
{

fs::path shaderDir() { return tests::repoRoot(__FILE__) / "shaders" / "rhi"; }
fs::path includeRoot() { return tests::repoRoot(__FILE__) / "shaders" / "include"; }

// ── Références CPU (double précision), mêmes formules que shaders/include/orosmo/pbr.glsl ─────────────────────────────────────
namespace ref
{
constexpr double kPi = 3.14159265358979323846;
using V3 = glm::dvec3;

double pow5(double x) { return x * x * x * x * x; }
double ggxD(double nh, double a)
{
    const double a2 = a * a;
    const double d = nh * nh * (a2 - 1.0) + 1.0;
    return a2 / (kPi * d * d);
}
double smithV(double nv, double nl, double a)
{
    const double a2 = a * a;
    const double gv = nl * std::sqrt(nv * nv * (1.0 - a2) + a2);
    const double gl = nv * std::sqrt(nl * nl * (1.0 - a2) + a2);
    return gv + gl > 0.0 ? 0.5 / (gv + gl) : 0.0;
}
double clearcoatFresnel(double nv) { return 0.04 + 0.96 * pow5(1.0 - std::clamp(nv, 0.0, 1.0)); }
// Lobe du vernis × nDotL, sans Fresnel (brdfClearcoat).
double clearcoatLobe(const V3 &n, const V3 &v, const V3 &l, double roughness)
{
    const double nl = glm::dot(n, l);
    if (nl <= 0.0)
        return 0.0;
    const V3 h = glm::normalize(v + l);
    const double a = std::max(roughness * roughness, 0.002);
    return ggxD(std::clamp(glm::dot(n, h), 0.0, 1.0), a) * smithV(std::max(glm::dot(n, v), 1e-4), nl, a) * nl;
}
// Base PBR (brdfGGX) × nDotL.
V3 baseBrdf(const V3 &n, const V3 &v, const V3 &l, const V3 &albedo, double metallic, double roughness)
{
    const double nl = glm::dot(n, l);
    if (nl <= 0.0)
        return V3(0.0);
    const V3 h = glm::normalize(v + l);
    const double nv = std::max(glm::dot(n, v), 1e-4);
    const double a = std::max(roughness * roughness, 0.002);
    const V3 f0 = glm::mix(V3(0.04), albedo, metallic);
    const V3 f = f0 + (V3(1.0) - f0) * pow5(1.0 - std::clamp(glm::dot(v, h), 0.0, 1.0));
    const V3 spec = f * (ggxD(std::clamp(glm::dot(n, h), 0.0, 1.0), a) * smithV(nv, nl, a));
    const V3 diffuse = (V3(1.0) - f) * albedo * (1.0 - metallic) / kPi;
    return (diffuse + spec) * nl;
}

constexpr double kSheenMinRoughness = 0.05;
double charlieD(double nh, double r)
{
    const double alpha = r * r;
    const double inv = 1.0 / alpha;
    return (2.0 + inv) * std::pow(std::max(1.0 - nh * nh, 0.0), 0.5 * inv) / (2.0 * kPi);
}
double lambdaFit(double x, double alpha)
{
    const double t = (1.0 - alpha) * (1.0 - alpha);
    const auto mix = [t](double a, double b) { return a + (b - a) * t; };
    return mix(21.5473, 25.3245) / (1.0 + mix(3.82987, 3.32435) * std::pow(x, mix(0.19823, 0.16801))) + mix(-1.97760, -1.27393) * x +
           mix(-4.32054, -4.85967);
}
double lambda(double c, double alpha)
{
    c = std::abs(c);
    return c < 0.5 ? std::exp(lambdaFit(c, alpha)) : std::exp(2.0 * lambdaFit(0.5, alpha) - lambdaFit(1.0 - c, alpha));
}
double charlieV(double nv, double nl, double r)
{
    const double alpha = r * r;
    return std::clamp(1.0 / ((1.0 + lambda(nv, alpha) + lambda(nl, alpha)) * (4.0 * nv * nl)), 0.0, 1.0);
}
// Lobe du tissu (couleur 1) × nDotL (brdfSheen).
double sheenLobe(const V3 &n, const V3 &v, const V3 &l, double roughness)
{
    const double nl = glm::dot(n, l);
    if (nl <= 0.0)
        return 0.0;
    const double r = std::clamp(roughness, kSheenMinRoughness, 1.0);
    const V3 h = glm::normalize(v + l);
    return charlieD(std::clamp(glm::dot(n, h), 0.0, 1.0), r) * charlieV(std::max(glm::dot(n, v), 1e-4), nl, r) * nl;
}
// Albédo analytique (sheenAlbedo de pbr.glsl, mêmes coefficients).
double sheenAlbedoFit(double mu, double roughness)
{
    const double r = std::clamp(roughness, kSheenMinRoughness, 1.0);
    const double r2 = r * r, ir = 1.0 / r, ir2 = ir * ir;
    const double c0 = -0.58438 - 0.2016 * r + 0.45972 * r2 + 0.14194 * ir - 0.0041406 * ir2;
    const double c1 = -5.3069 + 10.807 * r - 6.7402 * r2 - 0.53891 * ir + 0.0043467 * ir2;
    const double c2 = -1.1367 - 2.2408 * r + 2.6776 * r2 + 1.1036 * ir - 0.22366 * ir2;
    mu = std::clamp(mu, 0.0, 1.0);
    return std::exp(c0 + mu * (c1 + mu * c2));
}

V3 viewAt(double mu) { return V3(std::sqrt(std::max(1.0 - mu * mu, 0.0)), 0.0, mu); }

// ∫ lobe(l) dω sur l'hémisphère (n = +Z), grille régulière en (θ, φ) : pour les lobes larges (tissu, base diffuse).
double integrateUniform(const std::function<double(const V3 &)> &lobe, int n = 400)
{
    double sum = 0.0;
    const double dt = 0.5 * kPi / n, dp = 2.0 * kPi / (2 * n);
    for (int i = 0; i < n; ++i)
    {
        const double t = (i + 0.5) * dt;
        const double st = std::sin(t), ct = std::cos(t);
        for (int j = 0; j < 2 * n; ++j)
        {
            const double p = (j + 0.5) * dp;
            sum += lobe(V3(st * std::cos(p), st * std::sin(p), ct)) * st;
        }
    }
    return sum * dt * dp;
}

// ∫ lobe GGX dω par quadrature stratifiée qui suit la distribution des normales (h tiré de D(h) (n·h)) : exact pour un lobe étroit.
// Poids d'un échantillon : lobe(l) / pdf(l), pdf(l) = D (n·h) / (4 v·h).
double integrateGgx(const V3 &v, double roughness, const std::function<double(const V3 &)> &lobe, int n = 512)
{
    const double a = std::max(roughness * roughness, 0.002);
    double sum = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double u1 = (i + 0.5) / n;
        const double cosT = std::sqrt((1.0 - u1) / (1.0 + (a * a - 1.0) * u1));
        const double sinT = std::sqrt(std::max(1.0 - cosT * cosT, 0.0));
        for (int j = 0; j < n; ++j)
        {
            const double p = 2.0 * kPi * (j + 0.5) / n;
            const V3 h(sinT * std::cos(p), sinT * std::sin(p), cosT);
            const double vh = glm::dot(v, h);
            if (vh <= 0.0)
                continue;
            const V3 l = 2.0 * vh * h - v;
            if (l.z <= 0.0)
                continue;
            const double pdf = ggxD(cosT, a) * cosT / (4.0 * vh);
            sum += lobe(l) / pdf;
        }
    }
    return sum / (double(n) * n);
}

double sheenAlbedoIntegral(double mu, double r)
{
    const V3 n(0, 0, 1), v = viewAt(mu);
    return integrateUniform([&](const V3 &l) { return sheenLobe(n, v, l, r); });
}
double clearcoatAlbedoIntegral(double mu, double r)
{
    const V3 n(0, 0, 1), v = viewAt(mu);
    return integrateGgx(v, r, [&](const V3 &l) { return clearcoatLobe(n, v, l, r); });
}
} // namespace ref

// ── Scène de test : une sphère ou un plan PBR, une lumière directionnelle, sortie RGBA8 linéaire ────────────────────────────────
struct Scene
{
    Gpu gpu;
    std::uint32_t size;
    std::unique_ptr<rd::ShaderLibrary> library;
    std::unique_ptr<rd::PipelineCache> pipelines;
    std::unique_ptr<rd::SceneRenderer> renderer;
    std::shared_ptr<rd::PbrDefaults> defaults;
    std::optional<rd::LightManager> lights;
    rd::Camera camera;

    Scene(Backend backend, std::uint32_t side) : gpu(backend, {side, side}), size(side)
    {
        if (!gpu.device)
            return;
        library = std::make_unique<rd::ShaderLibrary>(*gpu.device);
        pipelines = std::make_unique<rd::PipelineCache>(*gpu.device);
        renderer = tests::valueOf(rd::SceneRenderer::create(*gpu.device, *library, *pipelines, {.shaderDirectory = shaderDir()}));
        renderer->setOutputResolution(static_cast<int>(side), static_cast<int>(side));
        defaults = tests::valueOf(rd::PbrDefaults::create(*gpu.device));
        lights.emplace(tests::valueOf(rd::LightManager::create(*gpu.device)));
        renderer->setLights(&*lights);
        camera.setAspect(side, side);
        camera.setFovDegrees(40.0f);
        camera.setNearPlane(0.1f);
        camera.setFarPlane(100.0f);
        camera.setPosition({0.0f, 0.0f, 0.0f});
        camera.setForward({0.0f, 0.0f, -1.0f});
    }
    ~Scene() { renderer.reset(); }

    std::shared_ptr<rd::PbrMaterial> material(rd::PbrMaterialDesc desc)
    {
        return tests::valueOf(rd::PbrMaterial::create(*gpu.device, std::move(desc), defaults));
    }

    // Rend les maillages ; pixels RGBA8 (ligne 0 = celle que readTexture rend en premier).
    std::vector<std::uint8_t> render(std::initializer_list<rd::Mesh *> meshes)
    {
        return renderWith(
            [&]
            {
                for (rd::Mesh *m : meshes)
                {
                    auto drawn = renderer->drawMesh(*m);
                    INFO((drawn ? std::string() : drawn.error().message));
                    REQUIRE(drawn.has_value());
                }
            });
    }
    std::vector<std::uint8_t> render(as::RenderModel &model)
    {
        return renderWith(
            [&]
            {
                auto drawn = model.draw(*renderer, camera);
                INFO((drawn ? std::string() : drawn.error().message));
                REQUIRE(drawn.has_value());
            });
    }
    std::vector<std::uint8_t> renderWith(const std::function<void()> &draw, rd::GpuTimer *timer = nullptr)
    {
        REQUIRE(lights->upload().has_value());
        const TextureHandle out = gpu.target(Format::kRGBA8Unorm, {size, size}, "output");
        gpu.run(
            [&](CommandEncoder &e)
            {
                if (timer != nullptr)
                {
                    timer->reset();
                    timer->begin(e);
                }
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                draw();
                REQUIRE(renderer->endFrame({out, Format::kRGBA8Unorm, {size, size}}).has_value());
                if (timer != nullptr)
                    timer->end(e);
            });
        TextureCopy c;
        c.size = {size, size, 1};
        auto data = gpu->readTexture(out, c);
        REQUIRE(data.has_value());
        std::vector<std::uint8_t> px(data->size());
        std::memcpy(px.data(), data->data(), data->size());
        (void)gpu->destroy(out);
        return px;
    }
};

// Rayon de la caméra (position à l'origine, regard -Z) vers le centre du pixel (x, y) ; la scène des tests est symétrique haut/bas.
glm::dvec3 rayThrough(const rd::Camera &camera, std::uint32_t size, std::uint32_t x, std::uint32_t y)
{
    const glm::dmat4 inv = glm::inverse(glm::dmat4(camera.projectionMatrix() * camera.viewMatrix()));
    const double nx = (x + 0.5) / size * 2.0 - 1.0, ny = (y + 0.5) / size * 2.0 - 1.0;
    glm::dvec4 a = inv * glm::dvec4(nx, ny, 1.0, 1.0); // reverse-Z : plan proche en 1
    glm::dvec4 b = inv * glm::dvec4(nx, ny, 0.5, 1.0);
    return glm::normalize(glm::dvec3(b) / b.w - glm::dvec3(a) / a.w);
}

struct SphereMaterial
{
    glm::dvec3 albedo{0.8, 0.1, 0.1};
    double metallic = 0.0, roughness = 0.7;
    double coat = 0.0, coatRoughness = 0.3;
    glm::dvec3 sheenColor{0.0};
    double sheenRoughness = 0.5;
    bool clearcoat = false, sheen = false;
};

// Couleur attendue (mesh_pbr.frag, sans IBL) : ambiante + une directionnelle ; base × part laissée par le tissu + tissu, le tout
// sous le vernis, + vernis.
glm::dvec3 shade(const SphereMaterial &m, const glm::dvec3 &n, const glm::dvec3 &v, const glm::dvec3 &l, double light, double ambient)
{
    const double roughness = std::clamp(m.roughness, 0.03, 1.0);
    glm::dvec3 color = ambient * m.albedo * (1.0 - m.metallic) + light * ref::kPi * ref::baseBrdf(n, v, l, m.albedo, m.metallic, roughness);
    if (m.sheen)
    {
        const double r = std::clamp(m.sheenRoughness, ref::kSheenMinRoughness, 1.0);
        const double e = ref::sheenAlbedoFit(std::max(glm::dot(n, v), 1e-4), r);
        const double scaling = std::clamp(1.0 - std::max({m.sheenColor.r, m.sheenColor.g, m.sheenColor.b}) * e, 0.0, 1.0);
        color = color * scaling + ambient * m.sheenColor * e + light * ref::kPi * m.sheenColor * ref::sheenLobe(n, v, l, r);
    }
    if (m.clearcoat)
    {
        const double c = m.coat * ref::clearcoatFresnel(std::max(glm::dot(n, v), 1e-4));
        color = color * (1.0 - c) + light * ref::kPi * c * ref::clearcoatLobe(n, v, l, std::clamp(m.coatRoughness, 0.03, 1.0));
    }
    return color;
}

rd::PbrMaterialDesc descOf(const SphereMaterial &m, const std::string &name)
{
    rd::PbrMaterialDesc d;
    d.name = name;
    d.params.baseColorFactor = glm::vec4(glm::vec3(m.albedo), 1.0f);
    d.params.metallic = float(m.metallic);
    d.params.roughness = float(m.roughness);
    d.clearcoat = m.clearcoat;
    d.params.clearcoat = float(m.coat);
    d.params.clearcoatRoughness = float(m.coatRoughness);
    d.sheen = m.sheen;
    d.params.sheenColor = glm::vec3(m.sheenColor);
    d.params.sheenRoughness = float(m.sheenRoughness);
    return d;
}

std::shared_ptr<rd::Texture> texture(Device &device, std::uint32_t width, std::uint32_t height, Format format,
                                     const std::vector<std::byte> &pixels, rd::FilterMode filter = rd::FilterMode::kLinearNoMipmaps,
                                     AddressMode address = AddressMode::kClampToEdge)
{
    rd::TextureInfo info;
    info.format = format;
    info.width = width;
    info.height = height;
    info.filter = filter;
    info.address = address;
    info.debugName = "test.texture";
    return std::make_shared<rd::Texture>(tests::valueOf(rd::Texture::create(device, info, pixels)));
}

// Texture RGBA32F de `width` × 1 : texel i = valeur(i) dans R (et G, B), alpha 1.
std::shared_ptr<rd::Texture> rampTexture(Device &device, std::uint32_t width, const std::function<float(std::uint32_t)> &value)
{
    std::vector<float> texels;
    for (std::uint32_t i = 0; i < width; ++i)
    {
        const float x = value(i);
        texels.insert(texels.end(), {x, x, x, 1.0f});
    }
    const auto *b = reinterpret_cast<const std::byte *>(texels.data());
    return texture(device, width, 1, Format::kRGBA32Float, std::vector<std::byte>(b, b + texels.size() * sizeof(float)));
}

std::shared_ptr<rd::Texture> solidTexture(Device &device, std::array<std::uint8_t, 4> rgba, Format format = Format::kRGBA8Unorm)
{
    std::vector<std::byte> px(4);
    for (int i = 0; i < 4; ++i)
        px[i] = std::byte(rgba[i]);
    return texture(device, 1, 1, format, px, rd::FilterMode::kNearest);
}

// Avertissements gardés qui contiennent `text`, répétitions comprises : un message identique à un autre récent est regroupé avec lui
// (Logger, kDuplicateSearchDepth) ; on compare donc deux totaux plutôt que les messages ajoutés depuis un numéro d'ordre.
std::size_t warningsContaining(const std::string &text)
{
    std::size_t count = 0;
    for (const auto &r : orosmo::core::Logger::RecordsSince(0))
        if (r.level == orosmo::core::LogLevel::L_WARNING && r.message.find(text) != std::string::npos)
            count += r.repetition;
    return count;
}

} // namespace

TEST_SUITE("renderer/materials-advanced")
{
    TEST_CASE("M10bis-L8 clearcoat (CPU reference): F0 0.04, the lobe reflects at most what it receives, a white base under it stays <= 1")
    {
        CHECK(ref::clearcoatFresnel(1.0) == doctest::Approx(0.04));
        CHECK(ref::clearcoatFresnel(0.0) == doctest::Approx(1.0));
        CHECK(ref::clearcoatFresnel(0.5) == doctest::Approx(0.04 + 0.96 / 32.0));
        // Pic du lobe à incidence normale : D(1) V(1, 1) = 1 / (π α²) × 1/4.
        const ref::V3 z(0, 0, 1);
        CHECK(ref::clearcoatLobe(z, z, z, 0.5) == doctest::Approx(1.0 / (ref::kPi * 0.0625) * 0.25));
        double worst = 0.0, lowest = 1.0;
        for (const double r : {0.05, 0.1, 0.3, 0.6, 1.0})
        {
            for (const double mu : {0.05, 0.2, 0.5, 0.8, 1.0})
            {
                const double e = ref::clearcoatAlbedoIntegral(mu, r);
                worst = std::max(worst, e);
                lowest = std::min(lowest, e);
                CHECK(e <= 1.0 + 2e-3);
                // glTF : base × (1 - c F) + c F × lobe ; base blanche lambertienne (albédo 1) : total ≤ 1.
                for (const double c : {0.25, 1.0})
                {
                    const double f = c * ref::clearcoatFresnel(mu);
                    CHECK((1.0 - f) + f * e <= 1.0 + 2e-3);
                }
            }
        }
        MESSAGE("clearcoat lobe directional albedo (no Fresnel): ", lowest, " .. ", worst);
        CHECK(worst > 0.95); // un vernis lisse renvoie presque tout ce que le Fresnel lui donne
    }

    TEST_CASE("M10bis-L8 sheen (CPU reference): Charlie D is normalised, V stays in [0, 1], the analytic albedo matches the integral")
    {
        for (const double r : {0.1, 0.3, 0.6, 1.0})
        {
            // ∫ D(h) (n · h) dω_h = 1
            const int n = 4000;
            double sum = 0.0;
            for (int i = 0; i < n; ++i)
            {
                const double t = (i + 0.5) / n * 0.5 * ref::kPi;
                sum += ref::charlieD(std::cos(t), r) * std::cos(t) * std::sin(t);
            }
            CHECK(sum * (0.5 * ref::kPi / n) * 2.0 * ref::kPi == doctest::Approx(1.0).epsilon(1e-3));
            for (const double a : {0.01, 0.3, 0.7, 1.0})
                for (const double b : {0.01, 0.3, 0.7, 1.0})
                {
                    const double v = ref::charlieV(a, b, r);
                    CHECK((v >= 0.0 && v <= 1.0));
                }
        }
        double maxError = 0.0, maxErrorAbove01 = 0.0;
        for (int i = 1; i <= 10; ++i)
        {
            const double r = 0.1 * i;
            for (const double mu : {0.05, 0.1, 0.25, 0.5, 0.75, 1.0})
            {
                const double integral = ref::sheenAlbedoIntegral(mu, r);
                const double fit = ref::sheenAlbedoFit(mu, r);
                const double error = std::abs(fit - integral);
                INFO("r = ", r, ", mu = ", mu, ": integral ", integral, ", fit ", fit);
                CHECK(error <= 0.04);
                maxError = std::max(maxError, error);
                if (mu >= 0.1)
                    maxErrorAbove01 = std::max(maxErrorAbove01, error);
                // Base blanche lambertienne sous le tissu blanc : (1 - E) + ∫ tissu ≤ 1 à l'erreur de l'ajustement près.
                CHECK((1.0 - std::min(fit, 1.0)) + integral <= 1.0 + 0.04);
            }
        }
        MESSAGE("sheen albedo fit: max |fit - integral| = ", maxError, " (", maxErrorAbove01, " for n.v >= 0.1)");
        CHECK(maxErrorAbove01 <= 0.03);
        // Valeurs connues : le tissu rugueux renvoie plus en vue rasante qu'en face.
        CHECK(ref::sheenAlbedoFit(0.1, 0.5) > ref::sheenAlbedoFit(1.0, 0.5));
    }

    TEST_CASE("M10bis-L8 texture budget (A139 Q4): 12 textures for the fullest material before, extensions counted, removed in order")
    {
        using namespace rd;
        const std::vector<Define> lit = {{"OROSMO_IBL", "1"}, {"OROSMO_GI", "1"}, {"OROSMO_LIGHTMAP", "1"}};
        const std::uint32_t full =
            kPbrBaseColorMap | kPbrMetallicRoughnessMap | kPbrNormalMap | kPbrOcclusionMap | kPbrEmissiveMap | kPbrShadows;
        CHECK(pbrSampledTextureCount(0) == 5); // les cinq cartes de base sont toujours déclarées (neutres si absentes)
        CHECK(pbrSampledTextureCount(full) == 7);
        CHECK(pbrSampledTextureCount(full, lit) == 12); // PBR complet d'avant le lot : 5 + ombres 2 + IBL 2 + grille 2 + lightmap 1
        const std::uint32_t coat = kPbrClearcoat | kPbrClearcoatMap | kPbrClearcoatRoughnessMap | kPbrClearcoatNormalMap;
        const std::uint32_t sheen = kPbrSheen | kPbrSheenColorMap | kPbrSheenRoughnessMap;
        const std::uint32_t everything = full | coat | sheen | kPbrParallax;
        CHECK(pbrSampledTextureCount(everything, lit) == 18);
        // Canaux partagés comme glTF (rugosité du vernis dans G de sa carte, du tissu dans A de sa couleur) : 16 = minimum d'OpenGL 4.3.
        const std::uint32_t packed =
            (everything & ~(kPbrClearcoatRoughnessMap | kPbrSheenRoughnessMap)) | kPbrClearcoatRoughnessPacked | kPbrSheenRoughnessPacked;
        CHECK(pbrSampledTextureCount(packed, lit) == 16);
        // Une carte sans son extension n'est pas comptée (la variante ne la déclare pas).
        CHECK(pbrSampledTextureCount(kPbrClearcoatMap | kPbrSheenColorMap) == 5);

        SUBCASE("within the limit: nothing removed")
        {
            const PbrTextureFit fit = fitPbrTextureLimit(packed, lit, 16);
            CHECK(fit.fits);
            CHECK(fit.removed == 0u);
            CHECK(fit.features == packed);
        }
        SUBCASE("one over: the clearcoat normal map goes first")
        {
            const PbrTextureFit fit = fitPbrTextureLimit(everything, lit, 17);
            CHECK(fit.fits);
            CHECK(fit.removed == kPbrClearcoatNormalMap);
            CHECK(fit.textures == 17);
            CHECK((fit.features & kPbrClearcoatNormalMap) == 0u);
            CHECK((fit.features & kPbrParallax) != 0u);
        }
        SUBCASE("two over: then the parallax")
        {
            const PbrTextureFit fit = fitPbrTextureLimit(everything, lit, 16);
            CHECK(fit.fits);
            CHECK(fit.removed == (kPbrClearcoatNormalMap | kPbrParallax));
            CHECK(fit.textures == 16);
            CHECK((fit.features & (kPbrClearcoat | kPbrSheen | kPbrSheenColorMap)) == (kPbrClearcoat | kPbrSheen | kPbrSheenColorMap));
        }
        SUBCASE("still over after both: reported, nothing else removed")
        {
            const PbrTextureFit fit = fitPbrTextureLimit(everything, lit, 14);
            CHECK_FALSE(fit.fits);
            CHECK(fit.removed == (kPbrClearcoatNormalMap | kPbrParallax));
            CHECK(fit.textures == 16);
        }
        SUBCASE("a material without the extensions is never touched; limit 0 means unknown (no limit)")
        {
            CHECK(fitPbrTextureLimit(full, lit, 12).features == full);
            CHECK(fitPbrTextureLimit(everything, lit, 0).removed == 0u);
        }
    }

    TEST_CASE("M10bis-L8 a material without the extensions keeps the variant bits, defines and parameter block of before")
    {
        using namespace rd;
        // Bits et noms d'avant le lot (M10 bis L3) : inchangés.
        CHECK(kPbrBaseColorMap == 1u);
        CHECK(kPbrShadows == (1u << 9));
        const std::vector<std::string> before = {"OROSMO_PBR_BASE_COLOR_MAP", "OROSMO_PBR_METALLIC_ROUGHNESS_MAP",
                                                 "OROSMO_PBR_NORMAL_MAP",     "OROSMO_PBR_OCCLUSION_MAP",
                                                 "OROSMO_PBR_EMISSIVE_MAP",   "OROSMO_PBR_ALPHA_MASK",
                                                 "OROSMO_PBR_ALPHA_BLEND",    "OROSMO_PBR_DOUBLE_SIDED",
                                                 "OROSMO_PBR_UNLIT",          "OROSMO_SHADOWS"};
        const std::vector<Define> defines = pbrDefines((1u << 10) - 1u);
        REQUIRE(defines.size() == before.size());
        for (std::size_t i = 0; i < before.size(); ++i)
            CHECK(defines[i].first == before[i]);
        PbrMaterialDesc plain;
        plain.doubleSided = true;
        CHECK(plain.features() == kPbrDoubleSided);
        // Extensions données mais coupées (`clearcoat`, `sheen` faux, pas de carte de hauteur) : même variante.
        plain.params.clearcoat = 1.0f;
        plain.params.sheenColor = glm::vec3(1.0f);
        CHECK(plain.features() == kPbrDoubleSided);
        // Sans éclairage (KHR_materials_unlit) : ni vernis ni tissu.
        PbrMaterialDesc unlit;
        unlit.unlit = true;
        unlit.clearcoat = true;
        unlit.sheen = true;
        CHECK(unlit.features() == kPbrUnlit);
        PbrMaterialDesc coated;
        coated.clearcoat = true;
        coated.sheen = true;
        CHECK(coated.features() == (kPbrClearcoat | kPbrSheen));
    }
}

TEST_SUITE("renderer/materials-advanced/gpu")
{
    TEST_CASE("M10bis-L8 GLSL clearcoat, sheen and parallax functions match their CPU references")
    {
        const char *cs = R"(#version 450
#include "orosmo/pbr.glsl"
#include "orosmo/parallax.glsl"
layout(local_size_x = 1) in;
layout(set = 0, binding = 1, std430) buffer Out { float o[]; };
layout(set = 0, binding = 2) uniform sampler2D flatDeep;   // hauteur 0 partout
layout(set = 0, binding = 3) uniform sampler2D flatMiddle; // hauteur 0,5
layout(set = 0, binding = 4) uniform sampler2D ramp;       // hauteur = u
layout(set = 0, binding = 5) uniform sampler2D below;      // hauteur -1 (carte flottante hors bornes)
layout(set = 0, binding = 6) uniform sampler2D above;      // hauteur 2
void put(int i, float v) { o[i] = v; }
void putPom(int i, sampler2D map, vec2 uv, vec3 viewTs, float scale, int minSteps, int maxSteps)
{
    int layers;
    int steps;
    vec2 r = parallaxOcclusionUv(map, uv, viewTs, scale, minSteps, maxSteps, vec2(0.0), vec2(0.0), layers, steps);
    o[i] = r.x; o[i + 1] = r.y; o[i + 2] = float(layers); o[i + 3] = float(steps);
}
void main()
{
    vec3 n = vec3(0.0, 0.0, 1.0);
    vec3 v = normalize(vec3(0.3, 0.2, 0.9));
    vec3 l = normalize(vec3(-0.5, 0.1, 0.6));
    put(0, clearcoatFresnel(1.0));
    put(1, clearcoatFresnel(0.0));
    put(2, clearcoatFresnel(0.5));
    put(3, brdfClearcoat(n, v, l, 0.3));
    put(4, brdfClearcoat(n, v, vec3(0.0, 0.0, -1.0), 0.3));
    put(5, distributionCharlie(0.6, 0.5));
    put(6, visibilityCharlie(0.4, 0.7, 0.5));
    put(7, brdfSheen(n, v, l, vec3(1.0), 0.5).x);
    put(8, brdfSheen(n, v, l, vec3(1.0), 0.0).x); // rugosité bornée à kSheenMinRoughness
    put(9, sheenAlbedo(0.1, 0.5));
    put(10, sheenAlbedo(0.9, 0.2));
    put(11, sheenAlbedo(0.5, 1.0));
    put(12, sheenAlbedoScaling(vec3(0.5, 0.8, 0.2), 0.5, 0.5));
    vec3 tilted = normalize(vec3(0.6, -0.3, 0.74));
    putPom(16, flatDeep, vec2(0.5, 0.5), tilted, 0.1, 8, 32);
    putPom(20, flatMiddle, vec2(0.5, 0.5), tilted, 0.1, 8, 32);
    putPom(24, ramp, vec2(0.4, 0.5), normalize(vec3(0.5, 0.0, 0.8)), 0.2, 8, 32);
    putPom(28, flatDeep, vec2(0.5, 0.5), vec3(0.0, 0.0, 1.0), 0.1, 8, 32); // de face : minSteps
    putPom(32, flatDeep, vec2(0.5, 0.5), normalize(vec3(1.0, 0.0, 0.05)), 0.01, 8, 32); // rasant : près de maxSteps
    putPom(36, flatDeep, vec2(0.5, 0.5), vec3(0.6, 0.0, -0.8), 0.1, 8, 32); // par-dessous : inchangé
    putPom(40, flatDeep, vec2(0.5, 0.5), tilted, 0.0, 8, 32); // profondeur nulle : inchangé
    putPom(44, below, vec2(0.5, 0.5), tilted, 0.1, 8, 32);    // hors bornes : comme le fond, jamais au-delà
    putPom(48, above, vec2(0.5, 0.5), tilted, 0.1, 8, 32);    // hors bornes : comme la surface
}
)";
        FOR_EACH_BACKEND(backend)
        {
            Gpu gpu(backend);
            REQUIRE(gpu.device);
            CompileOptions options;
            options.name = "materials-advanced";
            options.includeResolver = fileIncludeResolver({includeRoot()});
            auto shader = createShaderFromGlsl(*gpu.device, ShaderStage::kCompute, cs, options);
            INFO((shader ? std::string() : shader.error().message));
            REQUIRE(shader.has_value());
            auto pipe = gpu->createComputePipeline({.compute = *shader});
            REQUIRE(pipe.has_value());
            const auto deep = rampTexture(*gpu.device, 4, [](std::uint32_t) { return 0.0f; });
            const auto middle = rampTexture(*gpu.device, 4, [](std::uint32_t) { return 0.5f; });
            constexpr std::uint32_t kRamp = 256;
            const auto ramp = rampTexture(*gpu.device, kRamp, [](std::uint32_t i) { return (float(i) + 0.5f) / float(kRamp); });
            const auto below = rampTexture(*gpu.device, 4, [](std::uint32_t) { return -1.0f; });
            const auto above = rampTexture(*gpu.device, 4, [](std::uint32_t) { return 2.0f; });
            const BufferHandle out = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, 64 * 4);
            BindGroupDesc g;
            g.entries = {{.binding = 1, .type = BindingType::kStorageBuffer, .buffer = out},
                         {.binding = 2, .type = BindingType::kSampledTexture, .texture = deep->handle(), .sampler = deep->sampler()},
                         {.binding = 3, .type = BindingType::kSampledTexture, .texture = middle->handle(), .sampler = middle->sampler()},
                         {.binding = 4, .type = BindingType::kSampledTexture, .texture = ramp->handle(), .sampler = ramp->sampler()},
                         {.binding = 5, .type = BindingType::kSampledTexture, .texture = below->handle(), .sampler = below->sampler()},
                         {.binding = 6, .type = BindingType::kSampledTexture, .texture = above->handle(), .sampler = above->sampler()}};
            auto group = gpu->createBindGroup(g);
            REQUIRE(group.has_value());
            gpu.run(
                [&](CommandEncoder &e)
                {
                    e.bindComputePipeline(*pipe);
                    e.setBindGroup(0, *group);
                    e.dispatch(1, 1, 1);
                });
            auto data = gpu->readBuffer(out, 0, 64 * 4);
            REQUIRE(data.has_value());
            float o[64];
            std::memcpy(o, data->data(), sizeof o);
            const auto approx = [](double x, double eps = 1e-4) { return doctest::Approx(x).epsilon(eps).scale(1.0); };

            const ref::V3 n(0, 0, 1), v = glm::normalize(ref::V3(0.3, 0.2, 0.9)), l = glm::normalize(ref::V3(-0.5, 0.1, 0.6));
            CHECK(o[0] == approx(0.04));
            CHECK(o[1] == approx(1.0));
            CHECK(o[2] == approx(ref::clearcoatFresnel(0.5)));
            CHECK(o[3] == approx(ref::clearcoatLobe(n, v, l, 0.3), 1e-3));
            CHECK(o[4] == 0.0f);
            CHECK(o[5] == approx(ref::charlieD(0.6, 0.5), 1e-3));
            CHECK(o[6] == approx(ref::charlieV(0.4, 0.7, 0.5), 1e-3));
            CHECK(o[7] == approx(ref::sheenLobe(n, v, l, 0.5), 1e-3));
            CHECK(o[8] == approx(ref::sheenLobe(n, v, l, ref::kSheenMinRoughness), 1e-3));
            CHECK(o[9] == approx(ref::sheenAlbedoFit(0.1, 0.5), 1e-3));
            CHECK(o[10] == approx(ref::sheenAlbedoFit(0.9, 0.2), 1e-3));
            CHECK(o[11] == approx(ref::sheenAlbedoFit(0.5, 1.0), 1e-3));
            CHECK(o[12] == approx(1.0 - 0.8 * ref::sheenAlbedoFit(0.5, 0.5), 1e-3));

            // POM, relief plat : décalage exact (sécante) = -viewTs.xy / viewTs.z × profondeur × (1 - hauteur).
            const glm::dvec3 tilted = glm::normalize(glm::dvec3(0.6, -0.3, 0.74));
            const glm::dvec2 shift = -glm::dvec2(tilted) / tilted.z * 0.1;
            CHECK(o[16] == approx(0.5 + shift.x, 1e-4));
            CHECK(o[17] == approx(0.5 + shift.y, 1e-4));
            CHECK(o[20] == approx(0.5 + 0.5 * shift.x, 1e-4));
            CHECK(o[21] == approx(0.5 + 0.5 * shift.y, 1e-4));
            // Relief incliné h(u) = u : le rayon u(t) = u0 + t Δ croise la profondeur 1 - u en t = (1 - u0) / (1 + Δ).
            {
                const glm::dvec3 view = glm::normalize(glm::dvec3(0.5, 0.0, 0.8));
                const double delta = -view.x / view.z * 0.2;
                const double t = (1.0 - 0.4) / (1.0 + delta);
                CHECK(o[24] == approx(0.4 + t * delta, 2e-3));
                CHECK(o[25] == approx(0.5, 1e-5));
            }
            // Couches : de face minSteps, rasant ≈ maxSteps (arrondi de mix(32, 8, z)) ; relief au fond : une lecture par couche.
            CHECK(o[30] == 8.0f);
            CHECK(o[31] == 8.0f);
            const double grazingZ = glm::normalize(glm::dvec3(1.0, 0.0, 0.05)).z;
            CHECK(o[34] == float(std::floor(32.0 + (8.0 - 32.0) * grazingZ + 0.5)));
            CHECK(o[34] >= 31.0f);
            CHECK(o[35] == o[34]);
            CHECK(o[36] == 0.5f); // par-dessous : UV inchangées, aucune couche
            CHECK(o[37] == 0.5f);
            CHECK(o[38] == 0.0f);
            CHECK(o[40] == 0.5f); // profondeur nulle
            CHECK(o[41] == 0.5f);
            // Hauteurs hors de [0, 1] (revue CodeRabbit de #132) : bornées ; le décalage ne dépasse pas le décalage maximal (le fond).
            CHECK(o[44] == approx(0.5 + shift.x, 1e-4));
            CHECK(o[45] == approx(0.5 + shift.y, 1e-4));
            CHECK(glm::length(glm::dvec2(o[44], o[45]) - glm::dvec2(0.5)) <= glm::length(shift) + 1e-5);
            CHECK(o[48] == 0.5f);
            CHECK(o[49] == 0.5f);
            CHECK(o[51] == 0.0f); // aucune lecture dans la boucle : le rayon part de la surface
            gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L8 spheres with clearcoat and with sheen are drawn as the CPU reference shades them (OpenGL and Vulkan)")
    {
        constexpr std::uint32_t kSize = 96;
        const glm::dvec3 center(0.0, 0.0, -3.0);
        const glm::dvec3 toLight = glm::normalize(glm::dvec3(1.0, 0.0, 1.0));
        constexpr double kLight = 0.8, kAmbient = 0.08;
        struct Case
        {
            const char *name;
            SphereMaterial material;
        };
        std::vector<Case> cases;
        cases.push_back({"base", {}});
        SphereMaterial coated;
        coated.clearcoat = true;
        coated.coat = 1.0;
        coated.coatRoughness = 0.25;
        cases.push_back({"clearcoat", coated});
        SphereMaterial halfCoat = coated;
        halfCoat.coat = 0.5;
        halfCoat.coatRoughness = 0.6;
        halfCoat.metallic = 1.0;
        halfCoat.albedo = {0.9, 0.6, 0.2};
        cases.push_back({"clearcoat-on-metal", halfCoat});
        SphereMaterial velvet;
        velvet.albedo = {0.05, 0.05, 0.3};
        velvet.roughness = 0.9;
        velvet.sheen = true;
        velvet.sheenColor = {0.9, 0.4, 0.4};
        velvet.sheenRoughness = 0.5;
        cases.push_back({"sheen", velvet});
        SphereMaterial both = velvet;
        both.clearcoat = true;
        both.coat = 0.7;
        both.coatRoughness = 0.2;
        both.sheenRoughness = 0.3;
        cases.push_back({"sheen-under-clearcoat", both});

        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend, kSize);
            REQUIRE(scene.gpu.device);
            scene.lights->addLight(rd::directionalLight(glm::vec3(toLight), {1, 1, 1}, float(kLight)));
            scene.lights->setAmbientLight({1, 1, 1}, float(kAmbient));
            rd::MeshBuilder builder(rd::MeshLayout::kPbr);
            builder.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), glm::vec3(center), 96, 192);
            std::vector<std::uint8_t> basePixels;
            for (const Case &c : cases)
            {
                CAPTURE(c.name);
                rd::Mesh mesh = tests::valueOf(builder.create(*scene.gpu.device));
                mesh.setMaterial(scene.material(descOf(c.material, c.name)));
                const std::vector<std::uint8_t> px = scene.render({&mesh});
                double sum = 0.0, worst = 0.0;
                int count = 0;
                for (std::uint32_t y = 0; y < kSize; ++y)
                {
                    for (std::uint32_t x = 0; x < kSize; ++x)
                    {
                        const glm::dvec3 d = rayThrough(scene.camera, kSize, x, y);
                        // Rayon depuis l'origine : |t d - c|² = 1.
                        const double b = glm::dot(d, center), disc = b * b - (glm::dot(center, center) - 1.0);
                        if (disc <= 0.0)
                            continue;
                        const glm::dvec3 p = d * (b - std::sqrt(disc));
                        const glm::dvec3 nrm = glm::normalize(p - center), view = -d;
                        if (glm::dot(nrm, view) < 0.3)
                            continue; // bord : la facette et la normale interpolée s'écartent de la sphère
                        const glm::dvec3 expected = glm::clamp(shade(c.material, nrm, view, toLight, kLight, kAmbient), 0.0, 1.0);
                        for (int k = 0; k < 3; ++k)
                        {
                            const double got = px[(y * kSize + x) * 4 + k] / 255.0;
                            const double e = std::abs(got - expected[k]);
                            sum += e;
                            worst = std::max(worst, e);
                            ++count;
                        }
                    }
                }
                REQUIRE(count > 3000);
                MESSAGE(std::string(tests::backendName(backend)), " ", std::string(c.name), ": mean |GPU - CPU| = ", sum / count * 255.0,
                        "/255, max ", worst * 255.0, "/255 over ", count / 3, " pixels");
                CHECK(sum / count <= 1.5 / 255.0);
                CHECK(worst <= 10.0 / 255.0);
                if (std::string(c.name) == "base")
                    basePixels = px;
                else
                    CHECK(px != basePixels); // l'extension change l'image
            }
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE(
        "M10bis-L8 parallax: an inclined view of a plane shifts its UV as the CPU reference; depth 0 gives the image without parallax")
    {
        constexpr std::uint32_t kSize = 64, kTex = 256;
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend, kSize);
            REQUIRE(scene.gpu.device);
            scene.camera.setFovDegrees(60.0f);
            scene.camera.setPosition({0.3f, 1.4f, 1.3f});
            scene.camera.lookAt({0.0f, 0.0f, 0.0f});
            // Couleur de base sans éclairage, linéaire : R = u, G = v (texel i : i / 255).
            std::vector<std::byte> uvTexels(kTex * kTex * 4);
            for (std::uint32_t y = 0; y < kTex; ++y)
                for (std::uint32_t x = 0; x < kTex; ++x)
                {
                    std::byte *t = &uvTexels[(y * kTex + x) * 4];
                    t[0] = std::byte(x);
                    t[1] = std::byte(y);
                    t[2] = std::byte(0);
                    t[3] = std::byte(255);
                }
            const auto uvMap = texture(*scene.gpu.device, kTex, kTex, Format::kRGBA8Unorm, uvTexels, rd::FilterMode::kNearest);
            const auto deep = rampTexture(*scene.gpu.device, 4, [](std::uint32_t) { return 0.0f; }); // tout au fond : décalage maximal
            rd::MeshBuilder builder(rd::MeshLayout::kPbr);
            builder.addPlane({2.0f, 2.0f}); // normale +Y ; u = (x + 1) / 2, v = (z + 1) / 2 : tangente +X, bitangente +Z
            const auto draw = [&](std::shared_ptr<rd::Texture> height, float scale)
            {
                rd::PbrMaterialDesc d;
                d.name = "plane";
                d.unlit = true;
                d.maps[std::size_t(rd::PbrMap::kBaseColor)] = uvMap;
                d.maps[std::size_t(rd::PbrMap::kHeight)] = std::move(height);
                d.params.heightScale = scale;
                d.params.parallaxMinSteps = 4;
                d.params.parallaxMaxSteps = 16;
                rd::Mesh mesh = tests::valueOf(builder.create(*scene.gpu.device));
                const auto material = scene.material(d);
                CHECK(((material->features() & rd::kPbrParallax) != 0) == (d.maps[std::size_t(rd::PbrMap::kHeight)] != nullptr));
                mesh.setMaterial(material);
                return scene.render({&mesh});
            };
            const std::vector<std::uint8_t> flat = draw(nullptr, 0.0f);
            const std::vector<std::uint8_t> zeroDepth = draw(deep, 0.0f);
            CHECK(zeroDepth == flat); // variante parallaxe de profondeur nulle : mêmes octets
            constexpr float kScale = 0.08f;
            const std::vector<std::uint8_t> shifted = draw(deep, kScale);

            // Convention des lignes lues : celle où l'image sans parallaxe colle aux UV calculées sur le CPU.
            const glm::dvec3 eye(scene.camera.position());
            const auto uvAt = [&](std::uint32_t x, std::uint32_t y, bool flipY, glm::dvec2 &uv, glm::dvec3 &point)
            {
                const glm::dvec3 d = rayThrough(scene.camera, kSize, x, flipY ? kSize - 1 - y : y);
                if (d.y >= -1e-6)
                    return false;
                point = eye + d * (-eye.y / d.y);
                uv = glm::dvec2((point.x + 1.0) * 0.5, (point.z + 1.0) * 0.5);
                return uv.x > 0.05 && uv.x < 0.95 && uv.y > 0.05 && uv.y < 0.95;
            };
            const auto error = [&](const std::vector<std::uint8_t> &px, bool flipY, bool parallax, int &count)
            {
                double worst = 0.0;
                count = 0;
                for (std::uint32_t y = 0; y < kSize; ++y)
                    for (std::uint32_t x = 0; x < kSize; ++x)
                    {
                        glm::dvec2 uv;
                        glm::dvec3 p;
                        if (!uvAt(x, y, flipY, uv, p))
                            continue;
                        if (parallax)
                        {
                            const glm::dvec3 v = glm::normalize(eye - p); // espace tangent : (x, z, y)
                            uv += -glm::dvec2(v.x, v.z) / std::max(v.y, 0.05) * double(kScale);
                            if (uv.x < 0.02 || uv.x > 0.98 || uv.y < 0.02 || uv.y > 0.98)
                                continue;
                        }
                        const std::uint8_t *c = &px[(y * kSize + x) * 4];
                        // Texel le plus proche : u ∈ [i/256, (i+1)/256[ donne i ; écart en texels.
                        worst = std::max(
                            {worst, std::abs(double(c[0]) - std::floor(uv.x * kTex)), std::abs(double(c[1]) - std::floor(uv.y * kTex))});
                        ++count;
                    }
                return worst;
            };
            int countUp = 0, countDown = 0;
            const bool flipY = error(flat, true, false, countDown) < error(flat, false, false, countUp);
            int count = 0;
            const double flatError = error(flat, flipY, false, count);
            MESSAGE(std::string(tests::backendName(backend)), ": plane without parallax, max |texel - CPU| = ", flatError, " over ", count,
                    " pixels");
            CHECK(flatError <= 1.0);
            const double parallaxError = error(shifted, flipY, true, count);
            MESSAGE(std::string(tests::backendName(backend)), ": parallax (depth 0.08, height 0) max |texel - CPU| = ", parallaxError,
                    " over ", count, " pixels");
            CHECK(count > 500);
            CHECK(parallaxError <= 1.0);
            CHECK(shifted != flat);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L8 texture limit simulated (A139 Q4): the program leaves out the clearcoat normal, then the parallax, warns once")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend, 32);
            REQUIRE(scene.gpu.device);
            const std::uint32_t deviceLimit = scene.gpu->capabilities().maxSampledTexturesPerStage;
            MESSAGE(std::string(tests::backendName(backend)), ": maxSampledTexturesPerStage = ", deviceLimit);
            CHECK(deviceLimit >= 16); // minimum d'OpenGL 4.3 (GL_MAX_TEXTURE_IMAGE_UNITS) ; Vulkan : maxPerStageDescriptorSampledImages
            scene.lights->addLight(rd::directionalLight({0.3f, 0.2f, 1.0f}, {1, 1, 1}, 1.0f));
            auto &device = *scene.gpu.device;
            const auto gray = solidTexture(device, {200, 180, 160, 255});
            const auto bump = solidTexture(device, {150, 128, 230, 255});
            const auto rough = solidTexture(device, {255, 120, 255, 200});
            const auto deep = rampTexture(device, 4, [](std::uint32_t) { return 0.3f; });
            rd::PbrMaterialDesc d =
                descOf(SphereMaterial{.coat = 1.0, .coatRoughness = 0.3, .sheenColor = {0.5, 0.5, 0.5}, .clearcoat = true, .sheen = true},
                       "everything");
            d.maps[std::size_t(rd::PbrMap::kClearcoat)] = gray;
            d.maps[std::size_t(rd::PbrMap::kClearcoatRoughness)] = rough; // textures différentes : deux liaisons
            d.maps[std::size_t(rd::PbrMap::kClearcoatNormal)] = bump;
            d.maps[std::size_t(rd::PbrMap::kSheenColor)] = gray;
            d.maps[std::size_t(rd::PbrMap::kSheenRoughness)] = rough;
            d.maps[std::size_t(rd::PbrMap::kHeight)] = deep;
            const auto full = scene.material(d);
            CHECK(rd::pbrSampledTextureCount(full->features()) == 11); // 5 de base + 6
            rd::PbrMaterialDesc noNormal = d;
            noNormal.maps[std::size_t(rd::PbrMap::kClearcoatNormal)] = nullptr;
            rd::PbrMaterialDesc neither = noNormal;
            neither.maps[std::size_t(rd::PbrMap::kHeight)] = nullptr;
            rd::MeshBuilder builder(rd::MeshLayout::kPbr);
            builder.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), {0.0f, 0.0f, -3.0f}, 32, 64);
            // Programme imposé (même chemin, mêmes définitions pour tous) : celui d'un cache à la limite du périphérique, ou d'un cache
            // à la limite réduite.
            rd::PbrShaderCache unlimited(*scene.library, shaderDir());
            const auto renderWith = [&](rd::PbrShaderCache &cache, const std::shared_ptr<rd::PbrMaterial> &material)
            {
                rd::Mesh mesh = tests::valueOf(builder.create(device));
                mesh.setMaterial(material);
                mesh.setProgram(tests::valueOf(cache.program(material->features())));
                return scene.render({&mesh});
            };
            const auto withoutNormal = renderWith(unlimited, scene.material(noNormal));
            const auto withoutEither = renderWith(unlimited, scene.material(neither));
            for (const auto &[limit, expected, removed] :
                 {std::tuple{10u, &withoutNormal, "clearcoat normal map"}, std::tuple{9u, &withoutEither, "parallax"}})
            {
                CAPTURE(limit);
                rd::PbrShaderCache cache(*scene.library, shaderDir());
                CHECK(cache.sampledTextureLimit() == deviceLimit);
                cache.setSampledTextureLimit(limit);
                const std::size_t limitWarnings = warningsContaining("maxSampledTexturesPerStage");
                const std::size_t removedWarnings = warningsContaining(removed);
                const auto px = renderWith(cache, full);
                (void)renderWith(cache, full);
                CHECK(px == *expected); // même image que le matériau sans ces cartes
                CHECK(warningsContaining("maxSampledTexturesPerStage") == limitWarnings + 1);
                CHECK(warningsContaining(removed) == removedWarnings + 1);
            }
            // À la limite du périphérique, rien n'est retiré : l'image change avec la normale du vernis et la parallaxe.
            CHECK(renderWith(unlimited, full) != withoutNormal);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L8 no regression: without the extensions (or with them off) the image is the same, byte for byte")
    {
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend, 48);
            REQUIRE(scene.gpu.device);
            scene.lights->addLight(rd::directionalLight({0.5f, 0.3f, 1.0f}, {1, 1, 1}, 0.9f));
            scene.lights->setAmbientLight({1, 1, 1}, 0.1f);
            rd::MeshBuilder builder(rd::MeshLayout::kPbr);
            builder.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), {0.0f, 0.0f, -3.0f}, 32, 64);
            const auto renderDesc = [&](const rd::PbrMaterialDesc &d)
            {
                rd::Mesh mesh = tests::valueOf(builder.create(*scene.gpu.device));
                mesh.setMaterial(scene.material(d));
                return scene.render({&mesh});
            };
            const rd::PbrMaterialDesc plain = descOf(SphereMaterial{}, "plain");
            const auto reference = renderDesc(plain);
            // Réglages d'extension posés mais extensions coupées : même variante, mêmes octets.
            rd::PbrMaterialDesc off = plain;
            off.params.clearcoat = 1.0f;
            off.params.sheenColor = glm::vec3(1.0f);
            off.params.heightScale = 0.1f;
            CHECK(renderDesc(off) == reference);
            // Extensions actives mais neutres (facteur 0, couleur 0) : la même image, à l'arrondi près.
            rd::PbrMaterialDesc neutral = plain;
            neutral.clearcoat = true;
            neutral.sheen = true;
            const auto px = renderDesc(neutral);
            int worst = 0;
            for (std::size_t i = 0; i < px.size(); ++i)
                worst = std::max(worst, std::abs(int(px[i]) - int(reference[i])));
            MESSAGE(std::string(tests::backendName(backend)), ": neutral clearcoat + sheen vs plain, max difference ", worst, "/255");
            CHECK(worst <= 1);
            scene.gpu.expectNoValidationErrors();
        }
    }

    TEST_CASE("M10bis-L8 a hand-written glTF with clearcoat and sheen (shared channels, like the Khronos samples) is drawn with both")
    {
        tests::TempDir dir("engine_materials_advanced");
        // Carré 2 × 2 à z = -2 face à la caméra : positions, normales, UV, indices (uint16), en base64 dans le fichier.
        std::vector<std::byte> bin;
        const auto put = [&bin](const auto &value)
        {
            const auto *b = reinterpret_cast<const std::byte *>(&value);
            bin.insert(bin.end(), b, b + sizeof(value));
        };
        for (const glm::vec3 p : {glm::vec3(-1, -1, -2), glm::vec3(1, -1, -2), glm::vec3(1, 1, -2), glm::vec3(-1, 1, -2)})
            put(p);
        for (int i = 0; i < 4; ++i)
            put(glm::vec3(0, 0, 1));
        for (const glm::vec2 uv : {glm::vec2(0, 1), glm::vec2(1, 1), glm::vec2(1, 0), glm::vec2(0, 0)})
            put(uv);
        for (const std::uint16_t i : {0, 1, 2, 0, 2, 3})
            put(i);
        static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string b64;
        for (std::size_t i = 0; i < bin.size(); i += 3)
        {
            const std::uint32_t n = (std::to_integer<std::uint32_t>(bin[i]) << 16) |
                                    (i + 1 < bin.size() ? std::to_integer<std::uint32_t>(bin[i + 1]) << 8 : 0u) |
                                    (i + 2 < bin.size() ? std::to_integer<std::uint32_t>(bin[i + 2]) : 0u);
            b64 += kB64[(n >> 18) & 63];
            b64 += kB64[(n >> 12) & 63];
            b64 += i + 1 < bin.size() ? kB64[(n >> 6) & 63] : '=';
            b64 += i + 2 < bin.size() ? kB64[n & 63] : '=';
        }
        // Cartes : vernis R = facteur, G = rugosité ; tissu RGB = couleur, A = rugosité (une texture chacun, comme glTF le permet).
        rd::Image coat;
        coat.width = coat.height = 2;
        coat.rgba.assign(16, 0);
        rd::Image sheen = coat;
        for (int i = 0; i < 4; ++i)
        {
            const std::uint8_t c[4] = {255, 90, 0, 255}, s2[4] = {230, 120, 120, 128};
            std::copy(std::begin(c), std::end(c), coat.rgba.begin() + i * 4);
            std::copy(std::begin(s2), std::end(s2), sheen.rgba.begin() + i * 4);
        }
        REQUIRE(rd::savePng(coat, dir.path / "coat.png").has_value());
        REQUIRE(rd::savePng(sheen, dir.path / "sheen.png").has_value());
        const std::string json = R"({"asset":{"version":"2.0"},
 "extensionsUsed":["KHR_materials_clearcoat","KHR_materials_sheen"],
 "buffers":[{"byteLength":)" + std::to_string(bin.size()) +
                                 R"(,"uri":"data:application/octet-stream;base64,)" + b64 + R"("}],
 "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48},
                {"buffer":0,"byteOffset":96,"byteLength":32},{"buffer":0,"byteOffset":128,"byteLength":12}],
 "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-1,-1,-2],"max":[1,1,-2]},
              {"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"},
              {"bufferView":2,"componentType":5126,"count":4,"type":"VEC2"},
              {"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"}],
 "images":[{"uri":"coat.png"},{"uri":"sheen.png"}],
 "textures":[{"source":0},{"source":1}],
 "materials":[{"name":"coated velvet","pbrMetallicRoughness":{"baseColorFactor":[0.1,0.15,0.5,1],"metallicFactor":0,"roughnessFactor":0.7},
   "extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1,"clearcoatTexture":{"index":0},"clearcoatRoughnessFactor":0.6,
                                            "clearcoatRoughnessTexture":{"index":0}},
                 "KHR_materials_sheen":{"sheenColorFactor":[1,0.8,0.8],"sheenColorTexture":{"index":1},"sheenRoughnessFactor":0.8,
                                        "sheenRoughnessTexture":{"index":1}}}}],
 "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],
 "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
        std::ofstream(dir.path / "coated.gltf", std::ios::binary) << json;
        auto loaded = as::loadGltf(dir.path / "coated.gltf");
        REQUIRE_MESSAGE(loaded.has_value(), (loaded ? "" : loaded.error().message));
        REQUIRE(loaded->materials.size() == 1);
        as::Model plainModel = *loaded;
        plainModel.materials[0].clearcoat.reset();
        plainModel.materials[0].sheen.reset();

        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend, 32);
            REQUIRE(scene.gpu.device);
            scene.lights->addLight(rd::directionalLight({0.4f, 0.3f, 1.0f}, {1, 1, 1}, 0.8f));
            scene.lights->setAmbientLight({1, 1, 1}, 0.1f);
            as::TextureCache textures(*scene.gpu.device);
            rd::PbrShaderCache shaders(*scene.library, shaderDir());
            const auto modelOf = [&](const as::Model &m, const char *key)
            {
                as::RenderModelOptions options;
                options.sourceKey = key;
                return tests::valueOf(as::RenderModel::create(*scene.gpu.device, m, textures, shaders, scene.defaults, options));
            };
            as::RenderModel coated = modelOf(*loaded, "coated");
            const std::uint32_t f = coated.materials()[0]->features();
            CHECK((f & (rd::kPbrClearcoat | rd::kPbrClearcoatMap | rd::kPbrClearcoatRoughnessPacked)) ==
                  (rd::kPbrClearcoat | rd::kPbrClearcoatMap | rd::kPbrClearcoatRoughnessPacked));
            CHECK((f & (rd::kPbrSheen | rd::kPbrSheenColorMap | rd::kPbrSheenRoughnessPacked)) ==
                  (rd::kPbrSheen | rd::kPbrSheenColorMap | rd::kPbrSheenRoughnessPacked));
            CHECK((f & (rd::kPbrClearcoatRoughnessMap | rd::kPbrSheenRoughnessMap | rd::kPbrClearcoatNormalMap | rd::kPbrParallax)) == 0u);
            CHECK(rd::pbrSampledTextureCount(f) == 7); // 5 de base + une carte de vernis + une de tissu (canaux partagés)
            const rd::PbrParams &p = coated.materials()[0]->params();
            CHECK(p.clearcoat == doctest::Approx(1.0f));
            CHECK(p.clearcoatRoughness == doctest::Approx(0.6f));
            CHECK(p.sheenColor.y == doctest::Approx(0.8f));
            CHECK(p.sheenRoughness == doctest::Approx(0.8f));
            as::RenderModel plain = modelOf(plainModel, "plain");
            CHECK((plain.materials()[0]->features() & (rd::kPbrClearcoat | rd::kPbrSheen)) == 0u);
            const auto withLayers = scene.render(coated);
            const auto without = scene.render(plain);
            CHECK(withLayers != without);
            // Centre de l'image : le tissu éclaircit et rougit, le vernis ajoute un reflet ; la base reste visible.
            const std::size_t centre = (16 * 32 + 16) * 4;
            MESSAGE(std::string(tests::backendName(backend)), ": centre without ", int(without[centre]), ",", int(without[centre + 1]), ",",
                    int(without[centre + 2]), "; with clearcoat and sheen ", int(withLayers[centre]), ",", int(withLayers[centre + 1]), ",",
                    int(withLayers[centre + 2]));
            CHECK(withLayers[centre] > without[centre]);
            scene.gpu.expectNoValidationErrors();
        }
    }
    // Le vernis et le tissu reçoivent l'IBL comme la base : environnement uniforme L, carré face à la caméra (n·v = 1), base noire.
    // Vernis : base × (1 − 0,04) + 0,04 × L × (A + B) de la table BRDF ; tissu : base × (1 − E) + L × E (irradiance uniforme = L).
    TEST_CASE("M10bis-L8 clearcoat and sheen receive the IBL environment like the base (uniform environment, CPU expectation)")
    {
        constexpr float kRadiance = 4.0f, kCoatRoughness = 0.1f, kSheenRoughness = 0.5f;
        rd::IblSettings settings;
        settings.cubeSize = 16;
        settings.mipLevels = 3;
        settings.samples = 32;
        settings.brdfLutSize = 32;
        const std::vector<glm::vec2> lut = rd::computeBrdfLut(settings.brdfLutSize);
        const auto lutSum = [&](float nDotV, float roughness)
        {
            const auto index = [&](float t)
            { return std::min(static_cast<std::uint32_t>(t * float(settings.brdfLutSize)), settings.brdfLutSize - 1); };
            const glm::vec2 ab = lut[std::size_t{index(roughness)} * settings.brdfLutSize + index(nDotV)];
            return ab.x + ab.y;
        };
        FOR_EACH_BACKEND(backend)
        {
            Scene scene(backend, 8);
            REQUIRE(scene.gpu.device);
            auto feature = rd::IblFeature::create(*scene.gpu.device, *scene.library, *scene.pipelines, shaderDir(), settings);
            INFO((feature ? std::string() : feature.error().message));
            REQUIRE(feature.has_value());
            auto added = scene.renderer->addFeature(std::move(*feature));
            REQUIRE(added.has_value());
            auto *ibl = static_cast<rd::IblFeature *>(*added);
            REQUIRE(ibl->setEnvironment(rd::uniformEquirect(glm::vec3(kRadiance), 32, 16)).has_value());
            as::TextureCache textures(*scene.gpu.device);
            rd::PbrShaderCache shaders(*scene.library, shaderDir());
            const auto centre = [&](const std::string &key, std::optional<as::ClearcoatData> clearcoat, std::optional<as::SheenData> sheen)
            {
                as::Model m;
                as::MeshPrimitive p;
                p.positions = {{-3, -3, -1}, {3, -3, -1}, {3, 3, -1}, {-3, 3, -1}};
                p.normals.assign(4, orosmo::core::Vec3(0, 0, 1));
                p.uv0 = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                p.indices = {0, 1, 2, 0, 2, 3};
                p.material = 0;
                m.meshes.push_back({"quad", {p}});
                as::MaterialData mat;
                mat.name = key;
                mat.baseColorFactor = {0, 0, 0, 1};
                mat.metallicFactor = 0.0f;
                mat.roughnessFactor = 1.0f;
                mat.clearcoat = std::move(clearcoat);
                mat.sheen = std::move(sheen);
                m.materials.push_back(mat);
                m.nodes.resize(1);
                m.nodes[0].mesh = 0;
                m.scenes.push_back({"s", {0}});
                m.defaultScene = 0;
                as::RenderModelOptions options;
                options.sourceKey = key;
                options.extraDefines = rd::iblDefines();
                as::RenderModel model =
                    tests::valueOf(as::RenderModel::create(*scene.gpu.device, m, textures, shaders, scene.defaults, options));
                const std::vector<std::uint8_t> px = scene.render(model);
                return double(px[(4 * 8 + 4) * 4]) / 255.0;
            };
            const double base = centre("base", std::nullopt, std::nullopt);
            as::ClearcoatData coat;
            coat.factor = 1.0f;
            coat.roughnessFactor = kCoatRoughness;
            const double coated = centre("coat", coat, std::nullopt);
            as::SheenData sheen;
            sheen.colorFactor = {1.0f, 1.0f, 1.0f};
            sheen.roughnessFactor = kSheenRoughness;
            const double sheened = centre("sheen", std::nullopt, sheen);
            const double expectedCoat = base * 0.96 + 0.04 * kRadiance * lutSum(1.0f, kCoatRoughness);
            const double e = ref::sheenAlbedoFit(1.0, kSheenRoughness);
            const double expectedSheen = base * (1.0 - e) + kRadiance * e;
            MESSAGE(std::string(tests::backendName(backend)), ": base ", base * 255.0, ", clearcoat ", coated * 255.0, " (expected ",
                    expectedCoat * 255.0, "), sheen ", sheened * 255.0, " (expected ", expectedSheen * 255.0, ") /255");
            CHECK(coated > base + 20.0 / 255.0);
            CHECK(std::abs(coated - expectedCoat) <= 4.0 / 255.0);
            CHECK(std::abs(sheened - expectedSheen) <= 4.0 / 255.0);
            scene.gpu.expectNoValidationErrors();
        }
    }

    // Coût indicatif (GPU partagé : aucun seuil) et images avant / après à la même caméra (OROSMO_TEST_DUMP=<dossier>).
    TEST_CASE("M10bis-L8 indicative GPU cost of each extension, and before / after pictures with OROSMO_TEST_DUMP")
    {
        constexpr std::uint32_t kPicture = 384, kCost = 1024, kTex = 256;
        const char *dumpFolder = std::getenv("OROSMO_TEST_DUMP");
        // Briques : hauteur 1 sur les briques, 0 dans les joints ; couleur brique et mortier.
        std::vector<std::byte> brickColor(kTex * kTex * 4), brickHeight(kTex * kTex * 4);
        for (std::uint32_t y = 0; y < kTex; ++y)
            for (std::uint32_t x = 0; x < kTex; ++x)
            {
                const std::uint32_t row = y / 32, shift = (row % 2) * 32;
                const bool joint = (y % 32) < 4 || ((x + shift) % 64) < 4;
                const std::uint8_t h = joint ? 0 : std::uint8_t(200 + ((x * 7 + y * 13) % 56));
                const std::array<std::uint8_t, 4> c = joint ? std::array<std::uint8_t, 4>{150, 150, 140, 255}
                                                            : std::array<std::uint8_t, 4>{std::uint8_t(150 + (h - 200)), 60, 40, 255};
                for (int i = 0; i < 4; ++i)
                {
                    brickColor[(y * kTex + x) * 4 + i] = std::byte(c[i]);
                    brickHeight[(y * kTex + x) * 4 + i] = std::byte(i == 3 ? 255 : h);
                }
            }
        FOR_EACH_BACKEND(backend)
        {
            const std::string api(tests::backendName(backend));
            const auto colorMap = [](Scene &s, const std::vector<std::byte> &px)
            { return texture(*s.gpu.device, kTex, kTex, Format::kRGBA8Unorm, px, rd::FilterMode::kLinearNoMipmaps, AddressMode::kRepeat); };
            const auto setUp = [](Scene &s, float strength)
            {
                s.lights->addLight(rd::directionalLight({0.6f, 0.5f, 0.8f}, {1, 1, 1}, strength));
                s.lights->addLight(rd::directionalLight({-0.7f, 0.2f, 0.3f}, {0.6f, 0.7f, 1.0f}, 0.4f * strength));
                s.lights->setAmbientLight({1, 1, 1}, 0.15f);
            };
            struct Variant
            {
                const char *name;
                bool clearcoat, sheen, parallax;
            };
            const Variant variants[] = {{"plain", false, false, false},   {"clearcoat", true, false, false},
                                        {"sheen", false, true, false},    {"clearcoat+sheen", true, true, false},
                                        {"parallax", false, false, true}, {"all", true, true, true}};
            const auto descFor = [&](Scene &s, const Variant &v, bool sphere)
            {
                rd::PbrMaterialDesc d;
                d.name = v.name;
                d.params.baseColorFactor = sphere ? glm::vec4(0.6f, 0.05f, 0.05f, 1.0f) : glm::vec4(1.0f);
                d.params.roughness = 0.6f;
                if (!sphere || v.parallax)
                    d.maps[std::size_t(rd::PbrMap::kBaseColor)] = colorMap(s, brickColor);
                d.clearcoat = v.clearcoat;
                d.params.clearcoat = 1.0f;
                d.params.clearcoatRoughness = 0.08f;
                d.sheen = v.sheen;
                d.params.sheenColor = {1.0f, 0.75f, 0.7f};
                d.params.sheenRoughness = 0.4f;
                if (v.parallax)
                {
                    d.maps[std::size_t(rd::PbrMap::kHeight)] = colorMap(s, brickHeight);
                    d.params.heightScale = 0.03f;
                }
                return d;
            };

            // Images : une sphère (avant, vernis, tissu) et un plan de briques rasant (avant, parallaxe), même caméra.
            if (dumpFolder != nullptr)
            {
                Scene s(backend, kPicture);
                REQUIRE(s.gpu.device);
                setUp(s, 2.0f);
                const auto save = [&](const std::vector<std::uint8_t> &px, const std::string &name)
                {
                    rd::Image image;
                    image.width = image.height = kPicture;
                    image.rgba = px;
                    for (std::size_t i = 3; i < image.rgba.size(); i += 4)
                        image.rgba[i] = 255;
                    // Images demandées : une écriture qui échoue fait échouer le test (chemin et message).
                    const std::filesystem::path path = std::filesystem::path(dumpFolder) / (api + "-" + name + ".png");
                    const auto saved = rd::savePng(image, path);
                    CHECK_MESSAGE(saved.has_value(), (path.string() + ": " + (saved ? std::string() : saved.error().message)));
                };
                rd::MeshBuilder sphere(rd::MeshLayout::kPbr);
                sphere.addSphere(glm::vec3(1.0f), glm::vec4(1.0f), glm::vec3(0.0f, 0.0f, -3.2f), 64, 128);
                for (const Variant &v : variants)
                {
                    if (v.parallax)
                        continue;
                    rd::Mesh mesh = tests::valueOf(sphere.create(*s.gpu.device));
                    mesh.setMaterial(s.material(descFor(s, v, true)));
                    save(s.render({&mesh}), std::string("sphere-") + v.name);
                }
                rd::MeshBuilder plane(rd::MeshLayout::kPbr);
                plane.addPlane({4.0f, 4.0f});
                s.lights->setAmbientLight({1, 1, 1}, 0.8f); // sol sans normale propre : l'ambiante rend les briques lisibles
                s.camera.setPosition({0.0f, 1.6f, 1.6f});
                s.camera.lookAt({0.0f, 0.0f, -0.4f});
                for (const Variant &v : {variants[0], variants[4]})
                {
                    rd::Mesh mesh = tests::valueOf(plane.create(*s.gpu.device));
                    mesh.setMaterial(s.material(descFor(s, v, false)));
                    save(s.render({&mesh}), std::string("plane-") + v.name);
                }
                s.gpu.expectNoValidationErrors();
            }

            // Coût : un plan rasant qui couvre toute l'image 1024², chaque variante ; la plus courte de 6 images.
            Scene s(backend, kCost);
            REQUIRE(s.gpu.device);
            if (!s.gpu->capabilities().timestampQueries)
            {
                MESSAGE(api, ": no timestamp queries, cost not measured");
                continue;
            }
            setUp(s, 1.0f);
            rd::MeshBuilder plane(rd::MeshLayout::kPbr);
            plane.addPlane({40.0f, 40.0f});
            s.camera.setPosition({0.0f, 1.0f, 0.0f});
            s.camera.lookAt({0.0f, 0.0f, -3.0f});
            rd::GpuTimer timer(*s.gpu.device, "materials-advanced.frame");
            std::optional<double> plain;
            for (const Variant &v : variants)
            {
                rd::Mesh mesh = tests::valueOf(plane.create(*s.gpu.device));
                mesh.setMaterial(s.material(descFor(s, v, false)));
                double best = 1e30;
                bool measured = true;
                for (int i = 0; i < 6; ++i) // la première image compile le pipeline : on garde la plus courte
                {
                    (void)s.renderWith([&] { REQUIRE(s.renderer->drawMesh(mesh).has_value()); }, &timer);
                    s.gpu->waitIdle();
                    const auto elapsed = timer.elapsed();
                    if (!elapsed)
                    {
                        measured = false;
                        break;
                    }
                    best = std::min(best, std::chrono::duration<double, std::milli>(*elapsed).count());
                }
                if (!measured)
                {
                    MESSAGE(api, " ", std::string(v.name), ": timer not ready");
                    continue;
                }
                if (!plain)
                    plain = best;
                MESSAGE(api, " ", std::string(v.name), ": ", best, " ms per 1024x1024 frame (", best - *plain, " ms more than plain)");
            }
            s.gpu.expectNoValidationErrors();
        }
    }
}
