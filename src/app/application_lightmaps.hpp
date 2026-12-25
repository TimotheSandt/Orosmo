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
//
// M10 L7c-8 : modèles (`AnimatedModelComponent::contributeGI`). Un objet par DESSIN du modèle (nœud × primitive,
// `RenderModel::items()`) : sa géométrie est celle de la primitive gardée par `AnimatedModel::model()` (celle que dessine le
// `RenderModel` : aplatie si le fichier n'a pas de normales), sa transformation celle de l'entité × celle du nœud, son matériau
// la couleur moyenne du sien. Deux entités du même modèle, ou deux nœuds de la même primitive, donnent des objets distincts : une
// place d'atlas par (entité, dessin). Un dessin dont la primitive n'a pas d'UV2 dans [0, 1]² cache et renvoie la lumière sans
// recevoir de lightmap. Un modèle animé (skin ou animation), en foule ou caché est ignoré. Les objets des formes et des modèles
// sont triés ensemble, par empreinte.
//
// M10 bis (G1090) : la géométrie d'un dessin de modèle lu d'un fichier d'objet porte l'empreinte de ses sources
// (`assets::MeshPrimitive::sourceFingerprint`, la même lue des sources ou d'un `.asset` compilé) : l'empreinte de l'objet
// (`LightmapContributor::fingerprint`) la prend à la place du hachage de la géométrie et des compteurs. Un éclairage cuit par
// `orosmo bake` (version debug, qui lit les sources) est ainsi lu par la version finale (qui lit les `.asset`, sommets réordonnés et
// quantifiés), et inversement. Le reste de l'empreinte (transformation, échelle, résolution) est inchangé.
#pragma once

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/app/render_components.hpp>
#include <orosmo/assets/model.hpp>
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
class RenderContext;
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
    // M10 bis (G1090) : empreinte des sources (primitive d'un fichier d'objet) : remplace celle de la géométrie ci-dessus.
    std::optional<assets::GeometryFingerprint> source;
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

// M10 L7c-8 : vrai si le modèle ne peut pas porter de lightmap : il bouge (un skin, ou une animation, comme `isAnimated` des
// fichiers d'objet).
bool lightmapModelMoves(const assets::Model &model) noexcept;
// Dessins du modèle dont la primitive a des UV2 utilisables (une par sommet, dans [0, 1]²) : ceux qui peuvent recevoir une lightmap.
std::size_t lightmapModelItems(const anim::AnimatedModel &model);

inline constexpr std::size_t kNoModelItem = static_cast<std::size_t>(-1);

// Un objet qui contribue, vu de la scène, dans l'ordre canonique.
struct LightmapContributor
{
    scene::Entity entity{};
    core::Handle<renderer::Mesh> mesh{};       // une forme (`MeshRenderer`) ; nul pour un dessin de modèle
    core::Handle<anim::AnimatedModel> model{}; // M10 L7c-8 : un dessin de modèle (`AnimatedModelComponent`)
    std::size_t item = kNoModelItem;           // son dessin dans `RenderModel::items()`
    std::shared_ptr<const LightmapGeometry> geometry;
    glm::mat4 transform{1.0f};
    float lightmapScale = 1.0f;
    std::uint32_t resolution = 0;
    bool receives = false; // reçoit une lightmap (`receiveGI` = kLightmaps)
    renderer::LightmapMaterial material{};

    renderer::LightmapAtlasInstance instance() const;
    // Empreinte de l'objet (`renderer::lightmapSceneFingerprint` de son instance ; M10 bis, G1090 : géométrie et compteurs pris de
    // `geometry->source` quand elle existe). Celle de l'ordre canonique, de la cuisson et du chargement.
    renderer::LightmapObjectFingerprint fingerprint() const;
};

struct LightmapContributors
{
    std::vector<LightmapContributor> objects; // les `receivers` récepteurs d'abord
    std::size_t receivers = 0;
    std::size_t skipped = 0;       // contribuent mais ignorés (instanciés, sans géométrie gardée, UV2 invalides…), journalisés
    std::size_t skippedModels = 0; // M10 L7c-8 : modèles ignorés (animés, en foule), journalisés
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

// Cuisson (`bakeLightmaps`) : traceur CPU sur tous les cœurs, ou GPU selon `job.settings.lightmapper` (M10 bis L14,
// `makeLightmapTracer` : `context` nul ou GPU sans compute : CPU, avec un message) ; durée et traceur journalisés. Erreurs de
// `bakeLightmaps`, préfixées.
core::Result<renderer::LightmapData> runLightmapBake(const LightmapBakeJob &job, renderer::RenderContext *context = nullptr);

// Chargement : empreinte de la scène comparée à celle des données (`applyLightmaps`) ; si elles correspondent, chaque récepteur
// reçoit son `lightmapIndex` et, s'il a le programme imposé récepteur d'ombres de `shadows`, sa variante avec lightmap
// (`Mesh::setLightmapProgram`) ; sinon repli (avertissement de `applyLightmaps`, aucun index). Rend vrai si les lightmaps sont
// lues. Erreurs de `applyLightmaps`. M10 L7c-8 : les dessins des modèles reçoivent leur place par
// `SceneRenderSystem::setModelLightmaps`, et leur modèle la variante avec lightmap de ses programmes
// (`RenderModel::setLightmapDefines` ; un échec de compilation est journalisé, le modèle garde alors ses programmes).
core::Result<bool> applySceneLightmaps(renderer::LightmapFeature &feature, renderer::LightManager *lights,
                                       const renderer::LightmapData &data, SceneRenderSystem &system, SceneResources &resources,
                                       const LightmapGeometries &geometries, const renderer::SceneRenderer &scene,
                                       renderer::ShadowFeature *shadows);

// Plus aucun index de lightmap dans les composants ni de place de modèle (`clearBakedLighting`, repli, nouvelles données).
void clearLightmapIndices(SceneRenderSystem &system);

} // namespace orosmo::app::detail
