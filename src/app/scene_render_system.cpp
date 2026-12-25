// Système de rendu des composants de la scène (A79 lot L13) : voir include/orosmo/app/scene_render_system.hpp.
#include <orosmo/app/scene_render_system.hpp>

#include <orosmo/anim/animated_model.hpp>
#include <orosmo/anim/clip.hpp>
#include <orosmo/anim/crowd.hpp>
#include <orosmo/anim/pose.hpp>
#include <orosmo/assets/render_model.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/renderer/area_light.hpp>
#include <orosmo/renderer/culling.hpp>
#include <orosmo/renderer/glow_light.hpp>
#include <orosmo/renderer/instance_batch.hpp>
#include <orosmo/renderer/instance_renderer.hpp>
#include <orosmo/renderer/lightmap_feature.hpp>
#include <orosmo/renderer/lightmap_tracer.hpp>
#include <orosmo/renderer/material.hpp>
#include <orosmo/renderer/mesh.hpp>
#include <orosmo/renderer/object_set.hpp>
#include <orosmo/renderer/shadow_feature.hpp>
#include <orosmo/renderer/texture.hpp>
#include <orosmo/scene/transform.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace orosmo::app
{

namespace
{

using core::ErrorCode;
using core::makeError;

template <typename T> std::uint64_t keyOf(core::Handle<T> handle) noexcept
{
    return (static_cast<std::uint64_t>(handle.index) << 32) | handle.generation;
}

std::uint64_t entityKey(scene::Entity entity) noexcept { return (static_cast<std::uint64_t>(entity.generation) << 32) | entity.index; }

// M10 L8 (G621) : sphère (repère du modèle) qui cadre l'ombre dédiée d'un modèle animé : celle de sa pose actuelle (boîtes par os,
// pose_bounds.hpp), au lieu de la sphère au repos : une animation (ou un niveau de `setShadowLod` plus grand) n'est plus coupée.
// `radius` nul : pas d'ombre dédiée, rendu tel quel.
// Sans modèle (poignée périmée, revue de la PR #85) : la sphère donnée, telle quelle.
std::pair<core::Vec3, float> posedSphere(anim::AnimatedModel *model, const core::Vec3 &center, float radius)
{
    if (model == nullptr || !(radius > 0.0f))
        return {center, radius};
    const renderer::Aabb box = model->poseBounds();
    if (!box.valid())
        return {center, radius};
    return {box.center(), std::max(box.radius(), 0.01f)};
}

glm::mat4 worldMatrix(const scene::Transform &transform) { return scene::relativeMatrix(transform, core::WorldPosition{}); }

// API-26 : matrice du dessin d'un maillage : celle de l'entité, puis la taille propre du dessin (`MeshRenderer::size`).
glm::mat4 drawMatrix(const glm::mat4 &world, const core::Vec3 &size)
{
    return size == core::Vec3(1.0f) ? world : glm::scale(world, glm::vec3(size));
}

// Vecteur local tourné par la partie linéaire monde de l'entité, normalisé ; `fallback` s'il est nul ou non fini.
glm::vec3 rotated(const scene::Transform &transform, const core::Vec3 &local, const glm::vec3 &fallback)
{
    const glm::dvec3 v = transform.worldLinear * glm::dvec3(local);
    const double length = glm::length(v);
    if (!(length > 0.0) || !std::isfinite(length))
        return fallback;
    return glm::vec3(v / length);
}

renderer::Light toLight(const LightComponent &c, const scene::Transform &t)
{
    const glm::vec3 position(t.worldPosition);
    const glm::vec3 direction = rotated(t, c.direction, {0.0f, -1.0f, 0.0f});
    renderer::Light light;
    switch (c.type)
    {
        case renderer::LightType::kPoint:
            light = renderer::pointLight({.position = position, .color = c.color, .intensity = c.intensity, .range = c.range});
            break;
        case renderer::LightType::kSpot:
            light = renderer::spotLight({.position = position,
                                         .direction = direction,
                                         .color = c.color,
                                         .intensity = c.intensity,
                                         .range = c.range,
                                         .outerAngleDegrees = c.outerAngleDegrees,
                                         .innerAngleDegrees = c.innerAngleDegrees});
            break;
        case renderer::LightType::kRect:
            light = renderer::rectLight({.position = position,
                                         .direction = direction,
                                         .widthAxis = rotated(t, c.widthAxis, {1.0f, 0.0f, 0.0f}),
                                         .width = c.width,
                                         .height = c.height,
                                         .color = c.color,
                                         .intensity = c.intensity,
                                         .range = c.range,
                                         .twoSided = c.twoSided});
            break;
        case renderer::LightType::kDisk:
            light = renderer::diskLight({.position = position,
                                         .direction = direction,
                                         .radius = c.width * 0.5f,
                                         .color = c.color,
                                         .intensity = c.intensity,
                                         .range = c.range,
                                         .twoSided = c.twoSided});
            break;
        default:
            light = renderer::directionalLight({.direction = direction, .color = c.color, .intensity = c.intensity});
            break;
    }
    const renderer::ShadowMode mode = c.shadowCached ? renderer::ShadowMode::kCached : renderer::ShadowMode::kDynamic;
    light.shadowMode = c.castShadows ? mode : renderer::ShadowMode::kNone;
    // M10 L7 : mode de la lumière dans l'éclairage précalculé (rôle `renderer::lightBakeRole` rendu par mobilité et mode d'ombre).
    switch (c.lightMode)
    {
        case renderer::LightBakeRole::kIndirect:
            light.mobility = renderer::LightMobility::kStationary;
            break;
        case renderer::LightBakeRole::kFull:
            light.mobility = renderer::LightMobility::kStatic;
            light.shadowMode = renderer::ShadowMode::kBaked;
            break;
        case renderer::LightBakeRole::kNone:
            break;
    }
    light.bakedPath = c.bakedPath && c.lightMode != renderer::LightBakeRole::kNone; // M10 L7d
    return light;
}

bool sameLight(const renderer::Light &a, const renderer::Light &b)
{
    return a == b && a.shadowMode == b.shadowMode && a.mobility == b.mobility && a.bakedPath == b.bakedPath;
}

// M10 L5 (REN-43) : émission d'un dessin, comme ses shaders la montrent : la lueur seule pour un maillage sans matériau PBR
// (mesh.frag l'ajoute), ou quand elle remplace celle du matériau (`glow.w` > 0, mesh_pbr.frag) ; sinon le facteur d'émission du
// matériau, multiplié par la couleur moyenne de sa carte d'émission quand elle est connue (`Texture::average`, sinon 1 : G931).
glm::vec3 drawEmission(const renderer::PbrMaterial *material, const core::Vec4 &glow)
{
    if (material == nullptr || glow.w > 0.0f)
        return {glow.x, glow.y, glow.z};
    glm::vec3 emission = material->params().emissive;
    if (const auto &map = material->desc().maps[static_cast<std::size_t>(renderer::PbrMap::kEmissive)]; map && map->average())
        emission *= glm::vec3(*map->average());
    return emission;
}

bool emitsLight(const glm::vec3 &emission) { return emission.x > 0.0f || emission.y > 0.0f || emission.z > 0.0f; }

} // namespace

SceneResources::SceneResources() = default;
SceneResources::~SceneResources()
{
    // Les modèles animés d'abord (leurs RenderModel peuvent partager des textures avec des maillages), puis les maillages.
    animatedModels.clear();
    meshes.clear();
}

core::Result<RenderComponentTypes> registerRenderComponents(scene::World &world)
{
    RenderComponentTypes types;
    auto mesh = world.registerComponent<MeshRenderer>(std::string(kMeshRendererName));
    if (!mesh)
        return std::unexpected(mesh.error());
    auto light = world.registerComponent<LightComponent>(std::string(kLightComponentName));
    if (!light)
        return std::unexpected(light.error());
    auto camera = world.registerComponent<CameraComponent>(std::string(kCameraComponentName));
    if (!camera)
        return std::unexpected(camera.error());
    auto animated = world.registerComponent<AnimatedModelComponent>(std::string(kAnimatedModelComponentName));
    if (!animated)
        return std::unexpected(animated.error());
    types.mesh = *mesh;
    types.light = *light;
    types.camera = *camera;
    types.animatedModel = *animated;
    return types;
}

struct SceneRenderSystem::Impl
{
    const renderer::RenderContext *context = nullptr;
    scene::World *world = nullptr;
    SceneResources *resources = nullptr;
    renderer::ShadowFeature *shadows = nullptr;
    const renderer::LightmapFeature *lightmaps = nullptr; // M10 L7c-7 : `setLightmaps`
    // M10 L7c-8 : places des dessins des entités modèles (`setModelLightmaps`), par entité (entityKey).
    struct ModelLightmaps
    {
        core::Handle<anim::AnimatedModel> model{};
        const assets::RenderModel *render = nullptr; // le modèle dessinable d'alors (reconstruit : places périmées)
        std::vector<std::uint32_t> objects;          // un par dessin ; kNoLightmap : aucun
    };
    std::unordered_map<std::uint64_t, ModelLightmaps> modelLightmaps;
    std::vector<assets::RenderModel::ItemLightmap> itemLightmaps; // d'un dessin de modèle, réutilisé
    RenderComponentTypes types;
    renderer::LightManager lights;
    SceneRenderStats stats;

    // Modèles `kSingle` visibles (un par poignée), fixés par `update`.
    std::vector<core::Handle<anim::AnimatedModel>> singleModels;
    std::vector<std::uint64_t> singleSeen; // par emplacement de la réserve : numéro du dernier `update` qui l'a pris
    std::uint64_t updateSerial = 0;
    std::vector<const anim::AnimatedModel *> skinnedModels; // travail de `dispatch`

    // Instanciation : un maillage et un matériau de l'InstanceRenderer par poignée.
    struct Instanced
    {
        std::uint32_t mesh = 0;
        std::uint32_t material = 0;
        const renderer::Mesh *source = nullptr;
    };
    std::unique_ptr<renderer::InstanceRenderer> instancer;
    std::unordered_map<std::uint64_t, Instanced> instanced;
    renderer::InstanceBatchBuilder batches;
    // M10 bis L10 (G169) : modèle de l'image précédente de chaque entité instanciée (vecteurs de mouvement), par entité (entityKey).
    std::unordered_map<std::uint64_t, renderer::TransformTrack> instanceTracks;

    // Réglages d'ombre d'une lumière : résolution, priorité, deux résolutions, résolution des mobiles.
    using LightShadow = std::tuple<std::uint32_t, std::int32_t, bool, std::uint32_t, float, float>;
    std::vector<LightShadow> appliedShadows;
    bool bakedMoveWarned = false; // M10 L7b : une lumière Baked qui bouge sans données chargées, averti une fois
    // Casters d'ombres inscrits par le système. M10 L8b (G941) : par ENTITÉ (plus par maillage ou par modèle) : des entités qui
    // partagent un maillage ou un modèle projettent chacune leur ombre, à leur place.
    // Casters d'un modèle animé (ou du modèle d'ombre de `setShadowLod`) pour une entité : un par dessin du modèle.
    struct ModelCasters
    {
        core::Handle<anim::AnimatedModel> handle;
        const assets::RenderModel *render = nullptr; // reconstruit (rebuild) : casters à refaire
        std::vector<renderer::ShadowFeature::CasterId> ids;
        renderer::CasterMobility mobility = renderer::CasterMobility::kMovable;
        bool used = true;
        std::uint64_t group = 0; // ombre dédiée donnée au plugin
    };
    struct ModelKey
    {
        std::uint64_t entity = 0;
        std::uint64_t model = 0; // keyOf(poignée) : une entité peut avoir un modèle et un modèle d'ombre
        bool operator==(const ModelKey &) const = default;
    };
    struct ModelKeyHash
    {
        std::size_t operator()(const ModelKey &k) const noexcept
        {
            return std::hash<std::uint64_t>{}(k.entity * 0x9E3779B97F4A7C15ull ^ k.model);
        }
    };
    std::unordered_map<ModelKey, ModelCasters, ModelKeyHash> modelCasters;

    // Ombre dédiée d'une entité : sa sphère (repère de l'entité) portée dans le monde, donnée à ses casters.
    struct Dedicated
    {
        std::uint64_t group = 0;
        glm::vec3 center{0.0f};
        float radius = 0.0f;
    };

    // API-26 : ombres des entités `kInstanced` dessinées par l'InstanceRenderer. Chacune projette la sienne : deux ensembles d'objets
    // (mobiles, fixes) remplis à chaque image et inscrits une fois au plugin d'ombres, qui les dessine en UN appel instancié par
    // maillage et par vue (rejet par vue d'ombre sur la boîte du maillage). L'ensemble n'est refait que si son contenu change : le
    // cache des lumières `kCached` garde la géométrie fixe.
    struct InstanceShadow
    {
        std::uint32_t mesh = 0; // identifiant de l'InstanceRenderer
        glm::mat4 model{1.0f};
        bool operator==(const InstanceShadow &) const = default;
    };
    struct InstanceCasters
    {
        renderer::ObjectSet set;
        renderer::ShadowFeature::CasterId id = 0;
        std::vector<InstanceShadow> wanted; // demandés par le `draw` en cours
        std::vector<InstanceShadow> held;   // contenu de `set`
    };
    std::array<std::unique_ptr<InstanceCasters>, 2> instanceCasters; // [0] mobiles, [1] fixes
    // Caster maillage d'une entité, posé à sa place, avec son réglage d'ombre dédiée : toute entité `kSingle` qui projette (M10 L8b,
    // G941 : le maillage peut être partagé, chaque entité projette la sienne), et une entité `kInstanced` à ombre dédiée ou dont le
    // maillage n'a pas de boîte.
    struct EntityCaster
    {
        core::Handle<renderer::Mesh> handle;
        renderer::ShadowFeature::CasterId id = 0;
        renderer::CasterMobility mobility = renderer::CasterMobility::kMovable;
        bool used = true;
        bool dedicated = false; // une ombre dédiée a été donnée au plugin
    };
    std::unordered_map<std::uint64_t, EntityCaster> entityCasters; // par entité (entityKey)
    std::vector<core::Handle<renderer::Mesh>> toPrepare;           // préchauffage, au prochain `draw`

    void prepareQueued(renderer::SceneRenderer &scene)
    {
        if (toPrepare.empty())
            return;
        auto info = scene.sceneDrawInfo();
        for (const auto handle : std::exchange(toPrepare, {}))
        {
            const renderer::Mesh *mesh = resources->meshes.get(handle);
            if (mesh == nullptr || !info)
                continue;
            auto entry = instancedEntry(handle, *mesh);
            core::Result<> done = entry ? core::Result<>{} : core::Result<>(std::unexpected(entry.error()));
            if (done && *entry != nullptr)
                done = instancer->preparePipeline(*info, (*entry)->mesh, (*entry)->material);
            if (done && shadows != nullptr)
                done = shadows->prepareCasterPipelines(*mesh);
            if (!done)
                LOG_WARNING("SceneRenderSystem: a mesh could not be prepared in advance (it will be when drawn): ", done.error().message);
        }
    }

    // Foules : une par poignée de modèle `kCrowd`.
    struct Crowd
    {
        core::Handle<anim::AnimatedModel> handle;
        std::unique_ptr<anim::CrowdRenderer> renderer;
        std::size_t rendererClips = 0; // clips copiés par `renderer` : un modèle qui en a reçu d'autres depuis fait refaire la foule
        std::vector<core::Mat4> worlds;
        std::vector<std::uint32_t> clips;
        std::vector<float> times;
        // M10 L8c (G199, G940) : ombres des membres. Par agent : projette-t-il (`castShadows`), groupe de son ombre dédiée (0 :
        // ordinaire). La foule est une source de casters du plugin (`addSourceCaster`), inscrite tant qu'un membre projette.
        std::vector<char> casts;
        std::vector<std::uint64_t> groups;
        renderer::ShadowFeature::CasterId shadowId = 0;
        std::vector<renderer::ShadowSourceItem> items; // travail
    };
    std::map<std::uint64_t, Crowd> crowds;
    bool crowdWarned = false;
    // ANIM-07 : niveaux de détail des foules (`setCrowdLod`), par modèle de base (keyOf) : la poignée de chaque niveau, sa distance
    // et l'indice, dans ses clips, de chaque clip du modèle (mêmes noms). Niveau montré de chaque membre (entityKey) : un membre
    // revient au niveau plus détaillé 5 % en deçà de la distance, comme `oro::Entity::setLod`, et n'oscille pas à la limite.
    static constexpr std::uint32_t kNoClip = 0xFFFFFFFFu; // `CrowdLevel::clips` : ce niveau n'a pas ce clip
    struct CrowdLevel
    {
        core::Handle<anim::AnimatedModel> model;
        float distance = 0.0f;
        std::vector<std::uint32_t> clips; // par clip du modèle, son indice sur le niveau (kNoClip : absent)
        std::size_t levelClips = 0;       // clips du niveau quand `clips` a été fait
    };
    struct CrowdLod
    {
        core::Handle<anim::AnimatedModel> base;
        std::vector<CrowdLevel> levels;
    };
    std::map<std::uint64_t, CrowdLod> crowdLods;
    static void mapClips(CrowdLevel &level, const anim::AnimatedModel &base, const anim::AnimatedModel &reduced)
    {
        level.clips.clear();
        for (const anim::Clip &clip : base.clips())
        {
            const int found = reduced.clipIndex(clip.name());
            level.clips.push_back(found >= 0 ? static_cast<std::uint32_t>(found) : kNoClip);
        }
        level.levelClips = reduced.clips().size();
    }
    struct MemberLevel
    {
        std::size_t level = 0;
        std::uint64_t frame = 0;
    };
    std::unordered_map<std::uint64_t, MemberLevel> memberLevels;
    std::uint64_t drawFrame = 0;
    // Emplacements d'historique (vecteurs de mouvement) déjà pris dans l'image, par emplacement de la réserve de maillages.
    struct MeshDraws
    {
        std::uint64_t frame = 0;
        std::uint32_t count = 0;
    };
    std::vector<MeshDraws> meshDraws;
    std::uint32_t nextHistorySlot(core::Handle<renderer::Mesh> mesh)
    {
        if (mesh.index >= meshDraws.size())
            meshDraws.resize(std::size_t{mesh.index} + 1);
        MeshDraws &draws = meshDraws[mesh.index];
        if (std::exchange(draws.frame, drawFrame) != drawFrame)
            draws.count = 0;
        return draws.count++;
    }

    void dropCrowdShadow(Crowd &crowd)
    {
        if (shadows != nullptr && crowd.shadowId != 0)
            shadows->removeCaster(crowd.shadowId);
        crowd.shadowId = 0;
    }

    // M10 L8c : éléments d'ombre de la foule (après son `setAgents`) : un par membre qui projette, sa boîte posée (celle des lots que
    // la foule dessine), sa révision (matrice, clip, temps) ; une ombre dédiée est cadrée sur cette boîte. Aucune copie du modèle.
    core::Result<> castCrowd(Crowd &crowd)
    {
        if (shadows == nullptr)
            return {};
        crowd.items.clear();
        for (std::size_t a = 0; a < crowd.casts.size(); ++a)
        {
            if (crowd.casts[a] == 0)
                continue;
            renderer::ShadowSourceItem item;
            item.index = static_cast<std::uint32_t>(a);
            item.worldBounds = crowd.renderer->agentBounds(a);
            item.revision = crowd.renderer->agentRevision(a);
            if (crowd.groups[a] != 0 && item.worldBounds.valid())
            {
                item.group = crowd.groups[a];
                item.center = item.worldBounds.center();
                item.radius = std::max(item.worldBounds.radius(), 0.01f);
            }
            crowd.items.push_back(item);
        }
        if (crowd.items.empty())
        {
            dropCrowdShadow(crowd);
            return {};
        }
        if (crowd.shadowId == 0)
            crowd.shadowId = shadows->addSourceCaster(*crowd.renderer, renderer::CasterMobility::kMovable);
        return shadows->setSourceItems(crowd.shadowId, crowd.items);
    }

    void forgetStale()
    {
        std::erase_if(entityCasters,
                      [this](const auto &entry)
                      {
                          const bool gone = !resources->meshes.contains(entry.second.handle);
                          if (gone)
                              shadows->removeCaster(entry.second.id);
                          return gone;
                      });
        std::erase_if(modelCasters,
                      [this](const auto &entry)
                      {
                          const anim::AnimatedModel *model = resources->animatedModels.get(entry.second.handle);
                          const bool gone = model == nullptr || &model->renderModel() != entry.second.render;
                          if (gone)
                              for (const auto id : entry.second.ids)
                                  shadows->removeCaster(id);
                          return gone;
                      });
        for (auto it = instanced.begin(); it != instanced.end();)
        {
            const renderer::Mesh *mesh = resources->meshes.get(
                core::Handle<renderer::Mesh>{static_cast<std::uint32_t>(it->first >> 32), static_cast<std::uint32_t>(it->first)});
            it = (mesh == it->second.source) ? std::next(it) : instanced.erase(it);
        }
        std::erase_if(crowdLods,
                      [this](const auto &entry)
                      {
                          if (!resources->animatedModels.contains(entry.second.base))
                              return true;
                          return std::ranges::any_of(entry.second.levels, [this](const CrowdLevel &level)
                                                     { return !resources->animatedModels.contains(level.model); });
                      });
        if (memberLevels.size() > 1024)
        {
            std::erase_if(memberLevels, [this](const auto &entry) { return entry.second.frame + 1 < drawFrame; });
        }
        for (auto it = crowds.begin(); it != crowds.end();)
        {
            if (resources->animatedModels.contains(it->second.handle))
            {
                ++it;
                continue;
            }
            dropCrowdShadow(it->second); // la source (le CrowdRenderer) part avec la foule
            it = crowds.erase(it);
        }
    }

    // Début d'un `draw` : plus aucun caster n'est demandé.
    void resetCasterUse() noexcept
    {
        for (auto &[key, c] : modelCasters)
            c.used = false;
        for (auto &[key, c] : entityCasters)
            c.used = false;
        for (auto &casters : instanceCasters)
            if (casters)
                casters->wanted.clear();
    }

    // Fin d'un `draw` réussi : les casters qu'aucune entité n'a demandés (détruite, cachée, sans ombre, autre mode) partent.
    void removeUnusedCasters()
    {
        std::erase_if(modelCasters,
                      [this](const auto &entry)
                      {
                          if (!entry.second.used)
                              for (const auto id : entry.second.ids)
                                  shadows->removeCaster(id);
                          return !entry.second.used;
                      });
        std::erase_if(entityCasters,
                      [this](const auto &entry)
                      {
                          if (!entry.second.used)
                              shadows->removeCaster(entry.second.id);
                          return !entry.second.used;
                      });
    }

    // Ensembles des casters instanciés : refaits seulement si ce que le `draw` a demandé a changé.
    core::Result<> syncInstanceCasters()
    {
        for (auto &casters : instanceCasters)
        {
            if (!casters || casters->wanted == casters->held)
                continue;
            casters->set.clear();
            for (const InstanceShadow &w : casters->wanted)
            {
                const renderer::Mesh *mesh = instancer->mesh(w.mesh);
                renderer::ObjectDesc desc;
                // `assign` plutôt que `= {w.mesh}` : GCC 13 avec -fsanitize voit à tort une lecture hors limites (-Warray-bounds).
                desc.lodMeshes.assign(1, w.mesh);
                desc.localBounds = mesh->localBounds();
                desc.transform = w.model;
                if (auto added = casters->set.add(desc); !added)
                    return std::unexpected(added.error());
            }
            casters->held = casters->wanted;
        }
        return {};
    }

    // Ombre d'une entité `kInstanced` : dans l'ensemble instancié (fixe ou mobile), ou un caster à elle (ombre dédiée, maillage
    // sans boîte).
    core::Result<> castInstance(scene::Entity entity, core::Handle<renderer::Mesh> handle, const renderer::Mesh &mesh, std::uint32_t meshId,
                                const glm::mat4 &model, bool fixed, const Dedicated &dedicated)
    {
        if (shadows == nullptr)
            return {};
        if (dedicated.group == 0 && mesh.localBounds().valid())
        {
            std::unique_ptr<InstanceCasters> &casters = instanceCasters[fixed ? 1 : 0];
            if (!casters)
            {
                casters = std::make_unique<InstanceCasters>();
                casters->id = shadows->addObjectCasters(casters->set, *instancer,
                                                        fixed ? renderer::CasterMobility::kStatic : renderer::CasterMobility::kMovable);
            }
            casters->wanted.push_back({meshId, model});
            return {};
        }
        return castEntity(entity, handle, mesh, model, fixed, dedicated);
    }

    // Caster maillage propre à une entité, posé à sa place, avec son ombre dédiée (`group` 0 : ordinaire). Refait si l'entité change
    // de maillage ou de mobilité ; retiré à la fin du `draw` où elle ne le demande plus (détruite, cachée, sans ombre).
    core::Result<> castEntity(scene::Entity entity, core::Handle<renderer::Mesh> handle, const renderer::Mesh &mesh, const glm::mat4 &model,
                              bool fixed, const Dedicated &dedicated)
    {
        const auto mobility = fixed ? renderer::CasterMobility::kStatic : renderer::CasterMobility::kMovable;
        auto [it, fresh] = entityCasters.try_emplace(entityKey(entity));
        EntityCaster &c = it->second;
        if (!fresh && (c.handle != handle || c.mobility != mobility))
        {
            shadows->removeCaster(c.id); // autre maillage ou autre mobilité : caster refait
            fresh = true;
        }
        if (fresh)
        {
            // Boîte tenue par le maillage : chaque entité est rejetée des vues d'ombre qu'elle ne touche pas (comme les instances, API-26).
            auto id = shadows->addMeshCaster(mesh, renderer::Aabb::empty(), mobility);
            if (!id)
            {
                entityCasters.erase(it);
                return std::unexpected(id.error());
            }
            c = {handle, *id, mobility, true, false};
        }
        c.used = true;
        if (auto placed = shadows->setCasterPlacement(c.id, model); !placed)
            return placed;
        if (dedicated.group == 0 && !c.dedicated)
            return {};
        c.dedicated = dedicated.group != 0;
        return shadows->setCasterDedicated(c.id, dedicated.group, dedicated.center, dedicated.radius);
    }

    // Casters du modèle `handle` pour une entité (un par dessin), refaits si sa mobilité ou son RenderModel change.
    core::Result<> ensureModelCasters(std::uint64_t entity, core::Handle<anim::AnimatedModel> handle, anim::AnimatedModel &model,
                                      bool fixed = false)
    {
        if (shadows == nullptr)
            return {};
        const auto mobility = fixed ? renderer::CasterMobility::kStatic : renderer::CasterMobility::kMovable;
        const ModelKey key{entity, keyOf(handle)};
        if (auto it = modelCasters.find(key); it != modelCasters.end())
        {
            if (it->second.mobility == mobility)
            {
                it->second.used = true;
                return {};
            }
            for (const auto id : it->second.ids) // mobilité changée : casters refaits
                shadows->removeCaster(id);
            modelCasters.erase(it);
        }
        ModelCasters casters{handle, &model.renderModel(), {}, mobility};
        // Un caster par dessin (nœud, primitive) : une géométrie partagée par plusieurs nœuds projette depuis chacun.
        for (const auto &item : model.renderModel().items())
        {
            auto id = shadows->addMeshCaster(model.renderModel().mesh(item.mesh), renderer::Aabb::empty(), mobility);
            if (!id)
            {
                for (const auto added : casters.ids)
                    shadows->removeCaster(added);
                return std::unexpected(id.error());
            }
            casters.ids.push_back(*id);
        }
        modelCasters.emplace(key, std::move(casters));
        return {};
    }

    // Entrée d'instanciation d'un maillage ; nul si le maillage ne peut pas être instancié (dessiné seul).
    core::Result<const Instanced *> instancedEntry(core::Handle<renderer::Mesh> handle, const renderer::Mesh &mesh)
    {
        if (auto it = instanced.find(keyOf(handle)); it != instanced.end())
        {
            // Revue PR #37 : les valeurs copiées du maillage (groupe de textures, push constants, faces) ont pu changer depuis
            // (`Mesh::setTextures` détruit l'ancien groupe) : le matériau d'instance suit, l'entrée reste.
            const renderer::InstanceMaterial *cached = instancer->material(it->second.material);
            if (cached != nullptr && (cached->textures != mesh.textureGroup() || cached->pushConstants != mesh.pushConstants() ||
                                      cached->cull != mesh.cullMode() || cached->program != mesh.instancedProgram()))
            {
                renderer::InstanceMaterial material = *cached;
                material.program = mesh.instancedProgram();
                material.textures = mesh.textureGroup();
                material.pushConstants = mesh.pushConstants();
                material.cull = mesh.cullMode();
                (void)instancer->setMaterial(it->second.material, std::move(material));
            }
            return &it->second;
        }
        if (mesh.material() != nullptr || mesh.instanced())
            return static_cast<const Instanced *>(nullptr); // PBR ou instances propres : G352
        if (!instancer)
        {
            auto created = renderer::InstanceRenderer::create(*context);
            if (!created)
                return std::unexpected(created.error());
            instancer = std::move(*created);
        }
        auto id = instancer->addMesh(mesh);
        if (!id)
            return static_cast<const Instanced *>(nullptr);
        renderer::InstanceMaterial material;
        material.program = mesh.instancedProgram(); // nul : celui de l'InstanceRenderer
        material.textures = mesh.textureGroup();
        material.pushConstants = mesh.pushConstants();
        material.cull = mesh.cullMode();
        const std::uint32_t materialId = instancer->addMaterial(std::move(material));
        auto [it, inserted] = instanced.emplace(keyOf(handle), Instanced{*id, materialId, &mesh});
        (void)inserted;
        return &it->second;
    }

    // Chaque caster d'un modèle pour une entité à la place de son dessin, telle que le modèle est posé maintenant (`setTransform` de
    // cette entité fait juste avant : un modèle partagé est posé tour à tour à la place de chacune).
    core::Result<> placeModelCasters(std::uint64_t entity, core::Handle<anim::AnimatedModel> handle, const anim::AnimatedModel &model)
    {
        const auto it = modelCasters.find(ModelKey{entity, keyOf(handle)});
        if (it == modelCasters.end())
            return {};
        const ModelCasters &c = it->second;
        const std::uint64_t revision = model.poseHash();
        for (std::size_t i = 0; i < c.ids.size() && i < model.renderModel().drawCount(); ++i)
        {
            if (auto set = shadows->setCasterPlacement(c.ids[i], model.renderModel().itemMatrix(i)); !set)
                return set;
            // M10 L8 (G622) : sommets déformés sans changement de matrice : les vues qui le gardent sont redessinées.
            if (auto set = shadows->setCasterRevision(c.ids[i], revision); !set)
                return set;
        }
        return {};
    }

    // Casters du modèle d'ombre d'une entité, posé à `world` ; faux si l'entité n'en a pas (ou plus).
    core::Result<bool> castFromProxy(std::uint64_t entity, core::Handle<anim::AnimatedModel> handle, const glm::mat4 &world, bool fixed)
    {
        anim::AnimatedModel *proxy = resources->animatedModels.get(handle);
        if (proxy == nullptr)
            return false;
        proxy->setTransform(world);
        proxy->renderModel().placeMeshes(); // jamais dessiné : ses casters lisent la matrice des maillages
        if (auto added = ensureModelCasters(entity, handle, *proxy, fixed); !added)
            return std::unexpected(added.error());
        if (shadows != nullptr)
            if (auto placed = placeModelCasters(entity, handle, *proxy); !placed)
                return std::unexpected(placed.error());
        return true;
    }

    static Dedicated dedicatedOf(scene::Entity entity, const glm::mat4 &world, const core::Vec3 &center, float radius)
    {
        if (!(radius > 0.0f))
            return {};
        // Borne supérieure de l'étirement maximal : plus grande somme de ligne de MᵀM (exacte sans cisaillement ; une échelle
        // parentale non uniforme suivie d'une rotation étire plus que la norme de chaque colonne).
        const glm::mat3 linear(world);
        const glm::mat3 gram = glm::transpose(linear) * linear;
        float stretch = 0.0f;
        for (int i = 0; i < 3; ++i)
            stretch = std::max(stretch, std::abs(gram[i][0]) + std::abs(gram[i][1]) + std::abs(gram[i][2]));
        const float scale = std::sqrt(stretch);
        if (!(radius * scale > 0.0f)) // objet réduit à un point : rien à cadrer
            return {};
        return {((static_cast<std::uint64_t>(entity.generation) << 32) | entity.index) + 1, glm::vec3(world * glm::vec4(center, 1.0f)),
                radius * scale};
    }

    core::Result<> dedicateModel(std::uint64_t entity, core::Handle<anim::AnimatedModel> handle, const Dedicated &d)
    {
        const auto it = modelCasters.find(ModelKey{entity, keyOf(handle)});
        if (it == modelCasters.end() || (d.group == 0 && it->second.group == 0))
            return {};
        ModelCasters &c = it->second;
        c.group = d.group;
        for (const auto id : c.ids)
            if (auto set = shadows->setCasterDedicated(id, d.group, d.center, d.radius); !set)
                return set;
        return {};
    }

    // M10 L5 (REN-43) : budget des lumières des objets lumineux et sources de l'image (gardées d'une image à l'autre : sans allocation).
    std::uint32_t glowBudget = renderer::kDefaultGlowLightBudget;
    bool crowdDepthPrepass = false; // G1484
    std::vector<renderer::GlowSource> glowSources;

    void collectGlowSources()
    {
        glowSources.clear();
        world->view(world->transformType(), types.mesh)
            .each(
                [&](scene::Entity, scene::Transform &t, MeshRenderer &c)
                {
                    if (!c.emissiveLighting || !c.visible || c.mode != DrawMode::kSingle)
                        return;
                    const renderer::Mesh *mesh = resources->meshes.get(c.mesh);
                    if (mesh == nullptr)
                        return;
                    const glm::vec3 emission = drawEmission(mesh->material().get(), c.glow);
                    if (!emitsLight(emission))
                        return;
                    glowSources.push_back({.shape = c.emissiveShape,
                                           .transform = drawMatrix(worldMatrix(t), c.size),
                                           .bounds = mesh->localBounds(),
                                           .area = mesh->localArea(),
                                           .emission = emission,
                                           .twoSided = mesh->cullMode() == rhi::CullMode::kNone});
                });
        world->view(world->transformType(), types.animatedModel)
            .each(
                [&](scene::Entity, scene::Transform &t, AnimatedModelComponent &c)
                {
                    if (!c.emissiveLighting || !c.visible || c.mode != DrawMode::kSingle)
                        return;
                    anim::AnimatedModel *model = resources->animatedModels.get(c.model);
                    if (model == nullptr)
                        return;
                    const assets::RenderModel &render = model->renderModel();
                    const glm::mat4 root = worldMatrix(t);
                    // Un maillage qui émet : sa forme (kAuto) ; plusieurs : une ponctuelle au centre de leurs boîtes, de leur aire et de
                    // leur émission moyenne (pondérée par l'aire).
                    std::size_t emitting = 0;
                    renderer::GlowSource single;
                    renderer::Aabb box = renderer::Aabb::empty();
                    glm::vec3 power(0.0f);
                    float area = 0.0f;
                    for (const assets::RenderModel::Item &item : render.items())
                    {
                        if (item.node < 0 || static_cast<std::size_t>(item.node) >= render.nodeMatrices().size())
                            continue;
                        const renderer::Mesh &mesh = render.mesh(item.mesh);
                        const glm::vec3 emission = drawEmission(render.meshMaterial(item.mesh).get(), c.glow);
                        if (!emitsLight(emission))
                            continue;
                        const glm::mat4 placed = root * render.nodeMatrices()[static_cast<std::size_t>(item.node)];
                        single = {.shape = renderer::GlowShape::kAuto,
                                  .transform = placed,
                                  .bounds = mesh.localBounds(),
                                  .area = mesh.localArea(),
                                  .emission = emission,
                                  .twoSided = mesh.cullMode() == rhi::CullMode::kNone};
                        const float a = renderer::glowArea(single);
                        ++emitting;
                        area += a;
                        power += emission * a;
                        if (mesh.localBounds().valid())
                            box.merge(mesh.localBounds().transformed(placed));
                    }
                    if (emitting == 1)
                        glowSources.push_back(single);
                    else if (emitting > 1 && area > 0.0f && box.valid())
                        glowSources.push_back({.shape = renderer::GlowShape::kPoint,
                                               .transform = glm::translate(glm::mat4(1.0f), box.center()),
                                               .area = area,
                                               .emission = power / area});
                });
    }

    // M10 L7b (G1000) : une lumière Baked est forcée Static (ombre `Baked`) ; sans données chargées elle éclaire en temps réel,
    // et rien ne l'empêche de bouger : averti une fois (elle doit rester fixe, et ses données cuites ne la suivront pas).
    void warnBakedMove(const renderer::Light &before, const renderer::Light &now, renderer::BakedLightingState state)
    {
        if (bakedMoveWarned || state != renderer::BakedLightingState::kNone || now.type != before.type || now.bakedPath ||
            renderer::lightBakeRole(now.mobility, now.shadowMode) != renderer::LightBakeRole::kFull ||
            renderer::lightBakeRole(before.mobility, before.shadowMode) != renderer::LightBakeRole::kFull ||
            (now.position == before.position && now.direction == before.direction))
            return;
        bakedMoveWarned = true;
        LOG_WARNING("light mode Baked: a Baked light moved, with no baked lighting loaded: it must stay still (it is Static); "
                    "make it Realtime or Mixed to move it (shown once)");
    }

    core::Result<> syncLights()
    {
        std::vector<renderer::Light> wanted;
        std::vector<LightShadow> shadowed; // par index de lumière
        renderer::Light ambient = renderer::ambientLight(glm::vec3(1.0f), 0.0f);
        world->view(world->transformType(), types.light)
            .each(
                [&](scene::Entity, scene::Transform &t, LightComponent &c)
                {
                    if (c.type == renderer::LightType::kNone || !c.enabled) // API-40 : éteinte, comme absente
                        return;
                    if (c.type == renderer::LightType::kAmbient)
                    {
                        ambient = renderer::ambientLight(c.color, c.intensity);
                        return;
                    }
                    wanted.push_back(toLight(c, t));
                    shadowed.emplace_back(c.shadowResolution, c.shadowPriority, c.shadowSplit, c.shadowMovingResolution, c.sourceRadius,
                                          c.sourceAngle);
                });
        // M10 L5 (REN-43) : lumières des objets lumineux, après celles de la scène (leurs réglages d'ombre restent aux index de
        // celles-ci ; les leurs n'ont pas d'ombre).
        collectGlowSources();
        const renderer::GlowLightStats glow = renderer::glowLights(glowSources, glowBudget, wanted);
        stats.emissiveLights = glow.lights;
        stats.emissiveReduced = glow.reduced;
        stats.emissiveDropped = glow.dropped;
        if (!(lights.ambient() == ambient))
            lights.setAmbientLight(ambient.color, ambient.strength);
        const std::size_t common = std::min(wanted.size(), lights.lights().size());
        for (std::size_t i = 0; i < common; ++i)
        {
            if (!sameLight(lights.lights()[i], wanted[i]))
            {
                warnBakedMove(lights.lights()[i], wanted[i], lights.bakedLighting());
                if (auto set = lights.setLight(i, wanted[i]); !set)
                    return set;
            }
        }
        while (lights.lights().size() > wanted.size())
            lights.removeLight(lights.lights().size() - 1);
        for (std::size_t i = common; i < wanted.size(); ++i)
            lights.addLight(wanted[i]);
        stats.lights = static_cast<std::uint32_t>(wanted.size());
        // Réglages d'ombre par lumière : transmis seulement quand un composant les change (un réglage posé à la main reste).
        if (shadows != nullptr)
        {
            appliedShadows.resize(std::max(appliedShadows.size(), shadowed.size()));
            for (std::size_t i = 0; i < appliedShadows.size(); ++i)
            {
                const auto value = i < shadowed.size() ? shadowed[i] : LightShadow{};
                if (value == appliedShadows[i])
                    continue;
                renderer::LightShadowParams params = shadows->lightParams(i); // plans et fondu d'un projecteur gardés
                std::tie(params.maxResolution, params.priority, params.splitMoving, params.movingResolution, params.sourceRadius,
                         params.sourceAngle) = value;
                shadows->setLightParams(i, params);
                appliedShadows[i] = value;
            }
        }
        if (lights.dirty())
            return lights.upload();
        return {};
    }
};

SceneRenderSystem::SceneRenderSystem(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

SceneRenderSystem::~SceneRenderSystem()
{
    if (!impl_ || impl_->shadows == nullptr)
        return;
    for (const auto &[key, m] : impl_->modelCasters)
        for (const auto id : m.ids)
            impl_->shadows->removeCaster(id);
    for (const auto &[key, c] : impl_->entityCasters)
        impl_->shadows->removeCaster(c.id);
    for (auto &[key, crowd] : impl_->crowds)
        impl_->dropCrowdShadow(crowd);
    for (const auto &set : impl_->instanceCasters)
        if (set)
            impl_->shadows->removeCaster(set->id);
}

core::Result<std::unique_ptr<SceneRenderSystem>> SceneRenderSystem::create(const renderer::RenderContext &context, scene::World &world,
                                                                           SceneResources &resources, renderer::ShadowFeature *shadows)
{
    auto types = registerRenderComponents(world);
    if (!types)
        return std::unexpected(types.error());
    auto lights = renderer::LightManager::create(context.device());
    if (!lights)
        return std::unexpected(lights.error());
    auto impl = std::make_unique<Impl>();
    impl->context = &context;
    impl->world = &world;
    impl->resources = &resources;
    impl->shadows = shadows;
    impl->types = *types;
    impl->lights = std::move(*lights);
    if (auto uploaded = impl->lights.upload(); !uploaded)
        return std::unexpected(uploaded.error());
    return std::unique_ptr<SceneRenderSystem>(new SceneRenderSystem(std::move(impl)));
}

core::Result<> SceneRenderSystem::update(float dt)
{
    Impl &s = *impl_;
    if (!std::isfinite(dt))
        return makeError(ErrorCode::kInvalidArgument, "SceneRenderSystem::update: non-finite delta");
    s.world->updateTransforms();

    s.singleModels.clear();
    ++s.updateSerial;
    const auto play = [&s](core::Handle<anim::AnimatedModel> handle)
    {
        if (!s.resources->animatedModels.contains(handle))
            return;
        if (handle.index >= s.singleSeen.size())
            s.singleSeen.resize(std::size_t{handle.index} + 1, 0);
        if (std::exchange(s.singleSeen[handle.index], s.updateSerial) != s.updateSerial)
            s.singleModels.push_back(handle);
    };
    // API-40 : ce qui brille et sera dessiné (lueur propre, ou matériau qui émet), pour le bloom automatique.
    std::uint32_t glowing = 0;
    const auto glows = [](const core::Vec4 &glow) { return glow.x > 0.0f || glow.y > 0.0f || glow.z > 0.0f; };
    const auto emits = [&s](core::Handle<anim::AnimatedModel> handle)
    {
        anim::AnimatedModel *model = s.resources->animatedModels.get(handle);
        if (model == nullptr)
            return false;
        for (const auto &material : model->renderModel().materials())
            if (material &&
                (material->params().emissive.x > 0.0f || material->params().emissive.y > 0.0f || material->params().emissive.z > 0.0f))
                return true;
        return false;
    };
    s.world->view(s.types.animatedModel)
        .each(
            [&](scene::Entity, AnimatedModelComponent &c)
            {
                if (!c.visible)
                    return;
                if (c.mode == DrawMode::kSingle && c.glow.w > 0.0f ? glows(c.glow) : emits(c.model))
                    ++glowing;
                if (c.mode != DrawMode::kSingle)
                    return;
                play(c.model);
                play(c.shadowModel); // avance même sans projeter : il reste à l'heure du modèle
            });
    s.world->view(s.types.mesh)
        .each(
            [&](scene::Entity, MeshRenderer &c)
            {
                if (c.visible && c.mode == DrawMode::kSingle && glows(c.glow))
                    ++glowing;
                if (c.visible && c.castShadows)
                    play(c.shadowModel);
            });
    s.stats.glowing = glowing;
    for (const auto &handle : s.singleModels)
    {
        if (auto updated = s.resources->animatedModels.get(handle)->update(dt); !updated)
            return updated;
    }
    return s.syncLights();
}

bool SceneRenderSystem::applyCamera(renderer::Camera &camera) const
{
    const Impl &s = *impl_;
    bool found = false;
    s.world->view(s.world->transformType(), s.types.camera)
        .each(
            [&](scene::Entity, scene::Transform &t, CameraComponent &c)
            {
                if (found || !c.active)
                    return;
                found = true;
                camera.setPosition(glm::vec3(t.worldPosition));
                camera.setForward(rotated(t, c.forward, {0.0f, 0.0f, -1.0f}));
                camera.setUp(rotated(t, c.up, {0.0f, 1.0f, 0.0f}));
                camera.setFovDegrees(c.fovDegrees);
                camera.setNearPlane(c.nearPlane);
                camera.setFarPlane(c.farPlane);
            });
    return found;
}

core::Result<> SceneRenderSystem::dispatch(rhi::CommandEncoder &encoder)
{
    Impl &s = *impl_;
    s.skinnedModels.clear();
    for (const auto &handle : s.singleModels)
        if (const anim::AnimatedModel *model = s.resources->animatedModels.get(handle); model != nullptr)
            s.skinnedModels.push_back(model);
    return anim::AnimatedModel::dispatchAll(encoder, s.skinnedModels); // G1461 : un dispatch pour les copies d'un personnage
}

core::Result<SceneRenderStats> SceneRenderSystem::draw(renderer::SceneRenderer &scene, const renderer::Camera &camera)
{
    Impl &s = *impl_;
    const SceneRenderStats updated = s.stats; // ce que le dernier `update` a compté
    s.stats = {};
    s.stats.lights = updated.lights;
    s.stats.glowing = updated.glowing;
    s.stats.emissiveLights = updated.emissiveLights;
    s.stats.emissiveReduced = updated.emissiveReduced;
    s.stats.emissiveDropped = updated.emissiveDropped;
    ++s.drawFrame;
    s.forgetStale();
    s.resetCasterUse();
    s.prepareQueued(scene);

    core::Result<> failure;
    s.batches.clear();
    const renderer::TransformHistory motion = scene.motionHistory(); // M10 bis L10 : suivi des entités instanciées

    // ── Maillages ─────────────────────────────────────────────────────────────
    s.world->view(s.world->transformType(), s.types.mesh)
        .each(
            [&](scene::Entity entity, scene::Transform &t, MeshRenderer &c)
            {
                if (!failure || !c.visible)
                    return;
                renderer::Mesh *mesh = s.resources->meshes.get(c.mesh);
                if (mesh == nullptr)
                {
                    ++s.stats.skipped;
                    return;
                }
                const glm::mat4 world = worldMatrix(t);
                const glm::mat4 model = drawMatrix(world, c.size);
                // `kInstanced` : dessiné par l'InstanceRenderer si le maillage s'y prête (sinon seul : PBR, instances propres, G352).
                const Impl::Instanced *instancedAs = nullptr;
                if (c.mode != DrawMode::kSingle)
                {
                    auto entry = s.instancedEntry(c.mesh, *mesh);
                    if (!entry)
                    {
                        failure = std::unexpected(entry.error());
                        return;
                    }
                    instancedAs = *entry;
                }
                bool ownShadow = c.castShadows;
                if (ownShadow)
                {
                    const auto proxied = s.castFromProxy(entityKey(entity), c.shadowModel, world, c.staticShadow);
                    if (!proxied)
                    {
                        failure = std::unexpected(proxied.error());
                        return;
                    }
                    ownShadow = !*proxied;
                    if (*proxied)
                    {
                        // M10 L8 (G621) : cadre du modèle d'ombre posé (niveau de `setShadowLod`), pas de la forme.
                        const auto [center, radius] =
                            posedSphere(s.resources->animatedModels.get(c.shadowModel), c.dedicatedCenter, c.dedicatedRadius);
                        const auto d = Impl::dedicatedOf(entity, world, center, radius);
                        if (auto set = s.dedicateModel(entityKey(entity), c.shadowModel, d); !set)
                        {
                            failure = set;
                            return;
                        }
                    }
                }
                if (ownShadow && instancedAs != nullptr)
                {
                    // API-26 : l'ombre de CETTE entité, à sa place (instanciée avec les autres, ou à elle si elle est dédiée).
                    const auto d = Impl::dedicatedOf(entity, world, c.dedicatedCenter, c.dedicatedRadius);
                    if (auto cast = s.castInstance(entity, c.mesh, *mesh, instancedAs->mesh, model, c.staticShadow, d); !cast)
                    {
                        failure = cast;
                        return;
                    }
                }
                else if (ownShadow && s.shadows != nullptr)
                {
                    // M10 L8b (G941) : chaque entité a son caster, posé à sa place, avec son réglage d'ombre dédiée (le maillage
                    // peut être partagé : avant, un caster par maillage, posé à la dernière entité).
                    const auto d = Impl::dedicatedOf(entity, world, c.dedicatedCenter, c.dedicatedRadius);
                    if (auto cast = s.castEntity(entity, c.mesh, *mesh, model, c.staticShadow, d); !cast)
                    {
                        failure = cast;
                        return;
                    }
                }
                if (instancedAs != nullptr)
                {
                    renderer::GpuInstance instance = renderer::makeGpuInstance(model, glm::vec4(c.color));
                    renderer::setReceivesShadows(instance, c.receiveShadows);
                    if (motion.frame != 0)
                    {
                        // Comme le maillage dessiné seul (Mesh::prepareTransform) : modèle de l'image précédente de CETTE entité.
                        renderer::TransformTrack &track = s.instanceTracks[entityKey(entity)];
                        track.advance(model, motion.frame);
                        s.batches.add({instancedAs->mesh, instancedAs->material}, instance,
                                      renderer::InstanceAovData{.previousModel = track.previousWorld, .hasPrevious = true});
                    }
                    else
                    {
                        s.batches.add({instancedAs->mesh, instancedAs->material}, instance);
                    }
                    return;
                }
                if (s.lightmaps != nullptr) // M10 L7c-7 : par dessin, comme la lueur (le maillage peut être partagé)
                {
                    if (!(c.contributeGI && c.receiveGI == ReceiveGI::kLightmaps && c.lightmapIndex != kNoLightmap &&
                          s.lightmaps->assign(*mesh, c.lightmapIndex)))
                        mesh->clearLightmap();
                }
                mesh->setHistorySlot(s.nextHistorySlot(c.mesh));
                mesh->setModelMatrix(model);
                mesh->setReceivesShadows(c.receiveShadows); // par dessin : le maillage peut être partagé
                mesh->setGlow(c.glow);                      // API-40 : de même
                if (c.roughness >= 0.0f)                    // M10 L3 : de même (AOV matériau, réflexions écran)
                    mesh->setSurface(c.roughness, c.metallic);
                else
                    mesh->clearSurface();
                if (auto drawn = scene.drawMesh(*mesh); !drawn)
                {
                    failure = drawn;
                    return;
                }
                ++s.stats.meshDraws;
            });
    if (!failure)
        return std::unexpected(failure.error());
    if (auto synced = s.syncInstanceCasters(); !synced)
        return std::unexpected(synced.error());
    if (motion.frame != 0 && s.instanceTracks.size() > 2 * s.batches.size() + 64)
    {
        // Entités disparues : leur suivi est périmé (repli sur le modèle courant), il est oublié.
        std::erase_if(s.instanceTracks, [&](const auto &entry) { return entry.second.lastFrame + 1 < motion.frame; });
    }
    if (s.batches.size() > 0)
    {
        s.batches.build();
        auto drawn = s.instancer->draw(scene, s.batches, camera.wireframe());
        if (!drawn)
            return std::unexpected(drawn.error());
        s.stats.instancedBatches = drawn->drawCalls;
        s.stats.instances = drawn->instances;
    }

    // ── Modèles animés ────────────────────────────────────────────────────────
    for (auto &[key, crowd] : s.crowds)
    {
        crowd.worlds.clear();
        crowd.clips.clear();
        crowd.times.clear();
        crowd.casts.clear();
        crowd.groups.clear();
    }
    s.world->view(s.world->transformType(), s.types.animatedModel)
        .each(
            [&](scene::Entity entity, scene::Transform &t, AnimatedModelComponent &c)
            {
                if (!failure || !c.visible)
                    return;
                anim::AnimatedModel *model = s.resources->animatedModels.get(c.model);
                if (model == nullptr)
                {
                    ++s.stats.skipped;
                    return;
                }
                const glm::mat4 world = worldMatrix(t);
                if (c.mode != DrawMode::kSingle)
                {
                    if (c.clip >= model->clips().size() || !std::isfinite(c.time))
                    {
                        ++s.stats.skipped;
                        return;
                    }
                    // ANIM-07 : le membre est dessiné par la foule de son niveau, avec le clip de même nom, au même temps.
                    core::Handle<anim::AnimatedModel> drawn = c.model;
                    std::uint32_t clip = c.clip;
                    if (const auto lod = s.crowdLods.find(keyOf(c.model)); lod != s.crowdLods.end())
                    {
                        const double distance = glm::length(glm::dvec3(glm::vec3(world[3])) - glm::dvec3(camera.position()));
                        Impl::MemberLevel &member = s.memberLevels[entityKey(entity)];
                        const std::size_t now = member.frame + 1 >= s.drawFrame ? member.level : 0;
                        std::size_t level = 0;
                        while (level < lod->second.levels.size() &&
                               distance >= static_cast<double>(lod->second.levels[level].distance) * (now > level ? 0.95 : 1.0))
                        {
                            ++level;
                        }
                        member = {level, s.drawFrame};
                        if (level > 0)
                        {
                            Impl::CrowdLevel &chosen = lod->second.levels[level - 1];
                            const anim::AnimatedModel *reduced = s.resources->animatedModels.get(chosen.model);
                            // Le modèle ou le niveau ont pu recevoir des clips depuis `setCrowdLod` (`useClipsOf`, niveau d'une
                            // autre foule) : la correspondance est refaite par nom ; sans ce clip, ou sans le niveau, le membre reste
                            // sur le modèle.
                            if (reduced != nullptr &&
                                (chosen.clips.size() != model->clips().size() || chosen.levelClips != reduced->clips().size()))
                            {
                                Impl::mapClips(chosen, *model, *reduced);
                            }
                            if (reduced != nullptr && c.clip < chosen.clips.size() && chosen.clips[c.clip] != Impl::kNoClip &&
                                chosen.clips[c.clip] < reduced->clips().size())
                            {
                                drawn = chosen.model;
                                clip = chosen.clips[c.clip];
                                ++s.stats.crowdLodAgents;
                            }
                        }
                    }
                    Impl::Crowd &crowd = s.crowds[keyOf(drawn)];
                    crowd.handle = drawn;
                    crowd.worlds.push_back(world);
                    crowd.clips.push_back(clip);
                    crowd.times.push_back(c.time);
                    // M10 L8c : ombre du membre, ordinaire ou dédiée, par le caster de la foule (castCrowd, après son setAgents).
                    crowd.casts.push_back(c.castShadows ? 1 : 0);
                    crowd.groups.push_back(c.castShadows ? Impl::dedicatedOf(entity, world, c.dedicatedCenter, c.dedicatedRadius).group
                                                         : 0);
                    return;
                }
                if (c.castShadows)
                {
                    const auto proxied = s.castFromProxy(entityKey(entity), c.shadowModel, world, false);
                    if (!proxied)
                    {
                        failure = std::unexpected(proxied.error());
                        return;
                    }
                    if (!*proxied)
                        if (auto added = s.ensureModelCasters(entityKey(entity), c.model, *model); !added)
                        {
                            failure = added;
                            return;
                        }
                    if (s.shadows != nullptr)
                    {
                        // M10 L8 (G621) : cadre de la pose actuelle (du modèle, ou de son modèle d'ombre posé par castFromProxy).
                        const auto caster = *proxied ? c.shadowModel : c.model;
                        const auto [center, radius] =
                            posedSphere(s.resources->animatedModels.get(caster), c.dedicatedCenter, c.dedicatedRadius);
                        if (auto set = s.dedicateModel(entityKey(entity), caster, Impl::dedicatedOf(entity, world, center, radius)); !set)
                        {
                            failure = set;
                            return;
                        }
                    }
                }
                model->setTransform(world);
                assets::RenderModel &drawable = model->renderModel(); // par dessin : le modèle peut être partagé
                for (std::size_t i = 0; i < drawable.meshCount(); ++i)
                {
                    drawable.mesh(i).setReceivesShadows(c.receiveShadows);
                    drawable.mesh(i).setGlow(c.glow); // API-40
                }
                if (s.lightmaps != nullptr) // M10 L7c-8 : une place par (entité, dessin), ou aucune (le modèle peut être partagé)
                {
                    s.itemLightmaps.assign(drawable.drawCount(), assets::RenderModel::ItemLightmap{});
                    const auto placed = s.modelLightmaps.find(entityKey(entity));
                    if (placed != s.modelLightmaps.end() && c.contributeGI && c.receiveGI == ReceiveGI::kLightmaps &&
                        placed->second.model == c.model && placed->second.render == &drawable &&
                        placed->second.objects.size() == drawable.drawCount() && s.lightmaps->active())
                    {
                        const std::span<const renderer::LightmapObject> objects = s.lightmaps->objects();
                        for (std::size_t i = 0; i < placed->second.objects.size(); ++i)
                            if (const std::uint32_t object = placed->second.objects[i]; object < objects.size())
                                s.itemLightmaps[i] = {true, objects[object].page, objects[object].scaleOffset};
                    }
                    drawable.setItemLightmaps(s.itemLightmaps);
                }
                if (c.castShadows && s.shadows != nullptr) // a proxy has placed its own
                    if (auto placed = s.placeModelCasters(entityKey(entity), c.model, *model); !placed)
                    {
                        failure = placed;
                        return;
                    }
                const auto drawn = model->draw(scene, camera);
                if (s.lightmaps != nullptr)
                    drawable.setItemLightmaps({}); // les places ne valent que pour ce dessin
                if (!drawn)
                {
                    failure = drawn;
                    return;
                }
                ++s.stats.animatedDraws;
                s.stats.modelDraws += static_cast<std::uint32_t>(drawable.drawCount());
            });
    if (!failure)
        return std::unexpected(failure.error());

    for (auto &[key, crowd] : s.crowds)
    {
        if (crowd.worlds.empty())
        {
            s.dropCrowdShadow(crowd);
            continue;
        }
        anim::AnimatedModel *model = s.resources->animatedModels.get(crowd.handle);
        if (crowd.renderer && model != nullptr && crowd.rendererClips != model->clips().size())
        {
            s.dropCrowdShadow(crowd); // clips reçus depuis sa création (`useClipsOf`) : refaite, sinon leurs indices sont refusés
            crowd.renderer.reset();
        }
        if (!crowd.renderer)
        {
            if (!anim::CrowdRenderer::supportedBy(s.context->device().capabilities()))
            {
                // Règle 11 : refus propre, une fois au journal.
                if (!s.crowdWarned)
                    LOG_WARNING("SceneRenderSystem: crowds are not supported by this device; kCrowd entities are not drawn");
                s.crowdWarned = true;
                s.stats.skipped += static_cast<std::uint32_t>(crowd.worlds.size());
                continue;
            }
            auto created = anim::CrowdRenderer::create(*s.context, *model);
            if (!created)
                return std::unexpected(created.error());
            crowd.renderer = std::move(*created);
            crowd.rendererClips = model->clips().size();
        }
        if (auto set = crowd.renderer->setAgents(crowd.worlds, crowd.clips, crowd.times); !set)
            return std::unexpected(set.error());
        crowd.renderer->setDepthPrepass(s.crowdDepthPrepass);
        auto drawn = crowd.renderer->draw(scene, camera.wireframe());
        if (!drawn)
            return std::unexpected(drawn.error());
        ++s.stats.crowds;
        s.stats.crowdAgents += static_cast<std::uint32_t>(crowd.worlds.size());
        if (auto cast = s.castCrowd(crowd); !cast)
            return std::unexpected(cast.error());
        s.stats.crowdCasters += crowd.shadowId != 0 ? static_cast<std::uint32_t>(crowd.items.size()) : 0u;
    }

    s.removeUnusedCasters(); // vide sans plugin d'ombres
    std::uint32_t casters = static_cast<std::uint32_t>(s.entityCasters.size());
    for (const auto &[key, m] : s.modelCasters)
        casters += static_cast<std::uint32_t>(m.ids.size());
    for (const auto &set : s.instanceCasters)
        if (set)
            s.stats.instancedCasters += static_cast<std::uint32_t>(set->held.size());
    s.stats.shadowCasters = casters + s.stats.instancedCasters + s.stats.crowdCasters;
    return s.stats;
}

void SceneRenderSystem::prepare(std::span<const core::Handle<renderer::Mesh>> meshes)
{
    impl_->toPrepare.insert(impl_->toPrepare.end(), meshes.begin(), meshes.end());
}

renderer::LightManager &SceneRenderSystem::lights() noexcept { return impl_->lights; }
const RenderComponentTypes &SceneRenderSystem::types() const noexcept { return impl_->types; }
const SceneRenderStats &SceneRenderSystem::stats() const noexcept { return impl_->stats; }

void SceneRenderSystem::setEmissiveLightBudget(std::uint32_t lights) noexcept { impl_->glowBudget = lights; }

void SceneRenderSystem::setCrowdDepthPrepass(bool enabled) noexcept { impl_->crowdDepthPrepass = enabled; }

bool SceneRenderSystem::crowdDepthPrepass() const noexcept { return impl_->crowdDepthPrepass; }

std::uint32_t SceneRenderSystem::emissiveLightBudget() const noexcept { return impl_->glowBudget; }

void SceneRenderSystem::setLightmaps(const renderer::LightmapFeature *lightmaps) noexcept { impl_->lightmaps = lightmaps; }

void SceneRenderSystem::setModelLightmaps(scene::Entity entity, core::Handle<anim::AnimatedModel> model, std::vector<std::uint32_t> objects)
{
    const anim::AnimatedModel *made = impl_->resources->animatedModels.get(model);
    if (made == nullptr)
    {
        impl_->modelLightmaps.erase(entityKey(entity));
        return;
    }
    impl_->modelLightmaps[entityKey(entity)] = Impl::ModelLightmaps{model, &made->renderModel(), std::move(objects)};
}

void SceneRenderSystem::clearModelLightmaps() noexcept { impl_->modelLightmaps.clear(); }

core::Result<> SceneRenderSystem::setCrowdLod(core::Handle<anim::AnimatedModel> model, std::vector<CrowdLodLevel> levels)
{
    Impl &s = *impl_;
    const anim::AnimatedModel *base = s.resources->animatedModels.get(model);
    if (base == nullptr)
    {
        return core::makeError(core::ErrorCode::kNotFound, "SceneRenderSystem::setCrowdLod: the model is not in the resources");
    }
    Impl::CrowdLod lod{model, {}};
    std::vector<anim::AnimatedModel *> drawn;
    float previous = 0.0f;
    for (std::size_t i = 0; i < levels.size(); ++i)
    {
        const CrowdLodLevel &level = levels[i];
        const std::string which = "SceneRenderSystem::setCrowdLod: level " + std::to_string(i + 1);
        if (!std::isfinite(level.distance) || !(level.distance > previous))
        {
            return core::makeError(core::ErrorCode::kInvalidArgument,
                                   which + ": distances must be finite and grow from one level to the next");
        }
        previous = level.distance;
        const auto same = [&level](const CrowdLodLevel &other) { return keyOf(other.model) == keyOf(level.model); };
        if (keyOf(level.model) == keyOf(model) || std::ranges::count_if(levels, same) > 1)
        {
            return core::makeError(core::ErrorCode::kInvalidArgument, which + ": a model is given twice");
        }
        drawn.push_back(s.resources->animatedModels.get(level.model));
        if (drawn.back() == nullptr)
        {
            return core::makeError(core::ErrorCode::kNotFound, which + ": the model is not in the resources");
        }
    }
    // Puis les clips de chaque niveau, préparés sans rien changer : un refus laisse tous les modèles comme avant.
    std::vector<anim::AnimatedModel::ClipsChange> changes;
    for (std::size_t i = 0; i < levels.size(); ++i)
    {
        const std::string which = "SceneRenderSystem::setCrowdLod: level " + std::to_string(i + 1);
        auto change = drawn[i]->prepareClipsOf(*base);
        if (!change)
        {
            return core::makeError(change.error().code, which + ": " + change.error().message);
        }
        // Un modèle d'une autre configuration (niveau ou modèle d'une autre foule) ne voit pas ses clips étirés : ceux de cette
        // configuration-là ne tomberaient plus au même temps. Ajouter des clips (cas a) ne change pas ses indices : permis.
        if (change->summary.stretched > 0)
        {
            const std::uint64_t mine = keyOf(levels[i].model);
            for (const auto &[key, other] : s.crowdLods)
            {
                if (key == keyOf(model))
                {
                    continue; // la configuration remplacée
                }
                const bool used =
                    key == mine || std::ranges::any_of(other.levels, [mine](const Impl::CrowdLevel &l) { return keyOf(l.model) == mine; });
                if (used)
                {
                    return core::makeError(core::ErrorCode::kInvalidArgument,
                                           which + ": the model is also used by the levels of another crowd model, and its clips of the "
                                                   "same names last otherwise here (they would be stretched under the other one)");
                }
            }
        }
        changes.push_back(std::move(*change));
    }
    for (std::size_t i = 0; i < levels.size(); ++i)
    {
        drawn[i]->applyClips(std::move(changes[i]));
        Impl::CrowdLevel made{levels[i].model, levels[i].distance, {}, 0};
        Impl::mapClips(made, *base, *drawn[i]); // useClipsOf : chacun est là
        lod.levels.push_back(std::move(made));
        // Une foule déjà faite pour ce modèle a copié ses clips d'avant : refaite au prochain `draw`.
        if (const auto before = s.crowds.find(keyOf(levels[i].model)); before != s.crowds.end())
        {
            s.dropCrowdShadow(before->second);
            s.crowds.erase(before);
        }
    }
    if (lod.levels.empty())
    {
        s.crowdLods.erase(keyOf(model));
    }
    else
    {
        s.crowdLods[keyOf(model)] = std::move(lod);
    }
    return {};
}

std::span<const std::uint32_t> SceneRenderSystem::modelLightmaps(scene::Entity entity) const noexcept
{
    const auto found = impl_->modelLightmaps.find(entityKey(entity));
    return found != impl_->modelLightmaps.end() ? std::span<const std::uint32_t>(found->second.objects) : std::span<const std::uint32_t>{};
}

void SceneRenderSystem::lightmapLights(std::vector<renderer::LightmapLight> &lights, std::vector<renderer::LightBakeRole> &roles,
                                       glm::vec3 &ambient) const
{
    lights.clear();
    roles.clear();
    ambient = glm::vec3(0.0f);
    scene::World &world = *impl_->world;
    world.view(world.transformType(), impl_->types.light)
        .each(
            [&](scene::Entity, scene::Transform &t, LightComponent &c)
            {
                if (c.type == renderer::LightType::kNone || !c.enabled)
                    return;
                if (c.type == renderer::LightType::kAmbient)
                {
                    ambient = c.color * c.intensity;
                    return;
                }
                const renderer::Light light = toLight(c, t);
                const renderer::LightBakeRole role = renderer::lightBakeRole(light.mobility, light.shadowMode);
                if (role == renderer::LightBakeRole::kNone)
                    return;
                lights.push_back({.light = light, .sourceRadius = c.sourceRadius, .sourceAngle = c.sourceAngle});
                roles.push_back(role);
            });
}
scene::World &SceneRenderSystem::world() const noexcept { return *impl_->world; }

} // namespace orosmo::app
