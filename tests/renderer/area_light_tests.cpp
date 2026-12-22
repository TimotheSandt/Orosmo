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
#include <orosmo/renderer/image.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/scene_renderer.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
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

} // namespace

TEST_SUITE("renderer/area-light")
{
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

    TEST_CASE("G1308 ltcIntegrate on the GPU: the seven-point rule of a distant light and the clipped polygon stay within 3e-5 of the "
              "CPU integral, above the horizon, on it and across it")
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
    for (int k = 0; k < 8; ++k)
    {
        AreaLightFrame frame = AreaLightFrame(f[3 * k].xyz, f[3 * k + 1].xyz, f[3 * k + 2].xyz);
        o[k] = ltcIntegrate(frame, f[3 * k].w > 0.5, f[3 * k + 1].w > 0.5);
    }
}
)";
        // Centre (w : 1 rectangle, 0 disque), T (w : deux faces), B, dans le repère où l'horizon est z = 0.
        const glm::vec4 frames[8 * 3] = {
            {3.07f, 0.0f, 0.7601f, 1.0f}, {0.6f, 0.0f, 0.8f, 0.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // traverse l'horizon : découpé (revue de #189)
            {3.07f, 0.0f, 0.7995f, 1.0f}, {0.6f, 0.0f, 0.8f, 0.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // dépasse à peine : sept points
            {3.10f, 0.0f, 0.8f, 1.0f},    {0.6f, 0.0f, 0.8f, 0.0f},
            {0.0f, -0.5f, 0.0f, 0.0f}, // posé sur l'horizon : sept points
            {1.0f, 2.0f, 3.0f, 1.0f},     {0.5f, 0.0f, 0.1f, 0.0f},
            {0.0f, 0.4f, 0.2f, 0.0f}, // au-dessus : sept points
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
            CompileOptions options;
            options.name = "area-lights-far";
            options.includeResolver = fileIncludeResolver({shaderDir()});
            auto shader = createShaderFromGlsl(*gpu.device, ShaderStage::kCompute, cs, options);
            INFO((shader ? std::string() : shader.error().message));
            REQUIRE(shader.has_value());
            auto pipe = gpu->createComputePipeline({.compute = *shader});
            REQUIRE(pipe.has_value());
            const BufferHandle in = gpu.buffer(BufferUsage::kStorage, std::as_bytes(std::span(frames)), sizeof frames);
            const BufferHandle out = gpu.buffer(BufferUsage::kStorage | BufferUsage::kCopySrc, {}, 8 * 4);
            BindGroupDesc g;
            auto lights = rd::LightManager::create(*gpu.device, 1); // le bloc des lumières reste déclaré par area_lights.glsl
            REQUIRE(lights.has_value());
            REQUIRE(lights->upload().has_value());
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
            auto data = gpu->readBuffer(out, 0, 8 * 4);
            REQUIRE(data.has_value());
            float v[8];
            std::memcpy(v, data->data(), sizeof v);
            for (int k = 0; k < 8; ++k)
            {
                INFO("frame ", k);
                const glm::vec3 c(frames[3 * k]);
                const glm::vec3 t(frames[3 * k + 1]);
                const glm::vec3 b(frames[3 * k + 2]);
                std::vector<glm::vec3> polygon;
                if (frames[3 * k].w > 0.5f)
                    polygon = {c - t - b, c + t - b, c + t + b, c - t + b};
                else
                    for (int i = 0; i < 16; ++i)
                    {
                        const float angle = 6.28318531f * static_cast<float>(i) / 16.0f;
                        polygon.push_back(c + std::cos(angle) * t + std::sin(angle) * b);
                    }
                const float reference = rd::ltcIntegrate(polygon, frames[3 * k + 1].w > 0.5f);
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

    rd::Image render(const std::shared_ptr<rd::ShaderProgram> &program)
    {
        ground->setProgram(program);
        REQUIRE(lights->upload().has_value());
        renderer->setLights(&*lights);
        gpu.run(
            [&](CommandEncoder &e)
            {
                REQUIRE(renderer->beginFrame(e, {.clearColor = {0, 0, 0, 1}}).has_value());
                REQUIRE(renderer->setCamera(camera).has_value());
                auto drawn = renderer->drawMesh(*ground, camera);
                INFO((drawn ? std::string() : drawn.error().message));
                REQUIRE(drawn.has_value());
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
            f.gpu.expectNoValidationErrors();
        }
    }
}
