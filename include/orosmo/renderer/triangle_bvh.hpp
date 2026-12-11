// M10 L7c-3 (REN-16) : BVH de triangles sur CPU, pour la cuisson des lightmaps et, plus tard, un traceur GPU (EXT-03) qui
// parcourra la même structure en GLSL depuis des storage buffers. Indépendante du traceur de lightmaps (lightmap_tracer.hpp).
//
// Construction : BVH2, SAH binnée (Wald 2007 : 16 cases sur chacun des trois axes, coût de traversée 1 pour un test de triangle),
// feuilles de 4 triangles au plus (sauf centres confondus ou profondeur kBvhMaxDepth atteinte), sur un seul thread, dans un ordre
// fixe, avec une partition écrite ici (pas std::partition, dont l'ordre change d'une bibliothèque standard à l'autre) : même arbre,
// octet pour octet, sur toutes les plateformes et quel que soit le nombre de threads (règle 9).
//
// Disposition plate (petit-boutiste, std430 sans remplissage) :
//   - `nodes()` : BvhNode de 32 octets, la racine en 0. `count` = 0 : nœud interne, enfants `first` et `first + 1` ; sinon feuille
//     de `count` triangles à partir de `first` dans `triangles()`. Boîtes agrandies d'un rien (élagage conservateur malgré l'arrondi).
//     GLSL : `struct BvhNode { vec3 lo; uint first; vec3 hi; uint count; };`
//   - `triangles()` : BvhPackedTriangle de 48 octets dans l'ordre des feuilles : sommet 0 et deux arêtes (Möller-Trumbore),
//     identifiant de primitive (index dans le tableau donné à `build`), identifiant d'objet et masque.
//     GLSL : `struct BvhTriangle { vec3 v0; uint primitive; vec3 e1; uint object; vec3 e2; uint mask; };`
//
// Requêtes : intersection la plus proche (closest hit) et test d'occlusion (any hit), double face, pour 0 < t < tMax ; un triangle
// n'est vu que si `triangle.mask & ray.mask` est non nul. À distance égale, la plus petite primitive gagne : la BVH rend exactement
// ce que rend la recherche brute (`bvhClosestHitBruteForce`), même test de triangle, mêmes flottants.
#pragma once

#include "orosmo/core/error.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace orosmo::renderer
{

inline constexpr std::uint32_t kBvhMaxLeafSize = 4;
inline constexpr std::uint32_t kBvhMaxDepth = 60; // pile de parcours de 64 entrées suffisante (GLSL compris)
inline constexpr std::uint32_t kBvhAllMask = 0xFFFFFFFFu;

// Triangle donné à la construction, en espace monde.
struct BvhTriangle
{
    std::array<glm::vec3, 3> positions{};
    std::uint32_t object = 0;          // identifiant libre (objet d'origine), rendu dans BvhHit
    std::uint32_t mask = kBvhAllMask;  // vu par les rayons dont le masque le croise
};

struct BvhNode
{
    glm::vec3 lo{0.0f};
    std::uint32_t first = 0;
    glm::vec3 hi{0.0f};
    std::uint32_t count = 0;
};
static_assert(sizeof(BvhNode) == 32, "BvhNode : 32 octets (std430 : vec3 + uint, deux fois)");

struct BvhPackedTriangle
{
    glm::vec3 v0{0.0f};
    std::uint32_t primitive = 0;
    glm::vec3 e1{0.0f};
    std::uint32_t object = 0;
    glm::vec3 e2{0.0f};
    std::uint32_t mask = kBvhAllMask;
};
static_assert(sizeof(BvhPackedTriangle) == 48, "BvhPackedTriangle : 48 octets (std430 : vec3 + uint, trois fois)");

// Rayon : t est mesuré en longueurs de `direction` (unitaire ou non).
struct BvhRay
{
    glm::vec3 origin{0.0f};
    float tMax = std::numeric_limits<float>::infinity();
    glm::vec3 direction{0.0f, 0.0f, 1.0f};
    std::uint32_t mask = kBvhAllMask;
};

struct BvhHit
{
    float t = 0.0f;
    std::uint32_t primitive = 0; // index dans les triangles donnés à `build`
    std::uint32_t object = 0;
    float u = 0.0f; // barycentriques : point = (1 - u - v) p0 + u p1 + v p2
    float v = 0.0f;

    friend bool operator==(const BvhHit &, const BvhHit &) = default;
};

struct BvhStats
{
    std::uint32_t nodes = 0;
    std::uint32_t leaves = 0;
    std::uint32_t depth = 0;       // profondeur maximale (racine : 1)
    std::uint32_t maxLeafSize = 0; // triangles de la plus grosse feuille
};

class TriangleBvh
{
  public:
    // kInvalidArgument : un sommet non fini, ou 2³² - 1 triangles ou plus. Sans triangle : BVH vide (aucun rayon ne touche).
    static core::Result<TriangleBvh> build(std::span<const BvhTriangle> triangles);

    // Lecture seule : sûres depuis plusieurs threads à la fois.
    std::optional<BvhHit> closestHit(const BvhRay &ray) const noexcept;
    bool anyHit(const BvhRay &ray) const noexcept;

    std::span<const BvhNode> nodes() const noexcept { return nodes_; }
    std::span<const BvhPackedTriangle> triangles() const noexcept { return triangles_; }
    const BvhStats &stats() const noexcept { return stats_; }

  private:
    std::vector<BvhNode> nodes_;
    std::vector<BvhPackedTriangle> triangles_;
    BvhStats stats_{};
};

// M10 bis L7 (EXT-03) : BVH de boîtes, même construction (SAH binnée, mêmes feuilles, même ordre) que `TriangleBvh::build` sur les
// boîtes données au lieu de celles des triangles : niveau haut (instances) de la BVH à deux niveaux du tracé logiciel
// (ray_tracing_bvh.hpp). `nodes` : même disposition que `TriangleBvh::nodes` (une feuille désigne `count` positions à partir de
// `first` dans `order`) ; `order[k]` : index de la boîte placée en position k.
struct BvhBounds
{
    glm::vec3 lo{0.0f};
    glm::vec3 hi{0.0f};
};

struct BoxBvh
{
    std::vector<BvhNode> nodes;
    std::vector<std::uint32_t> order;
    BvhStats stats{};
};

// kInvalidArgument : une boîte non finie ou renversée (lo > hi), ou 2³² - 1 boîtes ou plus. Sans boîte : arbre vide.
core::Result<BoxBvh> buildBoxBvh(std::span<const BvhBounds> boxes);

// Référence des tests : intersection la plus proche par une recherche brute (même test de triangle, même règle d'égalité).
std::optional<BvhHit> bvhClosestHitBruteForce(std::span<const BvhTriangle> triangles, const BvhRay &ray) noexcept;

} // namespace orosmo::renderer
