// M10 L7c-4 (REN-16, lightmaps) : briques de la lumière directe (lightmap_direct.cpp) partagées avec les rebonds
// (lightmap_indirect.cpp), privées au renderer. Déterministes comme lightmap_sampling.hpp (règle 9).
#pragma once

#include "lightmap_sampling.hpp"

#include "orosmo/renderer/area_light.hpp"
#include "orosmo/renderer/lightmap_tracer.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>

namespace orosmo::renderer::lightmap_detail
{

// Polygone régulier à kDiskLightSides côtés (cos, sin de k π / 8), comme `areaLightPolygon` : constantes écrites ici (pas de cos
// de la libm). M10 bis L14 : partagé avec le traceur GPU (lightmap_gpu_tracer.cpp).
inline constexpr std::array<glm::vec2, kDiskLightSides> kUnitPolygon = {{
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

// Point qui reçoit la lumière : position, normale unitaire, origine décalée des rayons (offsetOrigin).
struct Receiver
{
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec3 origin;
};

// Nombres aléatoires d'un point : l'échantillon i d'une lumière tire (graine, point, `bounce`, `sample` + i, dimension). Direct :
// rebond 0, échantillons 0 à directSamples - 1 ; NEE d'un rebond (L7c-4) : rebond b, échantillon = index du chemin.
struct Sampler
{
    std::uint64_t seed;
    std::uint32_t point;
    std::uint32_t bounce;
    std::uint32_t sample;

    glm::vec2 jitter(std::uint32_t i, std::uint32_t dimension) const noexcept
    {
        return {hashedRandom(seed, point, bounce, sample + i, dimension), hashedRandom(seed, point, bounce, sample + i, dimension + 1u)};
    }
};

// Ciel de la scène : radiance uniforme (ambiante du ciel + lumières kAmbient) et présence d'un environnement en SH.
struct SkyModel
{
    glm::vec3 ambient{0.0f};
    bool environment = false;
};

SkyModel skyModel(const LightmapScene &scene) noexcept;

// Radiance du ciel dans la direction unitaire `d` : ambiante + environnement (irradiance / π ÷ bande), bornée à 0.
glm::vec3 skyRadiance(const SkyModel &model, const LightmapSky &sky, const glm::vec3 &d) noexcept;

// NEE de toutes les lumières de `scene.lights` (sans le ciel) au récepteur : `samples` échantillons par lumière étendue, paire
// de dimensions (firstDimension + 2 k, + 1) pour la lumière k. Même valeur que le direct de L7c-3 avec samples = directSamples,
// rebond 0 et firstDimension = 0.
glm::vec3 lightsAt(const LightmapScene &scene, const TriangleBvh &bvh, const Receiver &r, std::uint32_t samples, const Sampler &sampler,
                   std::uint32_t firstDimension) noexcept;

} // namespace orosmo::renderer::lightmap_detail
