// Construction de maillages (A75.5, M8-L11) : sommets et triangles décrits par position, normale, uv et couleur, tangentes calculées
// pour la disposition PBR (`kPbrVertexAttributeSizes`), boîte et plan prêts à l'emploi. Produit une `MeshData` (ou directement un
// `Mesh`) ; ne touche pas au GPU avant `create`. Les faces avant sont dans le sens anti-horaire (glTF, `Mesh::frontFace`).
//
// UV2 des lightmaps (M10 L7c-1), seulement sur demande (`enableLightmapUvs`, AVANT d'ajouter les formes) : chaque forme découpe sa
// surface en charts analytiques (boîte : une par face ; plan : une ; sphère : une demi-bande de latitude par bande et par côté,
// trapèze à la taille de la bande), mesurés en mètres. `build` les range dans [0, 1]² sur des étagères (plus hautes d'abord),
// à la même échelle pour toutes (même densité de texels), avec une marge : `packMargin` texels entre deux charts et la moitié au
// bord, pour un atlas de `resolution` texels. Une boîte cubique donne 3 x 2 faces. Les UV2 vont dans `MeshData::lightmapUvs`
// (second flux de sommets) : la disposition choisie (kColored, kPbr) ne change pas. Sans `enableLightmapUvs`, rien ne change.
// Mêmes appels, mêmes UV2 (pas d'état global ; la sphère calcule ses points avec std::sin et std::cos, comme sans UV2).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

// Disposition des sommets produite par le constructeur.
enum class MeshLayout : std::uint8_t
{
    kColored, // position 3, normale 3, couleur 3 : programme par défaut de la scène (mesh.vert / mesh.frag)
    kPbr,     // position 3, normale 3, uv 2, tangente 4 (w = signe), couleur 4 : mesh_pbr.vert (`kPbrVertexAttributeSizes`)
};

struct MeshVertex
{
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 color{1.0f};
};

class MeshBuilder
{
  public:
    explicit MeshBuilder(MeshLayout layout = MeshLayout::kPbr) : layout_(layout) {}

    MeshBuilder &setName(std::string name)
    {
        name_ = std::move(name);
        return *this;
    }
    // M10 L7c-1 : UV2 analytiques des formes ajoutées ensuite (voir l'en-tête). `packMargin` >= 1, `resolution` >= 4 x packMargin.
    MeshBuilder &enableLightmapUvs(std::uint32_t packMargin = 2, std::uint32_t resolution = 64);
    bool lightmapUvsEnabled() const noexcept { return lightmapUvs_; }
    // Sommet avec son UV2 donnée telle quelle (dans [0, 1]², rien n'est rangé) ; un maillage fait ainsi ne mêle pas de formes.
    std::uint32_t addVertex(const MeshVertex &vertex, const glm::vec2 &lightmapUv);
    // UV2 finales, une par sommet. kInvalidArgument : UV2 non demandées, un sommet sans UV2 (ajouté avant `enableLightmapUvs` ou
    // par `addVertex(vertex)`), formes mêlées à des UV2 données, réglages hors plage.
    core::Result<std::vector<glm::vec2>> lightmapUvs() const;
    // Ajoute un sommet ; renvoie son index.
    std::uint32_t addVertex(const MeshVertex &vertex);
    MeshBuilder &addTriangle(std::uint32_t a, std::uint32_t b, std::uint32_t c);
    // Quadrilatère a b c d (anti-horaire vu de l'avant) : triangles (a, b, c) et (a, c, d).
    MeshBuilder &addQuad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d);
    // Boîte de demi-côtés `halfExtents` centrée en `center` : 24 sommets (normales et uv par face), faces tournées vers l'extérieur.
    MeshBuilder &addBox(const glm::vec3 &halfExtents, const glm::vec4 &color = glm::vec4(1.0f), const glm::vec3 &center = glm::vec3(0.0f));
    // Même boîte, une couleur par face, dans l'ordre +X, -X, +Y, -Y, +Z, -Z (A79 L14 : cube du programme de départ).
    MeshBuilder &addBox(const glm::vec3 &halfExtents, const std::array<glm::vec4, 6> &faceColors,
                        const glm::vec3 &center = glm::vec3(0.0f));
    // Plan horizontal (normale +Y) de taille `size` (X, Z) centré en `center`, uv de 0 à `uvScale`.
    MeshBuilder &addPlane(const glm::vec2 &size, const glm::vec4 &color = glm::vec4(1.0f), const glm::vec3 &center = glm::vec3(0.0f),
                          const glm::vec2 &uvScale = glm::vec2(1.0f));

    // Ellipsoïde de demi-axes `radii` centré en `center` : `rings` bandes de latitude (>= 2) et `segments` tranches (>= 3).
    MeshBuilder &addSphere(const glm::vec3 &radii, const glm::vec4 &color = glm::vec4(1.0f), const glm::vec3 &center = glm::vec3(0.0f),
                           std::uint32_t rings = 16, std::uint32_t segments = 24);

    MeshLayout layout() const noexcept { return layout_; }
    std::size_t vertexCount() const noexcept { return vertices_.size(); }
    std::size_t indexCount() const noexcept { return indices_.size(); }
    const std::vector<MeshVertex> &vertices() const noexcept { return vertices_; }
    const std::vector<std::uint32_t> &indices() const noexcept { return indices_; }

    // Données entrelacées de la disposition choisie (tangentes calculées pour kPbr) ; avec `enableLightmapUvs`, `lightmapUvs` aussi.
    // kInvalidArgument sans triangle, si le nombre d'index n'est pas un multiple de 3, si un index dépasse les sommets, ou les
    // erreurs de `lightmapUvs`.
    core::Result<MeshData> build() const;
    // `build`, puis `Mesh::create`.
    core::Result<Mesh> create(rhi::Device &device) const;

    // Tangentes par sommet (xyz unitaire orthogonal à la normale, w = ±1 : signe de la bitangente, glTF) accumulées sur les
    // triangles puis orthonormalisées (Gram-Schmidt). Un sommet sans direction d'uv exploitable reçoit une tangente perpendiculaire
    // quelconque à sa normale (déterministe). Tailles : positions, normales et uv de même longueur.
    static std::vector<glm::vec4> computeTangents(std::span<const glm::vec3> positions, std::span<const glm::vec3> normals,
                                                  std::span<const glm::vec2> uvs, std::span<const std::uint32_t> indices);

  private:
    // Chart analytique : boîte de ses coordonnées locales (mètres).
    struct Chart
    {
        glm::vec2 min{0.0f};
        glm::vec2 max{0.0f};
    };
    static constexpr std::uint32_t kNoUv2 = 0;
    static constexpr std::uint32_t kGivenUv2 = 0xFFFFFFFFu;
    std::uint32_t beginChart();
    // Ajoute un sommet du chart `chart` (indice de beginChart) aux coordonnées locales `local` (mètres).
    std::uint32_t addChartVertex(const MeshVertex &vertex, std::uint32_t chart, const glm::vec2 &local);
    void addSphereBands(const glm::vec3 &radii, const glm::vec4 &color, const glm::vec3 &center, std::uint32_t rings,
                        std::uint32_t segments);

    MeshLayout layout_;
    std::string name_ = "mesh";
    std::vector<MeshVertex> vertices_;
    std::vector<std::uint32_t> indices_;
    // M10 L7c-1 : par sommet, coordonnées locales de son chart (ou UV2 donnée) et chart + 1 (kNoUv2 : aucune, kGivenUv2 : donnée).
    bool lightmapUvs_ = false;
    std::uint32_t packMargin_ = 2;
    std::uint32_t resolution_ = 64;
    std::vector<glm::vec2> uv2_;
    std::vector<std::uint32_t> uv2Chart_;
    std::vector<Chart> charts_;
};

} // namespace orosmo::renderer
