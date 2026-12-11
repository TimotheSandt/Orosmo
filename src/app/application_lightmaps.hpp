// M10 L7c-7 (REN-16, A138) : lightmaps dans `Application` (cuisson par `bakeLighting`, lecture par `loadBakedLighting`). Détail
// interne d'application.cpp, à part pour garder ses fonctions courtes (la cuisson par keyframe de L7d touche aussi ce fichier).
//
// Qui est cuit : les entités dont le `MeshRenderer` contribue (`contributeGI`), visibles, `kSingle`, dont le maillage a une
// géométrie gardée (`Application::addMesh` d'un `MeshBuilder` avec UV2 : positions, normales, UV2, index, couleur moyenne des
// sommets). Elles cachent et renvoient la lumière ; celles qui reçoivent (`receiveGI` = kLightmaps) ont une lightmap.
//
// Ordre canonique : la même scène donne les mêmes objets dans le même ordre, quel que soit l'ordre de création des entités (celui
// du stockage du monde peut changer) : récepteurs d'abord, triés par empreinte (hachage de la géométrie, compteurs,
// transformation, échelle, résolution), puis les autres de même. C'est l'ordre des objets des lightmaps (`LightmapData::objects`)
// et de l'empreinte « SCNH » : au chargement, l'objet i des lightmaps est le i-ième récepteur de la scène (G1062).
#pragma once

#include <orosmo/app/render_components.hpp>
#include <orosmo/app/scene_render_system.hpp>
#include <orosmo/core/error.hpp>
#include <orosmo/core/resources.hpp>
#include <orosmo/renderer/lightmap.hpp>
#include <orosmo/renderer/lightmap_settings.hpp>
#include <orosmo/renderer/lightmap_tracer.hpp>
#include <orosmo/renderer/shadows.hpp>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace orosmo::renderer
{
class LightmapFeature;
class LightManager;
class MeshBuilder;
class SceneRenderer;
class ShadowFeature;
} // namespace orosmo::renderer

namespace orosmo::app::detail
{

// Géométrie d'un maillage, gardée sur le CPU pour la cuisson (espace du maillage).
struct LightmapGeometry
{
    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    std::vector<glm::vec2> lightmapUvs;
    std::vector<std::uint32_t> indices;
    glm::vec3 vertexColor{1.0f}; // moyenne des couleurs des sommets (rgb) : albédo d'un maillage sans matériau
};

// Géométrie d'un constructeur avec UV2 (`MeshBuilder::enableLightmapUvs`) ; nul sans UV2 ou si elles sont invalides.
std::shared_ptr<const LightmapGeometry> lightmapGeometryOf(const renderer::MeshBuilder &builder);

// Géométries gardées, par poignée de maillage (index et génération : une poignée périmée ne retrouve rien).
class LightmapGeometries
{
  public:
    void add(core::Handle<renderer::Mesh> mesh, std::shared_ptr<const LightmapGeometry> geometry);
    std::shared_ptr<const LightmapGeometry> find(core::Handle<renderer::Mesh> mesh) const;
    // Oublie les maillages qui ne sont plus dans la réserve.
    void prune(const SceneResources &resources);

  private:
    static std::uint64_t key(core::Handle<renderer::Mesh> mesh) noexcept;
    std::unordered_map<std::uint64_t, std::shared_ptr<const LightmapGeometry>> byMesh_;
};

// Un objet qui contribue, vu de la scène, dans l'ordre canonique.
struct LightmapContributor
{
    scene::Entity entity{};
    core::Handle<renderer::Mesh> mesh{};
    std::shared_ptr<const LightmapGeometry> geometry;
    glm::mat4 transform{1.0f};
    float lightmapScale = 1.0f;
    std::uint32_t resolution = 0;
    bool receives = false; // reçoit une lightmap (`receiveGI` = kLightmaps)
    renderer::LightmapMaterial material{};

    renderer::LightmapAtlasInstance instance() const;
};

struct LightmapContributors
{
    std::vector<LightmapContributor> objects; // les `receivers` récepteurs d'abord
    std::size_t receivers = 0;
    std::size_t skipped = 0; // contribuent mais ignorés (instanciés, sans géométrie gardée, UV2 invalides…), journalisés
};

// Les objets qui contribuent (voir l'en-tête), transformations monde mises à jour avant.
LightmapContributors gatherLightmapContributors(SceneRenderSystem &system, SceneResources &resources, const LightmapGeometries &geometries);

// Cuisson préparée au début de `bakeLighting` (la scène peut changer pendant les images de la cuisson des sondes) et faite à la fin.
struct LightmapBakeJob
{
    LightmapContributors contributors;
    std::vector<renderer::LightmapLight> lights;
    std::vector<renderer::LightBakeRole> roles;
    glm::vec3 ambient{0.0f};
    renderer::LightmapSettings settings;
};

// Nul : aucun objet ne reçoit de lightmap (rien à cuire : la cuisson reste celle des sondes de L7, mêmes octets).
std::unique_ptr<LightmapBakeJob> prepareLightmapBake(SceneRenderSystem &system, SceneResources &resources,
                                                     const LightmapGeometries &geometries, const renderer::LightmapSettings &settings);

// Cuisson CPU (`bakeLightmaps`, tous les cœurs) ; erreurs de `bakeLightmaps`, préfixées.
core::Result<renderer::LightmapData> runLightmapBake(const LightmapBakeJob &job);

// Chargement : empreinte de la scène comparée à celle des données (`applyLightmaps`) ; si elles correspondent, chaque récepteur
// reçoit son `lightmapIndex` et, s'il a le programme imposé récepteur d'ombres de `shadows`, sa variante avec lightmap
// (`Mesh::setLightmapProgram`) ; sinon repli (avertissement de `applyLightmaps`, aucun index). Rend vrai si les lightmaps sont
// lues. Erreurs de `applyLightmaps`.
core::Result<bool> applySceneLightmaps(renderer::LightmapFeature &feature, renderer::LightManager *lights, const renderer::LightmapData &data,
                                       SceneRenderSystem &system, SceneResources &resources, const LightmapGeometries &geometries,
                                       const renderer::SceneRenderer &scene, renderer::ShadowFeature *shadows);

// Plus aucun index de lightmap dans les composants (`clearBakedLighting`, repli, nouvelles données).
void clearLightmapIndices(SceneRenderSystem &system);

} // namespace orosmo::app::detail
