// Système de rendu de la scène (A75.1, A73 point 3, A75.2 ; A79 lot L13) : dessine les composants de rendu
// (`render_components.hpp`) d'un `scene::World` avec un `renderer::SceneRenderer`. Utilisable seul (code bas niveau) ou par
// `app::Application`, qui l'appelle dans cet ordre à chaque image :
//
//     system->update(dt);               // transformations monde, lecteurs des modèles animés, lumières -> LightManager (envoi)
//     system->applyCamera(camera);      // caméra active de la scène, s'il y en a une
//     system->dispatch(encoder);        // skinning en compute, HORS passe : avant SceneRenderer::beginFrame (A75.2)
//     scene.beginFrame(encoder); scene.setCamera(camera);
//     system->draw(scene, camera);      // dessins (seuls, instanciés, foules)
//     scene.endFrame(...);
//
// Ressources : les composants tiennent des `core::Handle<T>` vers les réserves de `SceneResources`, qui possèdent les objets.
// Une poignée périmée est ignorée (comptée dans `SceneRenderStats::skipped`). Retirer une ressource de la réserve hors d'une
// image (entre `endFrame` et le `update` suivant) : le système oublie ses casters d'ombres et sa foule au `draw` suivant.
//
// Ombres : avec un `renderer::ShadowFeature` (facultatif), un `castShadows` inscrit des casters PAR ENTITÉ, posés à sa place
// (M10 L8b, G941) : en `kSingle`, un caster maillage (avec la boîte du maillage, rejeté des vues qu'il ne touche pas) ; pour un
// modèle animé (ou le modèle d'ombre de `setShadowLod`), un caster par dessin du modèle. Plusieurs entités qui partagent un
// maillage ou un modèle projettent donc chacune leur ombre. API-26 : en `kInstanced`, les ombres sont réunies dans deux
// `renderer::ObjectSet` (fixes, mobiles) que le plugin dessine en un appel instancié par maillage et par vue ; une entité à
// ombre dédiée a un caster à elle, posé à sa place. Un caster qu'aucune entité ne demande
// pendant un `draw` (détruite, `visible` ou `castShadows` faux, modèle passé en `kCrowd`) est retiré à la fin de ce `draw`. La
// feature lit les lumières du système (`lights()`). M10 L8c : les membres d'une foule (`kCrowd`) dont `castShadows` est vrai
// projettent par la foule elle-même (`anim::CrowdRenderer`, source de casters du plugin : un dessin instancié par vue, palettes de la
// foule) ; un membre à ombre dédiée (`dedicatedRadius` > 0) a son image à lui, cadrée sur sa pose, sans copie du modèle.
#pragma once

#include <orosmo/app/render_components.hpp>
#include <orosmo/app/resource_pool.hpp>
#include <orosmo/core/error.hpp>
#include <orosmo/renderer/camera.hpp>
#include <orosmo/renderer/light.hpp>
#include <orosmo/renderer/render_context.hpp>
#include <orosmo/renderer/scene_renderer.hpp>
#include <orosmo/scene/component.hpp>
#include <orosmo/scene/world.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace orosmo::renderer
{
class LightmapFeature;
class Mesh;
class ShadowFeature;
struct LightmapLight;
} // namespace orosmo::renderer
namespace orosmo::anim
{
class AnimatedModel;
}

namespace orosmo::app
{

// Réserves des ressources désignées par les composants. Ordre de vie : après (détruites avant) le chargeur de modèles et le
// contexte de rendu qui les ont servies ; un `SceneRenderSystem` qui les lit doit être détruit avant elles.
struct SceneResources
{
    SceneResources();
    ~SceneResources();
    SceneResources(const SceneResources &) = delete;
    SceneResources &operator=(const SceneResources &) = delete;

    ResourcePool<renderer::Mesh> meshes;
    ResourcePool<anim::AnimatedModel> animatedModels;
};

// Types des composants de rendu dans un monde.
struct RenderComponentTypes
{
    scene::ComponentType<MeshRenderer> mesh;
    scene::ComponentType<LightComponent> light;
    scene::ComponentType<CameraComponent> camera;
    scene::ComponentType<AnimatedModelComponent> animatedModel;
};

// Enregistre (ou retrouve) les quatre types sous leurs noms (`kMeshRendererName`...). Erreurs de `World::registerComponent`
// (kAlreadyExists : un type du même nom avec une autre disposition).
core::Result<RenderComponentTypes> registerRenderComponents(scene::World &world);

// Ce qu'a fait le dernier `draw` (tests, mesure).
struct SceneRenderStats
{
    std::uint32_t meshDraws = 0;        // dessins `kSingle` de maillages
    std::uint32_t instancedBatches = 0; // dessins instanciés (un par maillage `kInstanced`)
    std::uint32_t instances = 0;        // entités dessinées par ces lots
    std::uint32_t animatedDraws = 0;    // dessins `kSingle` de modèles animés
    std::uint32_t modelDraws = 0;       // API-26 : appels de dessin de ces modèles (un par nœud et primitive)
    std::uint32_t crowds = 0;           // foules dessinées (une par modèle `kCrowd`)
    std::uint32_t crowdAgents = 0;
    std::uint32_t lights = 0;           // lumières envoyées par le dernier `update` (ambiante non comptée ; objets lumineux compris)
    std::uint32_t skipped = 0;          // poignée vide ou périmée, clip hors limites, foule non prise en charge
    std::uint32_t shadowCasters = 0;    // casters inscrits par le système (une entité `kInstanced` compte pour un)
    std::uint32_t instancedCasters = 0; // API-26 : entités `kInstanced` dont l'ombre est dessinée par instances
    std::uint32_t crowdCasters = 0;     // M10 L8c : membres de foules qui projettent (compris dans `shadowCasters`)
    std::uint32_t crowdLodAgents = 0;   // ANIM-07 : membres de foules dessinés par un niveau de détail réduit (`setCrowdLod`)
    // API-40 : entités visibles qui brillent, vues par le dernier `update` : lueur propre (`glow`, `kSingle`) ou modèle dont un
    // matériau émet (sans lueur qui le remplace). Lu par le bloom automatique de l'application (`Application::setBloom`).
    std::uint32_t glowing = 0;
    // M10 L5 (REN-43) : lumières faites par le dernier `update` pour les objets lumineux (`emissiveLights`, comptées dans `lights`),
    // objets ramenés à une ponctuelle et objets sans lumière, faute de budget (`setEmissiveLightBudget`).
    std::uint32_t emissiveLights = 0;
    std::uint32_t emissiveReduced = 0;
    std::uint32_t emissiveDropped = 0;
};

// ANIM-07 : un niveau de détail d'une foule (`SceneRenderSystem::setCrowdLod`) : un autre modèle de la réserve, montré à partir de
// `distance` mètres de la caméra.
struct CrowdLodLevel
{
    core::Handle<anim::AnimatedModel> model{};
    float distance = 0.0f;
};

class SceneRenderSystem
{
  public:
    // `world`, `resources` et `context` doivent survivre au système ; `shadows` (facultatif) aussi. Enregistre les types de
    // composants dans `world` (registerRenderComponents) et crée le gestionnaire de lumières.
    static core::Result<std::unique_ptr<SceneRenderSystem>> create(const renderer::RenderContext &context, scene::World &world,
                                                                   SceneResources &resources, renderer::ShadowFeature *shadows = nullptr);
    ~SceneRenderSystem();
    SceneRenderSystem(const SceneRenderSystem &) = delete;
    SceneRenderSystem &operator=(const SceneRenderSystem &) = delete;

    // Avant l'image : `World::updateTransforms`, lecteurs des modèles `kSingle` avancés de `dt` secondes (une fois par modèle),
    // lumières du monde recopiées dans `lights()` puis envoyées si elles ont changé. kInvalidArgument : `dt` non fini.
    core::Result<> update(float dt);
    // Recopie la première caméra active du monde (position, direction, haut, champ, plans) dans `camera` ; faux s'il n'y en a pas
    // (`camera` inchangée). L'aspect reste celui de `camera`.
    bool applyCamera(renderer::Camera &camera) const;
    // Skinning GPU des modèles `kSingle` dessinés (une fois par modèle), hors passe : avant `SceneRenderer::beginFrame`.
    core::Result<> dispatch(rhi::CommandEncoder &encoder);
    // Dessins de l'image, entre `SceneRenderer::setCamera` et `endFrame`.
    core::Result<SceneRenderStats> draw(renderer::SceneRenderer &scene, const renderer::Camera &camera);
    // API-26 (préchauffage) : au prochain `draw`, avant les dessins, ces maillages sont préparés comme s'ils allaient être dessinés en
    // `kInstanced` : entrée de l'InstanceRenderer, pipeline de la passe de la scène, pipelines des vues d'ombre. Leur première
    // entité ne compile alors plus rien. Un maillage qui ne s'instancie pas ou un échec est passé (journalisé).
    void prepare(std::span<const core::Handle<renderer::Mesh>> meshes);
    // M10 L5 (REN-43) : objets lumineux qui éclairent les autres (`MeshRenderer::emissiveLighting`,
    // `AnimatedModelComponent::emissiveLighting`).
    // À chaque `update`, leurs lumières (renderer::glowLights : surfaces de REN-42, ponctuelles ; sans ombre) sont ajoutées APRÈS
    // celles des composants `LightComponent`, dans la limite de ce budget (défaut renderer::kDefaultGlowLightBudget ; 0 : aucune) :
    // une lumière par objet d'abord, par puissance décroissante, puis la forme complète si le budget le permet, sinon une ponctuelle.
    void setEmissiveLightBudget(std::uint32_t lights) noexcept;
    // G1484 : les foules entrent dans la pré-passe de profondeur (`anim::CrowdRenderer::setDepthPrepass`). Défaut : non.
    void setCrowdDepthPrepass(bool enabled) noexcept;
    bool crowdDepthPrepass() const noexcept;
    std::uint32_t emissiveLightBudget() const noexcept;
    // M10 L7c-7 (REN-16) : lightmaps lues par les dessins `kSingle`. Avec un plugin (non nul, il doit survivre au système ou être
    // retiré avant), chaque dessin d'une entité qui contribue (`MeshRenderer::contributeGI`, `receiveGI` = kLightmaps) règle la
    // lightmap de son maillage sur `MeshRenderer::lightmapIndex` (`LightmapFeature::assign`) ; les autres dessins `kSingle` n'en ont
    // pas (`Mesh::clearLightmap` : un maillage partagé ne garde pas celle d'un autre). Nul (défaut) : aucun maillage n'est touché.
    void setLightmaps(const renderer::LightmapFeature *lightmaps) noexcept;
    // M10 L7c-8 : places des dessins d'une entité modèle `kSingle` qui contribue (`AnimatedModelComponent::contributeGI`,
    // `receiveGI` = kLightmaps) : `objects[i]` est l'objet des lightmaps du dessin i de son `RenderModel` (`items()`), kNoLightmap :
    // aucun. Elles valent pour CE modèle dessinable (`model`, et l'objet `RenderModel` qu'il a maintenant) : si le composant en
    // montre un autre (niveau de détail) ou si le modèle a été reconstruit (`AnimatedModel::rebuild`), l'entité est dessinée sans
    // lightmap. Avec un plugin (`setLightmaps`), chaque dessin de chaque modèle `kSingle` règle la lightmap de son maillage
    // (ou la retire : un modèle partagé ne garde pas celle d'une autre entité). `clearModelLightmaps` les oublie toutes.
    void setModelLightmaps(scene::Entity entity, core::Handle<anim::AnimatedModel> model, std::vector<std::uint32_t> objects);
    void clearModelLightmaps() noexcept;
    // ANIM-07 : niveaux de détail des foules. Au `draw`, un membre `kCrowd` du modèle `model` à `levels[i].distance` mètres ou plus
    // de la caméra (et moins que le niveau suivant) est dessiné par la foule de `levels[i].model` (son `CrowdRenderer`, son ombre),
    // avec le clip de même nom, au même temps ; il revient au niveau plus détaillé 5 % en deçà de la distance (pas d'oscillation).
    // Chaque niveau devient un niveau de `model` (`AnimatedModel::useClipsOf` : ses clips de mêmes noms, étirés à la même durée,
    // ou ceux de `model` sur un squelette aux mêmes noms d'os). `{}` les retire. Erreurs (rien ne change : tous les niveaux sont
    // préparés par `AnimatedModel::prepareClipsOf` avant d'en changer un) : kNotFound (poignée périmée), kInvalidArgument
    // (distances non finies ou non croissantes, modèle donné deux fois, niveau qui ne peut pas jouer les clips de `model` : message
    // de `useClipsOf` ; niveau dont les clips devraient être étirés alors qu'il sert déjà à une autre foule, comme niveau ou comme
    // modèle : ses clips ne tomberaient plus au même temps pour elle). Un niveau retiré de la réserve retire les niveaux de
    // `model`. Un clip reçu après cet appel, par `model` ou par le niveau, est cherché par nom sur le niveau (la foule d'un modèle
    // qui a reçu des clips est refaite) ; s'il n'y est pas, le membre qui le joue reste dessiné par `model`.
    core::Result<> setCrowdLod(core::Handle<anim::AnimatedModel> model, std::vector<CrowdLodLevel> levels);
    std::span<const std::uint32_t> modelLightmaps(scene::Entity entity) const noexcept; // vide : aucune
    // M10 L7c-7 : lumières de la scène pour la cuisson des lightmaps, lues des composants (`LightComponent`, transformations monde à
    // jour), dans leur ordre : une `LightmapLight` par lumière allumée et cuite (Mixed ou Baked, `sourceRadius` et `sourceAngle`
    // compris) et son rôle dans `roles` ; les lumières Realtime ne sont pas rendues. `ambient` : couleur × intensité de la dernière
    // lumière ambiante allumée (0 sans elle). Les lumières des objets lumineux (M10 L5) ne sont pas cuites.
    void lightmapLights(std::vector<renderer::LightmapLight> &lights, std::vector<renderer::LightBakeRole> &roles,
                        glm::vec3 &ambient) const;

    renderer::LightManager &lights() noexcept;
    const RenderComponentTypes &types() const noexcept;
    const SceneRenderStats &stats() const noexcept;
    scene::World &world() const noexcept;

    struct Impl;

  private:
    explicit SceneRenderSystem(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace orosmo::app
