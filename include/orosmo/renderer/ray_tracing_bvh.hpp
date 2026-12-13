// EXT-03 (M10 bis L7) : BVH à deux niveaux du tracé de rayons logiciel, construite sur CPU, rangée à plat pour des storage buffers
// et parcourue par `shaders/include/orosmo/ray_query.glsl` (OROSMO_RT_SOFTWARE). Aucun périphérique ici : `RayTracingScene`
// (ray_tracing_scene.hpp) envoie ces tableaux au GPU.
//
// Niveau bas : une BVH par maillage, celle des lightmaps (`TriangleBvh`, M10 L7c-3 : SAH binnée, déterministe), dans le repère du
// maillage. Niveau haut (TLAS) : `buildBoxBvh` sur les boîtes des instances en espace monde. Les nœuds des deux niveaux sont dans
// un même tableau (`nodes()`) : ceux des maillages, rebasés (enfants et triangles désignés par des index globaux), puis ceux de la
// TLAS à partir de `tlasRoot()` (ses feuilles désignent des instances, rangées dans l'ordre des feuilles).
//
// Déterministe (règle 9) : mêmes maillages et mêmes instances, dans le même ordre -> mêmes octets, sur toutes les plateformes
// (+ - * /, min, max, comparaisons ; tools/check_deterministic_math.py).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/triangle_bvh.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace orosmo::renderer
{

// Plus grand identifiant d'instance (24 bits, comme rhi::kMaxAccelerationStructureInstanceId) : même limite en matériel et en
// logiciel.
inline constexpr std::uint32_t kRayTracingMaxInstanceId = (1u << 24) - 1;

// Une géométrie d'un maillage : positions dans le repère du maillage, indices (vide : triangles non indexés, 3 sommets chacun).
// Les données sont copiées par `addMesh` : les tableaux peuvent disparaître ensuite.
struct RayTracingGeometry
{
    std::span<const glm::vec3> positions{};
    std::span<const std::uint32_t> indices{};
};

// kInvalidArgument : aucune géométrie, géométrie sans triangle, nombre d'indices (ou de sommets sans indices) non multiple de 3,
// indice hors des sommets, position non finie.
core::Result<> validateRayTracingGeometries(std::span<const RayTracingGeometry> geometries);
std::uint32_t rayTracingTriangleCount(const RayTracingGeometry &geometry) noexcept;
// Sommets du triangle `primitive` de la géométrie.
std::array<glm::vec3, 3> rayTracingTriangle(const RayTracingGeometry &geometry, std::uint32_t primitive) noexcept;

// Instance telle que les shaders la lisent (std430, 112 octets ; GLSL `RtInstance`).
struct RayTracingGpuInstance
{
    std::array<glm::vec4, 3> objectToWorld{}; // lignes d'une matrice 3 × 4
    std::array<glm::vec4, 3> worldToObject{};
    std::uint32_t blasRoot = 0;     // logiciel : racine de la BVH du maillage dans nodes()
    std::uint32_t instanceId = 0;   // 24 bits
    std::uint32_t mask = 0xFF;      // 8 bits
    std::uint32_t geometryBase = 0; // première géométrie du maillage (table des géométries)
};
static_assert(sizeof(RayTracingGpuInstance) == 112, "RayTracingGpuInstance : 112 octets (std430)");

// En-tête du tampon des instances (GLSL `uvec4 rtHeader`), suivi des instances.
struct RayTracingGpuHeader
{
    std::uint32_t tlasRoot = 0;
    std::uint32_t instanceCount = 0;
    std::uint32_t nodeCount = 0;
    std::uint32_t triangleCount = 0;
};
static_assert(sizeof(RayTracingGpuHeader) == 16, "RayTracingGpuHeader : 16 octets (uvec4)");

// Instance donnée au niveau haut : maillage (index rendu par `addMesh`), transformation objet -> monde (affine, inversible).
struct RayTracingBvhInstance
{
    std::uint32_t mesh = 0;
    glm::mat4 transform{1.0f};
    std::uint32_t instanceId = 0; // au plus kRayTracingMaxInstanceId
    std::uint8_t mask = 0xFF;
};

// kInvalidArgument : transformation non finie, non affine (dernière ligne différente de 0 0 0 1) ou non inversible.
core::Result<> validateRayTracingTransform(const glm::mat4 &transform);
// Lignes 3 × 4 de la transformation (objet -> monde) et de son inverse, comme les lit le GPU.
void rayTracingRows(const glm::mat4 &transform, std::array<glm::vec4, 3> &objectToWorld, std::array<glm::vec4, 3> &worldToObject);

struct RayTracingBvhMesh
{
    std::uint32_t root = 0;          // nœud racine dans nodes()
    std::uint32_t nodeCount = 0;
    std::uint32_t firstTriangle = 0; // premier triangle dans triangles()
    std::uint32_t triangleCount = 0;
    std::uint32_t geometryBase = 0;  // première géométrie dans la table des géométries
    std::uint32_t geometryCount = 0;
    BvhBounds bounds{};              // boîte de la racine (repère du maillage)
    BvhStats stats{};
};

// Résultat d'un rayon, mêmes champs que `RtHit` (GLSL).
struct RayTracingHit
{
    float t = 0.0f;
    std::uint32_t instanceIndex = 0; // position dans instances()
    std::uint32_t instanceId = 0;
    std::uint32_t geometry = 0;
    std::uint32_t primitive = 0;     // dans la géométrie
    float u = 0.0f;
    float v = 0.0f;
    std::uint32_t triangle = 0;      // dans triangles()

    friend bool operator==(const RayTracingHit &, const RayTracingHit &) = default;
};

class RayTracingBvh
{
  public:
    // Construit la BVH du maillage et l'ajoute. Renvoie son index. Erreurs : `validateRayTracingGeometries`, kOutOfRange au-delà
    // de 2³² - 1 nœuds ou triangles au total.
    core::Result<std::uint32_t> addMesh(std::span<const RayTracingGeometry> geometries);

    // Remplace le niveau haut. kInvalidArgument : maillage inconnu, transformation refusée, identifiant au-delà de 24 bits.
    // En cas d'erreur, le niveau haut précédent reste.
    core::Result<> setInstances(std::span<const RayTracingBvhInstance> instances);

    // Données envoyées au GPU (disposition plate, voir l'en-tête du fichier).
    std::span<const BvhNode> nodes() const noexcept { return nodes_; }
    std::span<const BvhPackedTriangle> triangles() const noexcept { return triangles_; }
    std::span<const RayTracingGpuInstance> instances() const noexcept { return instances_; }
    RayTracingGpuHeader header() const noexcept;
    std::uint32_t meshNodeCount() const noexcept { return meshNodeCount_; } // nœuds des maillages (la TLAS commence ici)
    std::uint32_t tlasRoot() const noexcept { return meshNodeCount_; }
    std::span<const RayTracingBvhMesh> meshes() const noexcept { return meshes_; }
    const BvhStats &tlasStats() const noexcept { return tlasStats_; }

    // Parcours sur CPU du même tableau, même algorithme que ray_query.glsl (logiciel) : référence des tests et outils.
    std::optional<RayTracingHit> closestHit(const glm::vec3 &origin, float tMin, const glm::vec3 &direction, float tMax,
                                            std::uint32_t cullMask = 0xFF) const noexcept;
    bool anyHit(const glm::vec3 &origin, float tMin, const glm::vec3 &direction, float tMax, std::uint32_t cullMask = 0xFF) const noexcept;

  private:
    std::vector<BvhNode> nodes_; // nœuds des maillages [0, meshNodeCount_), puis ceux de la TLAS
    std::vector<BvhPackedTriangle> triangles_;
    std::vector<RayTracingGpuInstance> instances_;
    std::vector<RayTracingBvhMesh> meshes_;
    std::uint32_t meshNodeCount_ = 0;
    std::uint32_t geometryCount_ = 0;
    BvhStats tlasStats_{};
};

} // namespace orosmo::renderer
