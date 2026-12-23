// REN-30 : culling sur le CPU, sans aucune dépendance graphique. Boîtes englobantes alignées (`Aabb`), pyramide de vue extraite
// d'une matrice (`Frustum`, reverse-Z et plan lointain infini compris), taille projetée à l'écran (rejet des petits objets) et
// hiérarchie de volumes englobants (`Bvh`) parcourue contre la pyramide : un nœud entièrement dedans accepte tout son contenu sans
// autre test, un nœud entièrement dehors rejette tout son contenu.
#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::renderer
{

struct Aabb
{
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};

    glm::vec3 center() const noexcept { return (min + max) * 0.5f; }
    glm::vec3 extents() const noexcept { return (max - min) * 0.5f; } // demi-tailles
    float radius() const noexcept { return glm::length(extents()); }  // rayon de la sphère englobante centrée
    bool valid() const noexcept { return min.x <= max.x && min.y <= max.y && min.z <= max.z; }
    // Boîte vide (min > max) : neutre pour `merge`.
    static Aabb empty() noexcept;
    void merge(const Aabb &other) noexcept
    {
        min = glm::min(min, other.min);
        max = glm::max(max, other.max);
    }
    // Boîte englobant la boîte transformée (méthode d'Arvo : exacte pour les huit coins).
    Aabb transformed(const glm::mat4 &transform) const noexcept;
    // Comme `transformed`, agrandie de l'arrondi, en moitié moins de calcul : pour les milliers de boîtes d'une image.
    Aabb around(const glm::mat4 &transform) const noexcept
    {
        const glm::vec3 c = center();
        const glm::vec3 e = glm::max(c - min, max - c); // centre arrondi : la plus grande des deux moitiés
        const float *m = &transform[0][0];
        std::array<float, 4> lo; // quatre lignes : les colonnes entières se calculent ensemble
        std::array<float, 4> hi;
        for (std::size_t r = 0; r < 4; ++r)
        {
            const float middle = m[r] * c.x + m[4 + r] * c.y + m[8 + r] * c.z + m[12 + r];
            const float half = std::abs(m[r]) * e.x + std::abs(m[4 + r]) * e.y + std::abs(m[8 + r]) * e.z;
            const float reach = half + 4e-7f * (std::abs(middle) + half);
            lo[r] = middle - reach;
            hi[r] = middle + reach;
        }
        return {{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}};
    }
};

enum class CullResult : std::uint8_t
{
    kOutside,
    kIntersects,
    kInside,
};

// Pyramide de vue : plans (a, b, c, d) normalisés, intérieur où a·x + b·y + c·z + d >= 0. Extraite de la matrice vue-projection
// (Gribb-Hartmann) pour une profondeur [0, 1] : gauche, droite, bas, haut, puis les plans de profondeur z = 0 et z = w. Un plan
// dégénéré (le plan lointain d'une projection reverse-Z infinie) est omis : rien n'est rejeté au loin.
class Frustum
{
  public:
    Frustum() = default;
    static Frustum fromMatrix(const glm::mat4 &viewProjection) noexcept;

    CullResult test(const Aabb &box) const noexcept;
    // `test(box) == CullResult::kOutside`, pour les listes de milliers de boîtes.
    bool outside(const Aabb &box) const noexcept
    {
        const glm::vec3 c = box.center();
        const glm::vec3 e = box.extents();
        for (std::size_t i = 0; i < count_; ++i)
        {
            const glm::vec4 &p = planes_[i];
            const glm::vec3 n(p);
            if (glm::dot(n, c) + p.w + glm::dot(glm::abs(n), e) < 0.0f)
            {
                return true;
            }
        }
        return false;
    }
    bool contains(const glm::vec3 &point) const noexcept;
    std::span<const glm::vec4> planes() const noexcept { return {planes_.data(), count_}; }

  private:
    std::array<glm::vec4, 6> planes_{};
    std::size_t count_ = 0;
};

// Ce dont le culling a besoin d'une vue : la pyramide, la position de l'œil (distance des LOD) et l'échelle de projection pour
// la taille à l'écran.
struct CullView
{
    Frustum frustum;
    glm::vec3 eye{0.0f};
    // Direction de visée (unitaire) : la taille à l'écran se mesure à la profondeur de vue, plus prudente que la distance pour un
    // objet hors de l'axe. Nulle (vue construite à la main) : distance euclidienne.
    glm::vec3 forward{0.0f};
    // |proj[1][1]| : 1 / tan(fov / 2) en perspective, 2 / hauteur visible en orthographique.
    float projectionScale = 1.0f;
    bool orthographic = false;
    float viewportHeight = 1.0f; // pixels
    // Rayon projeté en dessous duquel un objet est rejeté (pixels) ; 0 : pas de rejet des petits objets.
    float minScreenRadius = 0.0f;
    // Distance au-delà de laquelle tout est rejeté (mètres, infini par défaut) : borne commune à tous les objets.
    float maxDistance = 0.0f; // 0 : pas de borne

    static CullView fromMatrices(const glm::mat4 &view, const glm::mat4 &projection, float viewportHeight, bool orthographic = false);
};

// Rayon projeté à l'écran (pixels) de la sphère englobant `box`, vue depuis `view`, à la profondeur de vue de son centre (borne
// prudente : jamais plus petite que le rayon apparent à la distance euclidienne). Infini si la sphère touche le plan de l'œil.
float projectedRadiusPixels(const Aabb &box, const CullView &view) noexcept;

struct CullStats
{
    std::uint32_t nodesVisited = 0;
    std::uint32_t objectsTested = 0; // objets testés un par un (ceux d'un nœud entièrement dedans ne le sont pas contre les plans)
    std::uint32_t visible = 0;
    std::uint32_t frustumCulled = 0;  // objets rejetés par la pyramide (un nœud rejeté compte tout son contenu)
    std::uint32_t smallCulled = 0;    // objets rejetés parce que trop petits à l'écran
    std::uint32_t distanceCulled = 0; // objets rejetés au-delà de maxDistance

    CullStats &operator+=(const CullStats &other) noexcept;
};

// Hiérarchie de volumes englobants sur une liste de boîtes (index = position dans la liste). Construction par coupure médiane sur
// l'axe le plus long (déterministe : même entrée, même arbre). `refit` recalcule les boîtes sans changer la topologie (objets
// mobiles) ; une construction neuve est préférable quand les objets se sont beaucoup déplacés.
class Bvh
{
  public:
    static constexpr std::uint32_t kLeafSize = 4;

    void build(std::span<const Aabb> boxes);
    void refit(std::span<const Aabb> boxes);
    void clear() noexcept;

    // Ajoute à `visible` les index des boîtes visibles (pyramide, distance, taille à l'écran), dans l'ordre de l'arbre.
    CullStats query(const CullView &view, std::span<const Aabb> boxes, std::vector<std::uint32_t> &visible) const;

    std::size_t nodeCount() const noexcept { return nodes_.size(); }
    std::size_t objectCount() const noexcept { return indices_.size(); }
    Aabb bounds() const noexcept;

  private:
    struct Node
    {
        Aabb box;
        std::uint32_t first = 0; // feuille : premier index dans indices_ ; nœud interne : enfant gauche (le droit suit le sous-arbre)
        std::uint32_t count = 0; // feuille : nombre d'objets ; 0 : nœud interne
        std::uint32_t right = 0; // nœud interne : index de l'enfant droit
        std::uint32_t total = 0; // objets du sous-arbre
    };
    std::uint32_t buildNode(std::span<const Aabb> boxes, std::uint32_t first, std::uint32_t count);
    void acceptAll(const Node &node, const CullView &view, std::span<const Aabb> boxes, std::vector<std::uint32_t> &visible,
                   CullStats &stats) const;

    std::vector<Node> nodes_;
    std::vector<std::uint32_t> indices_;
};

// Culling sans hiérarchie (référence des tests et petites listes) : mêmes règles que Bvh::query, objet par objet.
CullStats cullLinear(const CullView &view, std::span<const Aabb> boxes, std::vector<std::uint32_t> &visible);

} // namespace orosmo::renderer
