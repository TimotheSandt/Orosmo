// M10 L7c-3 (REN-16, A138) : traceur de rayons sur CPU pour la cuisson des lightmaps, et lumière directe en un point de surface.
//
// Méthode (A138, choix c) : path tracing sur CPU, multithreadé, déterministe. Ce lot pose la scène (`LightmapScene`), le traceur
// (`LightmapTracer`, implémentation `CpuLightmapTracer`, sur la BVH de triangle_bvh.hpp) et la lumière directe (`lightmapDirect`) ;
// les rebonds (L7c-4), le débruitage (L7c-5) et les textures (L7c-2, L7c-6) viennent ensuite. Aucun appel au GPU.
//
// Interface (règle 14) : `LightmapTracer::bake` prend des données simples (scène, points, réglages) et rend un tampon de radiance par
// point ; un traceur GPU (EXT-03) la réalise à son tour, parcourt la même BVH (disposition plate) et tire les mêmes nombres
// (`lightmapRandom`, hachage sans état) : il peut se comparer au CPU point par point.
//
// Lumière directe : valeur = irradiance / π dans la convention des lumières du moteur (comme les SH de L6 et `addDirectLight` : une
// surface face à une lumière d'intensité I reçoit I ; diffus = albédo × valeur). Next event estimation (NEE) pour chaque lumière :
//   - ponctuelle et projecteur : atténuation fenêtrée du moteur (`lightAttenuation`, `lightRange`), cône linéaire de `spotCone`,
//     n·l ; ombre nette (un rayon) ou douce si `sourceRadius` > 0 (disque de ce rayon face au point) ;
//   - directionnelle : couleur × intensité × n·l ; pénombre par le diamètre apparent `sourceAngle` (degrés, comme L4) ;
//   - rectangle et disque : facteur de forme exact du polygone coupé à l'horizon (même valeur que le diffus LTC du temps réel ; un
//     disque est le polygone de kDiskLightSides côtés de même aire) × fenêtre de portée ; pénombre par échantillonnage de la surface ;
//   - ciel (`LightmapSky` et lumières ambiantes) : ambiante + environnement en SH (irradiance / π de l'IBL), occulté par des rayons
//     tirés selon le cosinus.
// L'ombre est un rapport (« ratio estimator », Heitz et al. 2018) : valeur sans ombre exacte × (Σ poids des échantillons visibles /
// Σ poids). Hors pénombre, le résultat est exact et sans bruit ; en pénombre, l'écart tend vers 0 avec le nombre d'échantillons.
// L'origine des rayons est décalée de quelques ulps le long de la normale (contre l'acné, Wächter et Binder 2019).
//
// Déterminisme (règle 9) : nombres aléatoires hachés sur (graine, point, rebond, échantillon, dimension), sans état ; chaque point
// écrit sa case, aucune somme partagée entre threads ; aucune fonction transcendante de la libm (polynômes et sqrt seulement, `-ffp-contract=off`) : mêmes octets
// avec 1 ou N threads, et entre plateformes (somme de contrôle figée dans tests/renderer/lightmap_tracer_tests.cpp).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/light.hpp"
#include "orosmo/renderer/lightmap_settings.hpp"
#include "orosmo/renderer/triangle_bvh.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::core
{
class TaskSystem;
}

namespace orosmo::renderer
{

// Triangle en espace monde. `object` : objet d'origine (lightmap de destination, L7c-2 ; rendu par la BVH) ; `material` : index
// dans `LightmapScene::materials`.
struct LightmapTriangle
{
    std::array<glm::vec3, 3> positions{};
    std::uint32_t object = 0;
    std::uint32_t material = 0;
};

// Matériau vu par la cuisson : albédo diffus constant (texture décodée : L7c-4) et émission (radiance, L7c-4). Lus par les rebonds.
struct LightmapMaterial
{
    glm::vec3 albedo{0.8f};
    glm::vec3 emission{0.0f};
};

// Lumière cuite : une `Light` du moteur (directionnelle, ponctuelle, projecteur, rectangle, disque ; une ambiante s'ajoute au ciel)
// et la taille de sa source pour la pénombre, mêmes noms et même règle que `LightShadowParams` (L4) : `sourceRadius` (m) pour une
// ponctuelle ou un projecteur, `sourceAngle` (diamètre apparent, degrés, au plus 90) pour une directionnelle ; négatif : défaut de
// L4 (kDefaultSourceRadius, kDefaultSourceAngleDegrees) ; 0 : ombre nette. Une lumière de surface prend sa vraie forme.
struct LightmapLight
{
    Light light{};
    float sourceRadius = -1.0f;
    float sourceAngle = -1.0f;
};

// Ciel : radiance uniforme `ambient` plus l'environnement `environment` (coefficients SH de l'irradiance / π, ceux de
// `ShIrradiance`, déjà multipliés par l'intensité diffuse de l'IBL ; tout à 0 : pas d'environnement).
struct LightmapSky
{
    glm::vec3 ambient{0.0f};
    std::array<glm::vec3, 9> environment{};
};

struct LightmapScene
{
    std::vector<LightmapTriangle> triangles;
    std::vector<LightmapMaterial> materials;
    std::vector<LightmapLight> lights;
    LightmapSky sky;
};

// Point de surface à éclairer : position monde et normale (unitaire, du côté qui reçoit la lumière). Un texel de lightmap (L7c-2).
struct LightmapSurfacePoint
{
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

// Traceur de la cuisson (règle 14), en données simples : la scène (géométrie, matériaux, lumières, ciel), les points, les réglages
// en entrée ; la radiance de chaque point en sortie. Aucun type propre au CPU : un traceur GPU (EXT-03) ou l'addon de ray tracing
// de l'auteur le réalise à son tour et se compare point par point à `CpuLightmapTracer` (même hachage aléatoire, même BVH).
class LightmapTracer
{
  public:
    LightmapTracer() = default;
    LightmapTracer(const LightmapTracer &) = default;
    LightmapTracer &operator=(const LightmapTracer &) = default;
    LightmapTracer(LightmapTracer &&) noexcept = default;
    LightmapTracer &operator=(LightmapTracer &&) noexcept = default;
    virtual ~LightmapTracer() = default;

    // Écrit dans `radiance[i]` l'irradiance / π (RGB) au point `points[i]`. L7c-3 : lumière directe et ciel seulement
    // (`indirectSamples` et `bounces` : L7c-4). kInvalidArgument : `radiance` d'une autre taille que `points`, réglages hors bornes
    // (`LightmapSettings::validate`), sommet non fini.
    virtual core::Result<> bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points, const LightmapSettings &settings,
                                std::span<glm::vec3> radiance) = 0;
};

// Traceur CPU : BVH de `TriangleBvh` construite à chaque `bake`, points répartis sur `tasks` (nul : thread appelant). Chaque point
// écrit sa case, aucune somme partagée : mêmes octets quel que soit le nombre de threads.
class CpuLightmapTracer final : public LightmapTracer
{
  public:
    explicit CpuLightmapTracer(core::TaskSystem *tasks = nullptr) noexcept : tasks_(tasks) {}

    core::Result<> bake(const LightmapScene &scene, std::span<const LightmapSurfacePoint> points, const LightmapSettings &settings,
                        std::span<glm::vec3> radiance) override;

  private:
    core::TaskSystem *tasks_ = nullptr;
};

// ── Briques du traceur CPU (référence d'un traceur GPU, reprises par L7c-4) ──

// Triangles de la scène pour la BVH : `object` du triangle, primitive = index dans `scene.triangles`, masque plein.
std::vector<BvhTriangle> lightmapBvhTriangles(const LightmapScene &scene);

// Nombre aléatoire sans état dans [0, 1) (24 bits), haché sur (graine, point, rebond, échantillon, dimension) par PCG hash
// (Jarzynski et Olano, « Hash Functions for GPU Rendering », 2020), entiers de 32 bits seulement : le même hachage en GLSL refait
// exactement les mêmes échantillons. Dimensions du direct (rebond 0) : 2 k et 2 k + 1 pour la lumière k de `scene.lights`, puis
// 2 n et 2 n + 1 pour le ciel (n lumières). Formule : h = pcg(pcg(pcg(pcg(pcg(pcg(dimension) ^ sample) ^ bounce) ^ point) ^
// graine basse) ^ graine haute), résultat (h >> 8) × 2⁻²⁴.
float lightmapRandom(std::uint64_t seed, std::uint32_t point, std::uint32_t bounce, std::uint32_t sample, std::uint32_t dimension) noexcept;

// Origine d'un rayon qui part de la surface `position` du côté de `normal` (unitaire) : quelques ulps plus loin (anti-acné).
glm::vec3 lightmapOffsetOrigin(const glm::vec3 &position, const glm::vec3 &normal) noexcept;

// Lumière directe (irradiance / π, RGB) au point d'index `pointIndex` : toutes les lumières et le ciel occulté, `directSamples`
// échantillons par lumière étendue et `environmentSamples` pour le ciel. Normale nulle ou non finie : 0.
glm::vec3 lightmapDirect(const LightmapScene &scene, const TriangleBvh &bvh, const LightmapSurfacePoint &point, std::uint32_t pointIndex,
                         const LightmapSettings &settings) noexcept;

} // namespace orosmo::renderer
