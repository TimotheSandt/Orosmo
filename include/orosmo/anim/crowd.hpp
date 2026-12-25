// ANIM-04 : foules instanciées. Des centaines ou des milliers d'agents qui partagent un modèle skinné, chacun avec SA pose : le
// skinning se fait dans le vertex shader (shaders/rhi/mesh_pbr_crowd.vert), avec une palette d'os par instance dans un tampon de
// stockage ; chaque primitive skinnée du modèle est UN draw call instancié pour tous les agents (un lot), joué dans la passe
// « scene » du SceneRenderer (drawCustom), avec le matériau PBR du `assets::RenderModel` (mesh_pbr.frag).
//
// Repère : la palette d'une peau est monde(os) × inverseBind (`jointPalette` sans nœud de maillage) dans l'espace du modèle ;
// l'agent la place dans le monde par sa matrice. La transformation du nœud qui porte le maillage est ignorée (règle glTF).
//
// Capacité (règle 11) : tampons de stockage lus par le vertex shader, au groupe 2 (emplacement plat 16 sur OpenGL) ; sinon
// `create` refuse (kUnsupported). Pas de culling par agent, pas d'AOV ni de vecteurs de mouvement (docs/GAPS.md, G199).
//
// M10 L8c (G199, G940) : ombres. La foule est une source de casters d'ombre (`renderer::ShadowCasterSource`) : inscrite par
// `ShadowFeature::addSourceCaster(crowd, …)`, avec un élément par agent qui projette (`ShadowSourceItem::index` = numéro de l'agent,
// boîte `agentBounds`, révision `agentRevision`, ombre dédiée éventuelle). Les vues d'ombre dessinent ces agents avec LEURS palettes
// (même tampon que la passe de scène) par une variante profondeur seule de mesh_pbr_crowd.vert : un appel instancié par lot et par vue,
// aucune copie du modèle. Pièces rigides : pas dans la foule, pas d'ombre ; matériaux masqués : ombre pleine.
#pragma once

#include "orosmo/anim/animated_model.hpp"
#include "orosmo/anim/clip.hpp"
#include "orosmo/anim/pose.hpp"
#include "orosmo/anim/skinning.hpp"
#include "orosmo/assets/model.hpp"
#include "orosmo/assets/render_model.hpp"
#include "orosmo/core/error.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/scene_renderer.hpp"
#include "orosmo/renderer/shadow_caster_source.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/rhi/device.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace orosmo::anim
{

struct CrowdOptions
{
    std::vector<renderer::Define> extraDefines; // ex. iblDefines(), forwardPlusDefines (pas d'AOV)
};

struct CrowdDrawStats
{
    std::uint32_t drawCalls = 0;
    std::uint32_t instances = 0; // agents × lots
    std::uint64_t paletteBytes = 0;
};

// Disposition d'une instance dans le tampon de sommets (pas d'instance) : matrice monde puis premier os de la palette.
struct CrowdGpuInstance
{
    glm::vec4 model[4];
    glm::uvec4 info; // x : premier os de la palette dans le tampon des palettes
};
static_assert(sizeof(CrowdGpuInstance) == 80);

class CrowdRenderer : public renderer::ShadowCasterSource
{
  public:
    static bool supportedBy(const rhi::Capabilities &capabilities) noexcept;

    // `render` donne les maillages (sommets au repos : ne pas le skinner en même temps par `SkinnedModel`) et les matériaux ; il
    // doit avoir été créé depuis `model` et survivre à l'objet, comme `library` et `pipelines`. Charge mesh_pbr_crowd.vert et
    // mesh_pbr.frag depuis `shaderDirectory`. kInvalidArgument si le modèle n'a aucune primitive skinnée dessinée.
    static core::Result<std::unique_ptr<CrowdRenderer>> create(rhi::Device &device, renderer::ShaderLibrary &library,
                                                               renderer::PipelineCache &pipelines,
                                                               const std::filesystem::path &shaderDirectory, const assets::Model &model,
                                                               const assets::RenderModel &render, const CrowdOptions &options = {});
    // A75.4 : même fabrique depuis un `renderer::RenderContext`.
    static core::Result<std::unique_ptr<CrowdRenderer>> create(const renderer::RenderContext &context, const assets::Model &model,
                                                               const assets::RenderModel &render, const CrowdOptions &options = {})
    {
        return create(context.device(), context.library(), context.pipelines(), context.shaderDirectory(), model, render, options);
    }
    // A75.11 : foule d'un modèle animé. Crée son propre `RenderModel` au repos (même chargeur : les images externes sont partagées,
    // les images incluses dans le fichier ont une clé propre à la foule et donc une seconde texture ; définitions
    // `options.extraDefines`, clé `<clé du modèle>.crowd`) et copie les clips, pour `setAgents(worlds, clips, times)`. `context` et
    // le chargeur de `model` doivent survivre à l'objet ; `model` peut être détruit ensuite.
    static core::Result<std::unique_ptr<CrowdRenderer>> create(const renderer::RenderContext &context, const AnimatedModel &model,
                                                               const CrowdOptions &options = {});
    ~CrowdRenderer() override;
    CrowdRenderer(const CrowdRenderer &) = delete;
    CrowdRenderer &operator=(const CrowdRenderer &) = delete;

    // Os d'une palette d'agent (toutes les peaux du modèle à la suite) ; lots (un draw call chacun).
    std::uint32_t jointCount() const noexcept { return jointCount_; }
    std::size_t batchCount() const noexcept { return batches_.size(); }
    std::size_t agentCount() const noexcept { return agents_; }

    // Palettes d'un agent depuis sa pose (une transformation par nœud du modèle) : `jointCount()` matrices, à la suite.
    core::Result<> agentPalette(const Pose &pose, std::span<core::Mat4> out) const;

    // Agents de l'image : une matrice monde et une pose par agent (palettes calculées ici, sur le CPU, déterministe).
    core::Result<> setAgents(std::span<const core::Mat4> worlds, std::span<const Pose> poses);
    // A75.11 : agents qui jouent chacun un clip du modèle (`clips[i]` : indice dans `AnimatedModel::clips()`) au temps `times[i]`
    // (secondes, bouclé sur la durée du clip ; non fini : kInvalidArgument). Seulement pour une foule créée depuis un
    // `AnimatedModel` (sinon kInvalidArgument).
    core::Result<> setAgents(std::span<const core::Mat4> worlds, std::span<const std::uint32_t> clips, std::span<const float> times);
    // Variante bas niveau : palettes déjà calculées (`worlds.size() × jointCount()` matrices, agent par agent), ex. partagées par
    // des agents à la même pose ou calculées sur plusieurs fils.
    core::Result<> setAgentPalettes(std::span<const core::Mat4> worlds, std::span<const core::Mat4> palettes);

    // Enregistre un draw call instancié par lot dans `scene` (entre beginFrame, setCamera et endFrame). Une fois par image : les
    // tampons sont réécrits par le `setAgents` suivant.
    core::Result<CrowdDrawStats> draw(renderer::SceneRenderer &scene, bool wireframe = false);

    // G1484 : la foule entre aussi dans la pré-passe de profondeur de l'image, s'il y en a une (défaut : non). Les ombres de contact sont
    // alors calculées avant la scène (G1450) même avec une foule. À n'allumer que pour elles : dessiner la foule une fois de plus coûte
    // sinon plus que ce qu'elle évite. L'image change près de la foule (ombres de contact sans l'image de retard, bords de la
    // demi-résolution). Avant la première image de la foule ; plus tard, redonner leurs réglages aux ombres (`ShadowFeature::setSettings`,
    // les mêmes suffisent) : elles gardent sinon l'ancienne méthode.
    void setDepthPrepass(bool enabled) noexcept { depthPrepass_ = enabled; }
    bool depthPrepass() const noexcept { return depthPrepass_; }

    // M10 L8c : boîte MONDE de l'agent `agent` du dernier `setAgents` (vide hors limites) : chaque os pose la boîte, au repos, des
    // sommets qu'il influence dans les lots dessinés, par sa matrice de palette, puis la matrice de l'agent ; des poids dont la somme
    // n'est pas 1 sont suivis comme `poseBounds`. Contient tout sommet dessiné : rejet par vue d'ombre et cadre d'une ombre dédiée.
    renderer::Aabb agentBounds(std::size_t agent) const;
    // M10 L8c : empreinte de l'agent `agent` du dernier `setAgents` (matrice et clip ramené dans sa durée, ou pose, ou palette) : même
    // valeur tant qu'il ne bouge pas. 0 hors limites.
    std::uint64_t agentRevision(std::size_t agent) const noexcept;

    // renderer::ShadowCasterSource (M10 L8c) : appelés par ShadowFeature. `items` : numéros d'agents du dernier `setAgents`
    // (kOutOfRange au-delà) ; instances en monde dans un tampon propre aux ombres ; la variante profondeur seule est compilée au
    // premier appel.
    core::Result<> prepareShadowDraws(std::span<const std::uint32_t> items) override;
    core::Result<std::uint32_t> recordShadowDraws(rhi::CommandEncoder &encoder, const glm::mat4 &viewProjection, std::uint32_t first,
                                                  std::uint32_t count) override;

  private:
    CrowdRenderer(rhi::Device &device, renderer::PipelineCache &pipelines) : device_(device), pipelines_(pipelines) {}
    core::Result<> agentPalette(const Pose &pose, std::span<core::Mat4> out, std::vector<core::Mat4> &nodes) const;
    core::Result<> setPoses(std::span<const core::Mat4> worlds, std::span<const Pose> poses);
    core::Result<> upload(std::span<const core::Mat4> worlds);
    core::Result<> ensureBuffer(renderer::GpuBuffer &buffer, std::uint64_t bytes, rhi::BufferUsage usage, const char *name,
                                bool &recreated);

    struct Batch
    {
        const renderer::Mesh *mesh = nullptr;
        std::shared_ptr<renderer::ShaderProgram> program;
        // G1420 : le même sans le calcul des lumières de surface, compilé au premier dessin dans une scène qui n'en a pas.
        std::shared_ptr<renderer::ShaderProgram> programWithoutAreaLights;
        // G1484 : ceux de la pré-passe (et de la scène qui la suit), par sortie des normales et par présence de lampes de surface.
        std::map<std::vector<renderer::Define>, std::shared_ptr<renderer::ShaderProgram>> prepassPrograms;
        std::vector<renderer::Define> defines; // ceux de `program`
        std::shared_ptr<renderer::PbrMaterial>
            material; // son groupe, lu à chaque dessin (il change si les paramètres d'une copie changent)
        rhi::CullMode cull = rhi::CullMode::kNone;
        renderer::GpuBuffer influences; // uvec4 os (relatifs à la peau + début de la peau) + vec4 poids par sommet
    };
    core::Result<std::shared_ptr<renderer::ShaderProgram>> batchProgram(Batch &batch, bool areaLights);
    core::Result<std::shared_ptr<renderer::ShaderProgram>> prepassProgram(Batch &batch, const renderer::SceneDrawInfo &info);

    rhi::Device &device_;
    renderer::PipelineCache &pipelines_;
    bool depthPrepass_ = false;
    renderer::ShaderLibrary *library_ = nullptr; // M10 L8c : variante d'ombre, compilée au premier besoin
    std::filesystem::path shaderDirectory_;
    std::shared_ptr<renderer::ShaderProgram> shadowProgram_;
    std::unique_ptr<assets::RenderModel> ownedRender_; // A75.11 : modèle au repos propre à la foule (détruit après les lots)
    std::vector<Clip> clips_;                          // A75.11 : clips du modèle animé
    Pose rest_;
    Pose pose_;                     // travail de setAgents(worlds, clips, times)
    std::vector<core::Mat4> nodes_; // travail de setAgents, d'un agent au suivant
    std::vector<int> parents_;
    std::vector<assets::SkinData> skins_;
    std::vector<std::uint32_t> skinOffsets_; // premier os de chaque peau dans la palette d'un agent
    std::uint32_t jointCount_ = 0;
    std::vector<Batch> batches_;
    std::size_t agents_ = 0;
    std::vector<core::Mat4> worlds_;   // matrices des agents (envoyées au draw, relatives à la caméra)
    std::vector<core::Mat4> palettes_; // palettes du dernier setAgents (agent par agent)
    std::vector<CrowdGpuInstance> scratch_;
    renderer::GpuBuffer paletteBuffer_;
    renderer::GpuBuffer instanceBuffer_;
    // M10 L8c : boîte au repos des sommets dessinés influencés par chaque os de la palette ; bornes de la somme des poids.
    std::vector<renderer::Aabb> jointBoxes_;
    float minWeightSum_ = 1.0f;
    float maxWeightSum_ = 1.0f;
    std::vector<std::uint64_t> revisions_;
    // Agents donnés par clips et temps : ce qui fixe leur pose. Leur empreinte n'est calculée que si on la demande (ombres).
    struct ClipAgent
    {
        std::uint32_t clip = 0;
        float time = 0.0f; // ramené dans le clip
    };
    std::vector<ClipAgent> clipAgents_;
    std::vector<CrowdGpuInstance> shadowScratch_;
    renderer::GpuBuffer shadowInstanceBuffer_;
    rhi::BindGroupHandle paletteGroup_;
};

} // namespace orosmo::anim
