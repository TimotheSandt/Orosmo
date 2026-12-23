// REN-32 et REN-37 (rendu) : plugin du graphe qui dessine les objets à mode de fusion (`BlendMode`) APRÈS les opaques de la passe
// « scene », avec le test de profondeur de la scène. Ordre fixe (docs/03 §11 bis) :
//   1. kOpaque, kMask, kMaskA2C, kDithered : écrivent la profondeur, dans l'ordre de dépôt (le test de profondeur suffit) ;
//   2. kBlend, kPremultiplied, kTransmission : de l'arrière vers l'avant (distance du centre de l'objet à la caméra), test de
//      profondeur SANS écriture ;
//   3. kAdditive : après les mélangés (priorité puis distance, déterministe), sans écriture de profondeur.
// Dans chaque groupe, la priorité de tri du matériau l'emporte sur la distance (petite priorité d'abord : dessinée en dessous).
// Le plugin s'enregistre avec `SceneRenderer::addFeature` AVANT les post-traitements et les superpositions : sa passe écrit
// `scene.color` (chargée, pas effacée) et lit/teste `scene.depth`, donc les passes suivantes (post-traitement, mise à l'échelle,
// historique) voient les transparents.
// REN-40 (M10 bis L5) : avec `SceneRenderer::transparencyMode() == TransparencyMode::kWeightedBlended` (lu au premier dépôt de
// l'image), le groupe 2 n'est plus trié mais accumulé par l'OIT pondéré (oit.hpp) : passes « transparents » (groupe 1 seul, s'il
// y en a), « transparents.oit.accumulate » (+ « transparents.oit.revealage » sans independentBlend), « transparents.oit.resolve »
// (composition sur la couleur de la scène), puis « transparents.additive » (groupe 3, s'il y en a). Sans ce réglage, rien ne
// change (mêmes passes, mêmes pipelines, mêmes octets).
// M10 bis L9 (G1101) : un maillage à matériau PBR (`Mesh::material()`) garde son programme PBR (variante de `mesh_pbr.frag`,
// avec OROSMO_OIT pour l'accumulation) et son groupe 1 ; son opacité est celle de son matériau (alpha de la couleur de base),
// `TransparentMaterial::alpha` et `cutoff` ne s'appliquent qu'aux maillages de `mesh.frag`. `SceneRenderer::drawMesh` y confie
// les matériaux PBR mélangés quand l'OIT pondéré est actif (M10 bis L20 : par `receiveTransparent`, le plugin étant un « receveur
// de transparents », `RenderFeature::receivesTransparents`).
// Limites : kTransmission déposé ici se compose comme kBlend (la réfraction est faite par la passe « transmission » de
// `SceneRenderer`, pour les matériaux PBR transmissifs dessinés par `drawMesh`, REN-38) ; kMaskA2C se comporte comme kMask (le RHI
// n'a ni MSAA ni alpha-to-coverage) ; le seuil et l'opacité sont par objet, pas par texel.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/blend_mode.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/oit.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_feature.hpp"
#include "orosmo/renderer/scene_renderer.hpp"
#include "orosmo/renderer/shader_library.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace orosmo::renderer
{

// Matériau d'un objet transparent.
struct TransparentMaterial
{
    BlendMode mode = BlendMode::kBlend;
    float alpha = 1.0f;           // opacité : mélange (kBlend...), part de pixels gardés (kDithered), comparée au seuil (kMask)
    float cutoff = 0.5f;          // seuil de kMask / kMaskA2C : le pixel est rejeté si alpha < cutoff
    std::int32_t priority = 0;    // priorité de tri : l'emporte sur la distance (petite valeur : dessiné d'abord, donc dessous)
    glm::vec3 centerOffset{0.0f}; // centre de l'objet pour le tri, relatif à `Mesh::position` (grands objets : décaler ou prioriser)
};

struct TransparentStats
{
    std::uint32_t submitted = 0; // objets déposés pour l'image
    std::uint32_t opaque = 0;    // groupe 1
    std::uint32_t blended = 0;   // groupe 2
    std::uint32_t additive = 0;  // groupe 3
    std::uint32_t drawCalls = 0;
    std::uint32_t weightedBlended = 0;      // REN-40 : objets du groupe 2 accumulés par l'OIT (0 en mode trié)
    OitPasses oitPasses = OitPasses::kAuto; // REN-40 : organisation de l'accumulation de cette image (kAuto : pas d'OIT)
};

class TransparentFeature final : public RenderFeature
{
  public:
    static constexpr const char *kName = "transparents";
    static constexpr const char *kPassName = "transparents";
    // REN-40 : passes de l'OIT pondéré (mode kWeightedBlended seulement).
    static constexpr const char *kOitAccumulatePass = "transparents.oit.accumulate";
    static constexpr const char *kOitRevealagePass = "transparents.oit.revealage"; // repli sans independentBlend
    static constexpr const char *kOitResolvePass = "transparents.oit.resolve";
    static constexpr const char *kAdditivePass = "transparents.additive";
    ~TransparentFeature() override;
    TransparentFeature(const TransparentFeature &) = delete;
    TransparentFeature &operator=(const TransparentFeature &) = delete;

    // `shaderDirectory` : shaders/rhi (mesh.vert, mesh.frag).
    static core::Result<std::unique_ptr<TransparentFeature>> create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                                    const std::filesystem::path &shaderDirectory);
    // A75.4 : même fabrique depuis un `RenderContext`.
    static core::Result<std::unique_ptr<TransparentFeature>> create(const RenderContext &context)
    {
        return create(context.device(), context.library(), context.pipelines(), context.shaderDirectory());
    }

    std::string name() const override { return kName; }
    core::Result<> prepare(const FrameData &frame) override;
    core::Result<> declarePasses(RenderGraphBuilder &builder) override;
    // A61 C : la passe n'existe que si des objets sont déposés ; elle lit les dépôts de l'image à l'exécution.
    std::optional<std::uint64_t> passSignature() const override;
    void frameEnded() noexcept override;
    // M10 bis L20 (A153 point 4) : receveur de transparents (`RenderFeature::receivesTransparents`) : `receiveTransparent` dépose le
    // maillage (`submit`) avec `TransparentMaterial{.mode = mode, .alpha = 1}` (l'opacité d'un matériau PBR est la sienne).
    bool receivesTransparents() const noexcept override { return true; }
    core::Result<> receiveTransparent(SceneRenderer &scene, Mesh &mesh, BlendMode mode) override;

    // REN-40 : organisation de l'accumulation de l'OIT. kAuto (défaut) : une passe avec `Capabilities::independentBlend`, deux
    // sinon ; kTwoPasses : toujours deux (test du repli, mesure) ; kSinglePass sans independentBlend : deux (oitPassesFor). Lu au
    // premier dépôt de l'image.
    void setOitPasses(OitPasses passes) noexcept { oitPassesRequested_ = passes; }
    OitPasses oitPasses() const noexcept { return oitPassesRequested_; }

    // Dépose un objet pour l'image (entre `SceneRenderer::setCamera` et `endFrame`). La géométrie de `mesh` est utilisée ; son
    // programme est remplacé par celui du plugin (éclairage de mesh.frag, sortie avec alpha). La transformation est copiée au dépôt
    // (`SceneRenderer::recordModelSlice`) : un même maillage peut être déposé plusieurs fois avec des poses différentes. Ses tampons
    // doivent rester valides jusqu'à `endFrame`. Les dépôts valent pour une image, même si `endFrame` échoue (`frameEnded`).
    // Retourne l'indice de dépôt (celui de `drawOrder`).
    core::Result<std::uint32_t> submit(SceneRenderer &scene, Mesh &mesh, const TransparentMaterial &material);

    // Ordre de dessin de la dernière image : indices de dépôt, dans l'ordre exécuté (tests, outils de debug).
    const std::vector<std::uint32_t> &drawOrder() const noexcept { return lastOrder_; }
    const TransparentStats &stats() const noexcept { return stats_; }

    struct Entry
    {
        rhi::PipelineHandle pipeline;
        std::uint32_t modelOffset = 0; // tranche du modèle de ce dépôt dans FrameResources::modelGroup
        rhi::BindGroupHandle textureGroup;
        rhi::BufferHandle vertexBuffer;
        rhi::BufferHandle indexBuffer;
        std::uint32_t indexCount = 0;
        std::int32_t baseVertex = 0; // Mesh::vertexOffset
        TransparentMaterial material;
        glm::vec3 center{0.0f}; // monde
        std::uint32_t sequence = 0;
        bool weightedBlended = false;           // REN-40 : accumulé par l'OIT (`pipeline` : accumulation)
        rhi::PipelineHandle revealagePipeline;  // REN-40, repli en deux passes : révélation seule
        std::uint32_t pushSize = 16;            // M10 bis L9 : octets de constantes du programme (4 pour mesh_pbr.frag)
        std::shared_ptr<const PbrMaterial> pbr; // M10 bis L9 : matériau PBR gardé (son groupe 1) jusqu'à la fin de l'image
    };

  private:
    // Dessins d'une passe (REN-40 : le mode trié n'a qu'une passe, kAll).
    enum class Draws : std::uint8_t
    {
        kAll,
        kDepthWriters,  // groupe 1
        kOitAccumulate, // groupe 2 accumulé (pipeline d'accumulation)
        kOitRevealage,  // groupe 2 accumulé (pipeline de révélation, repli en deux passes)
        kAdditive,      // groupe 3
    };

    TransparentFeature() = default;
    core::Result<> play(RenderPassContext &ctx, Draws draws);
    core::Result<> resolve(RenderPassContext &ctx, RgTexture accumulation, RgTexture revealage, RgTexture scene);
    void takeFrame();
    void declareScenePass(RenderGraphBuilder &builder, const char *name, Draws draws);
    core::Result<std::shared_ptr<ShaderProgram>> oitProgram(int variant);

    rhi::Device *device_ = nullptr;
    ShaderLibrary *library_ = nullptr;
    std::filesystem::path shaderDirectory_;
    PipelineCache *pipelines_ = nullptr;
    std::shared_ptr<ShaderProgram> program_;
    std::array<std::shared_ptr<ShaderProgram>, 3> oitPrograms_{}; // OROSMO_OIT = 1, 2, 3
    std::shared_ptr<ShaderProgram> resolveProgram_;
    rhi::SamplerHandle sampler_;
    std::vector<rhi::BindGroupHandle> resolveGroups_; // groupes de la composition précédente (destruction différée par le RHI)
    OitPasses oitPassesRequested_ = OitPasses::kAuto;
    bool frameStarted_ = false;  // premier dépôt de l'image fait : mode et organisation lus
    bool frameWeighted_ = false; // mode de l'image : OIT pondéré
    OitPasses frameOitPasses_ = OitPasses::kSinglePass;
    bool frameTaken_ = false;  // dépôts triés et pris par la première passe exécutée
    std::vector<Entry> frame_; // dépôts de l'image en cours d'exécution
    std::vector<Entry> entries_;
    // Pipelines déjà trouvés pour une sorte de dépôt de l'image (G1465) : mille vitres pareilles ne refont pas leur état.
    static constexpr std::uint32_t kNoPbr = 0xFFFFFFFFu;
    struct SubmitMemo
    {
        std::uint64_t generation = 0; // SceneRenderer::programGeneration
        BlendMode mode{};
        std::uint32_t features = 0; // variante du matériau PBR ; kNoPbr : aucun
        rhi::CullMode cull{};
        rhi::FrontFace frontFace{};
        std::shared_ptr<const VertexLayouts> layouts;
        rhi::PipelineHandle pipeline;
        rhi::PipelineHandle revealagePipeline;
        bool weightedBlended = false;
        std::uint32_t pushSize = 0;
    };
    core::Result<> choosePipelines(SceneRenderer &scene, const Mesh &mesh, BlendMode mode, Entry &e);
    std::vector<SubmitMemo> memos_;
    const SceneRenderer *frameScene_ = nullptr; // renderer du premier dépôt de l'image, et ce qu'il en a lu
    SceneDrawInfo frameInfo_;
    std::vector<std::uint32_t> lastOrder_;
    glm::vec3 cameraPosition_{0.0f};
    TransparentStats stats_;
};

// Ordre de dessin d'une image : indices de `entries` triés par groupe, priorité, puis distance à `camera` (de l'arrière vers l'avant ;
// égalité : ordre de dépôt). Pure (testable sans GPU).
std::vector<std::uint32_t> sortTransparents(std::span<const TransparentFeature::Entry> entries, const glm::vec3 &camera);

} // namespace orosmo::renderer
