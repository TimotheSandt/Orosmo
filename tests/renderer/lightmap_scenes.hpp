// M10 L7c-3 et L7c-4 (REN-16) : scènes de référence des tests des lightmaps (boîtes, four blanc, boîte de Cornell, scène de la somme
// de contrôle), partagées par le traceur CPU (lightmap_tracer_tests.cpp) et le traceur GPU (M10 bis L14, lightmap_gpu_tracer_tests.cpp).
// Déplacées telles quelles depuis lightmap_tracer_tests.cpp : les sommes figées en dépendent.
#pragma once

#include <orosmo/core/random.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/ibl.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/lightmap_tracer.hpp>

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <vector>

namespace tests::lightmap_scenes
{

inline void addTriangle(orosmo::renderer::LightmapScene &scene, const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c,
                        std::uint32_t object = 0)
{
    scene.triangles.push_back(orosmo::renderer::LightmapTriangle{.positions = {a, b, c}, .object = object, .material = 0});
}

// Quadrilatère (coin, deux arêtes) en deux triangles.
inline void addQuad(orosmo::renderer::LightmapScene &scene, const glm::vec3 &corner, const glm::vec3 &u, const glm::vec3 &v,
                    std::uint32_t object = 0)
{
    addTriangle(scene, corner, corner + u, corner + u + v, object);
    addTriangle(scene, corner, corner + u + v, corner + v, object);
}

// Boîte alignée sur les axes, 12 triangles.
inline void addBox(orosmo::renderer::LightmapScene &scene, const glm::vec3 &lo, const glm::vec3 &hi, std::uint32_t object = 0)
{
    const glm::vec3 d = hi - lo;
    const glm::vec3 x(d.x, 0, 0);
    const glm::vec3 y(0, d.y, 0);
    const glm::vec3 z(0, 0, d.z);
    addQuad(scene, lo, x, z, object);
    addQuad(scene, lo + y, x, z, object);
    addQuad(scene, lo, x, y, object);
    addQuad(scene, lo + z, x, y, object);
    addQuad(scene, lo, z, y, object);
    addQuad(scene, lo + x, z, y, object);
}

inline void addFloor(orosmo::renderer::LightmapScene &scene, float half = 50.0f)
{
    addQuad(scene, {-half, 0, -half}, {2 * half, 0, 0}, {0, 0, 2 * half});
}

// Trois tirages dans l'ordre x, y, z. Jamais `glm::vec3(random.range(…), random.range(…), …)` : l'ordre d'évaluation des arguments
// d'un appel n'est pas fixé par le C++ (GCC les évalue de droite à gauche, Clang de gauche à droite) : la scène changerait d'un
// compilateur à l'autre (bug trouvé par la CI macOS arm64 sur la somme figée).
inline glm::vec3 draw3(orosmo::core::Random &random, glm::vec2 x, glm::vec2 y, glm::vec2 z)
{
    const float a = random.range(x.x, x.y);
    const float b = random.range(y.x, y.y);
    const float c = random.range(z.x, z.y);
    return {a, b, c};
}

inline glm::vec3 randomUnit(orosmo::core::Random &random)
{
    for (;;)
    {
        const glm::vec3 v = draw3(random, {-1.0f, 1.0f}, {-1.0f, 1.0f}, {-1.0f, 1.0f});
        const float l2 = glm::dot(v, v);
        if (l2 > 1e-4f && l2 <= 1.0f)
        {
            return v / std::sqrt(l2);
        }
    }
}

// Scène de la somme de contrôle : sol, boîtes placées par une graine, une lumière de chaque type, ciel ambiant et environnement.
inline orosmo::renderer::LightmapScene checksumScene()
{
    orosmo::renderer::LightmapScene scene;
    addFloor(scene, 8.0f);
    orosmo::core::Random random(7);
    for (std::uint32_t i = 0; i < 12; ++i)
    {
        const float x = random.range(-6.0f, 5.0f);
        const float z = random.range(-6.0f, 5.0f);
        const glm::vec3 lo(x, 0.0f, z);
        const glm::vec3 size = draw3(random, {0.3f, 1.2f}, {0.3f, 2.0f}, {0.3f, 1.2f});
        addBox(scene, lo, lo + size, i + 1);
    }
    scene.lights.push_back(
        {.light = orosmo::renderer::pointLight({.position = {-2, 3, 1}, .color = {1, 0.9f, 0.8f}, .intensity = 4, .range = 12}),
         .sourceRadius = 0.2f});
    scene.lights.push_back({.light = orosmo::renderer::spotLight({.position = {3, 4, -2},
                                                                  .direction = {-0.3f, -1, 0.2f},
                                                                  .color = {0.6f, 0.7f, 1},
                                                                  .intensity = 6,
                                                                  .range = 15,
                                                                  .outerAngleDegrees = 40,
                                                                  .innerAngleDegrees = 30}),
                            .sourceRadius = 0.0f});
    scene.lights.push_back(
        {.light = orosmo::renderer::directionalLight({.direction = {0.4f, -1, 0.3f}, .color = {1, 0.95f, 0.9f}, .intensity = 1.5f}),
         .sourceAngle = 2.0f});
    scene.lights.push_back({.light = orosmo::renderer::rectLight({.position = {0, 3.5f, 0},
                                                                  .direction = {0, -1, 0},
                                                                  .widthAxis = {1, 0, 0.3f},
                                                                  .width = 1.5f,
                                                                  .height = 0.8f,
                                                                  .color = {1, 0.8f, 0.6f},
                                                                  .intensity = 3,
                                                                  .range = 20})});
    scene.lights.push_back({.light = orosmo::renderer::diskLight({.position = {-4, 2.5f, -3},
                                                                  .direction = {0.2f, -1, 0},
                                                                  .radius = 0.4f,
                                                                  .color = {0.8f, 1, 0.8f},
                                                                  .intensity = 2,
                                                                  .range = 10,
                                                                  .twoSided = true})});
    scene.sky.ambient = glm::vec3(0.05f, 0.07f, 0.1f);
    scene.sky.environment = orosmo::renderer::ShIrradiance::uniform({0.2f, 0.25f, 0.3f}).coefficients;
    scene.sky.environment[1] = glm::vec3(0.1f, 0.12f, 0.15f); // Y1-1 : ciel plus clair vers +y
    return scene;
}

inline std::vector<orosmo::renderer::LightmapSurfacePoint> checksumPoints()
{
    std::vector<orosmo::renderer::LightmapSurfacePoint> points;
    for (int z = 0; z < 24; ++z)
    {
        for (int x = 0; x < 24; ++x)
        {
            points.push_back({{-7.5f + 0.65f * static_cast<float>(x), 0.0f, -7.5f + 0.65f * static_cast<float>(z)}, {0, 1, 0}});
        }
    }
    orosmo::core::Random random(11);
    for (int i = 0; i < 64; ++i) // points libres, normales quelconques
    {
        const glm::vec3 position = draw3(random, {-6.0f, 6.0f}, {0.2f, 3.0f}, {-6.0f, 6.0f});
        points.push_back({position, randomUnit(random)});
    }
    return points;
}

// ── L7c-4 : rebonds ──

// Quadrilatère orienté : face avant du côté de u × v (sens trigonométrique, comme `LightmapTriangle`).
inline void addFacingQuad(orosmo::renderer::LightmapScene &scene, const glm::vec3 &corner, const glm::vec3 &u, const glm::vec3 &v,
                          std::uint32_t material, std::uint32_t object = 0)
{
    scene.triangles.push_back(
        orosmo::renderer::LightmapTriangle{.positions = {corner, corner + u, corner + u + v}, .object = object, .material = material});
    scene.triangles.push_back(
        orosmo::renderer::LightmapTriangle{.positions = {corner, corner + u + v, corner + v}, .object = object, .material = material});
}

// Faces d'une boîte alignée : bas, haut, gauche (x min), droite (x max), fond (z min), devant (z max).
enum Face : std::uint32_t
{
    kBottom,
    kTop,
    kLeft,
    kRight,
    kBack,
    kFront,
};

// Boîte fermée (ou sans les faces de `skip`), faces avant vers l'intérieur (`inward`) ou l'extérieur ; matériau par face.
inline void addOrientedBox(orosmo::renderer::LightmapScene &scene, const glm::vec3 &lo, const glm::vec3 &hi, bool inward,
                           const std::array<std::uint32_t, 6> &materials, std::uint32_t skip = 0)
{
    const glm::vec3 d = hi - lo;
    const glm::vec3 x(d.x, 0, 0);
    const glm::vec3 y(0, d.y, 0);
    const glm::vec3 z(0, 0, d.z);
    // (coin, u, v) avec u × v vers l'intérieur.
    const std::array<std::array<glm::vec3, 3>, 6> faces = {{
        {lo, z, x},
        {lo + y, x, z},
        {lo, y, z},
        {lo + x, z, y},
        {lo, x, y},
        {lo + z, y, x},
    }};
    for (std::uint32_t f = 0; f < 6; ++f)
    {
        if ((skip & (1u << f)) != 0)
        {
            continue;
        }
        const auto &[corner, u, v] = faces[f];
        if (inward)
        {
            addFacingQuad(scene, corner, u, v, materials[f]);
        }
        else
        {
            addFacingQuad(scene, corner, v, u, materials[f]);
        }
    }
}

// Four blanc : boîte fermée [-1, 1]³, faces vers l'intérieur, albédo `rho`, émission `emission` partout ; ni lumière ni ciel.
inline orosmo::renderer::LightmapScene whiteFurnace(const glm::vec3 &rho, const glm::vec3 &emission)
{
    orosmo::renderer::LightmapScene scene;
    scene.materials.push_back({.baseColor = rho, .emission = emission});
    addOrientedBox(scene, glm::vec3(-1.0f), glm::vec3(1.0f), true, {0, 0, 0, 0, 0, 0});
    return scene;
}

// Points du four : sur les six faces, au centre et près des arêtes et des coins, normale vers l'intérieur.
inline std::vector<orosmo::renderer::LightmapSurfacePoint> furnacePoints()
{
    std::vector<orosmo::renderer::LightmapSurfacePoint> points;
    for (const glm::vec2 &p : {glm::vec2(0.0f), glm::vec2(0.9f, 0.0f), glm::vec2(-0.95f, 0.95f), glm::vec2(0.3f, -0.6f)})
    {
        points.push_back({{p.x, -1.0f, p.y}, {0, 1, 0}});
        points.push_back({{p.x, 1.0f, p.y}, {0, -1, 0}});
        points.push_back({{-1.0f, p.x, p.y}, {1, 0, 0}});
        points.push_back({{1.0f, p.x, p.y}, {-1, 0, 0}});
        points.push_back({{p.x, p.y, -1.0f}, {0, 0, 1}});
        points.push_back({{p.x, p.y, 1.0f}, {0, 0, -1}});
    }
    return points;
}

// Boîte de Cornell : pièce [0, 1]³ ouverte devant (z = 1), mur gauche rouge, mur droit vert, le reste blanc ; rectangle de
// 0,3 m × 0,3 m sous le plafond, vers le bas, de portée infinie (fenêtre 1). Albédos de la boîte de Cornell d'origine.
inline const glm::vec3 kCornellWhite{0.73f, 0.73f, 0.73f};
inline const glm::vec3 kCornellRed{0.63f, 0.065f, 0.05f};
inline const glm::vec3 kCornellGreen{0.14f, 0.45f, 0.091f};
inline constexpr float kCornellLightSize = 0.3f;

inline orosmo::renderer::LightmapLight cornellLight()
{
    return {.light = orosmo::renderer::rectLight({.position = {0.5f, 0.99f, 0.5f},
                                                  .direction = {0, -1, 0},
                                                  .width = kCornellLightSize,
                                                  .height = kCornellLightSize,
                                                  .intensity = 10.0f,
                                                  .range = std::numeric_limits<float>::infinity()})};
}

inline orosmo::renderer::LightmapScene cornellBox()
{
    orosmo::renderer::LightmapScene scene;
    scene.materials = {{.baseColor = kCornellWhite}, {.baseColor = kCornellRed}, {.baseColor = kCornellGreen}};
    addOrientedBox(scene, glm::vec3(0.0f), glm::vec3(1.0f), true, {0, 0, 1, 2, 0, 0}, 1u << kFront);
    scene.lights.push_back(cornellLight());
    return scene;
}

// Grille n × n de points sur une face de la boîte de Cornell (bords exclus), normale vers l'intérieur.
inline std::vector<orosmo::renderer::LightmapSurfacePoint> cornellFace(Face face, int n)
{
    std::vector<orosmo::renderer::LightmapSurfacePoint> points;
    for (int j = 0; j < n; ++j)
    {
        for (int i = 0; i < n; ++i)
        {
            const float a = (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
            const float b = (static_cast<float>(j) + 0.5f) / static_cast<float>(n);
            switch (face)
            {
                case kBottom:
                    points.push_back({{a, 0.0f, b}, {0, 1, 0}});
                    break;
                case kTop:
                    points.push_back({{a, 1.0f, b}, {0, -1, 0}});
                    break;
                case kLeft:
                    points.push_back({{0.0f, a, b}, {1, 0, 0}});
                    break;
                case kRight:
                    points.push_back({{1.0f, a, b}, {-1, 0, 0}});
                    break;
                case kBack:
                    points.push_back({{a, b, 0.0f}, {0, 0, 1}});
                    break;
                case kFront:
                    points.push_back({{a, b, 1.0f}, {0, 0, -1}});
                    break;
            }
        }
    }
    return points;
}

inline glm::vec3 mean(const std::vector<glm::vec3> &values)
{
    glm::dvec3 sum(0.0);
    for (const glm::vec3 &v : values)
    {
        sum += glm::dvec3(v);
    }
    return glm::vec3(sum / static_cast<double>(values.size()));
}

} // namespace tests::lightmap_scenes
