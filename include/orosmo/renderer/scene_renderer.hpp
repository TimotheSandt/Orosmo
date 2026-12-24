// Rendu d'une scène 3D : cible de rendu de la scène, caméra, lumières et données par image (REN-03) liées par le groupe 0, dessin de
// maillages, puis fin d'image (post-traitements, historique temporel, mise à l'échelle vers la destination, génération d'images,
// plugins). Depuis M5 (REN-01), tout passe par un graphe de passes (`render_graph.hpp`) construit et exécuté par `endFrame` :
// `drawMesh` / `drawDebug` ENREGISTRENT des dessins, joués par la passe « scene » ; les plugins (`RenderFeature`) y ajoutent leurs
// passes. Remplace l'ancien couple `Renderer` / `Renderer3D` avec les mêmes options, sans état global.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/aov.hpp"
#include "orosmo/renderer/camera.hpp"
#include "orosmo/renderer/debug_view.hpp"
#include "orosmo/renderer/debug_draw.hpp"
#include "orosmo/renderer/frame_data.hpp"
#include "orosmo/renderer/frame_ring.hpp"
#include "orosmo/renderer/fullscreen_blit.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/half_lighting.hpp"
#include "orosmo/renderer/light.hpp"
#include "orosmo/renderer/material.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/oit.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_feature.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/render_graph.hpp"
#include "orosmo/renderer/render_target.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/transmission.hpp"
#include "orosmo/renderer/upscaling.hpp"
#include "orosmo/rhi/device.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace orosmo::renderer
{

struct SceneRendererConfig
{
    // Dossier des shaders du moteur : `mesh.vert`, `mesh.frag`, `blit.vert`, `blit.frag` (shaders/rhi/). Vide avec la fabrique
    // qui prend un `RenderContext` : celui du contexte.
    std::filesystem::path shaderDirectory;
    // Images en vol (perf M5) : profondeur de l'anneau des données par image (FrameData, caméra, tranches de modèle, lignes de
    // debug). 0 (défaut, A61 G) : celle du périphérique (`rhi::Device::framesInFlight`). Une valeur plus petite que celle du
    // périphérique est refusée par `create` (kInvalidArgument : une zone serait réécrite pendant que le GPU la lit) ; plus grande,
    // elle reste juste.
    std::uint32_t framesInFlight = 0;
    // A61 C : graphe de passes gardé d'une image à l'autre tant que les plugins, les cibles et les tailles ne changent pas (voir
    // `RenderFeature::passSignature`). Faux : reconstruit à chaque image (comportement d'avant M8, pour mesurer).
    bool cacheRenderGraph = true;
};

// Dessin externe joué dans la passe « scene » (REN-28, `SceneRenderer::drawCustom`) : la cible et l'origine du rendu relatif à la
// caméra (à retrancher des positions monde ; 0 sinon). Le rappel reçoit l'encodeur de la passe ouverte et le groupe 0 (caméra,
// lumières, FrameData), à lier après son pipeline.
struct SceneDrawInfo
{
    std::vector<rhi::Format> colorFormats;
    rhi::Format depthFormat = rhi::Format::kD32Float;
    glm::vec3 cameraOrigin{0.0f};
    // M10 bis L10 (G169, G170) : de quoi dessiner comme `drawMesh`. AOV de la cible (couleur 0 puis `AovLayout(aovs)`), définitions
    // de l'image (`shaderDefines()` résolues à beginFrame : GI, forward+, AOV), historique de mouvement (`motionHistory()`) et mode
    // d'affichage de debug.
    AovSet aovs;
    std::vector<Define> defines;
    TransformHistory history;
    DebugView debugView = DebugView::kNone;
    // Pré-passe de profondeur de l'image : 0 aucune ; sinon la valeur du drapeau des programmes de maillage (premier entier des
    // constantes poussées) : 2, ou 3 si elle écrit aussi l'AOV des normales (G1312). Un dessin externe y entre en donnant son second
    // rappel à `drawCustom` : pipeline de `depthPrepassState`, et pipeline de scène testé avec `kAfterPrepassDepth`.
    std::int32_t prepassFlag = 0;
};
// État du même dessin dans la pré-passe : mêmes attachements, profondeur écrite, aucune couleur, sauf les normales si `prepassFlag`
// vaut 3 (`normals` : leur attachement, `AovLayout::index`).
GraphicsState depthPrepassState(GraphicsState state, std::int32_t prepassFlag, std::optional<std::uint32_t> normals);
// Test de profondeur du dessin de scène d'un objet déjà dans la pré-passe : sa profondeur est retrouvée, pas réécrite.
inline constexpr rhi::DepthState kAfterPrepassDepth{true, false, rhi::CompareOp::kGreaterEqual};
using SceneDrawCallback = std::function<core::Result<>(rhi::CommandEncoder &encoder, rhi::BindGroupHandle frameGroup)>;

struct FrameOptions
{
    std::array<float, 4> clearColor{0.0f, 0.0f, 0.0f, 1.0f};
    bool clearDepth = true;
};

class SceneRenderer
{
  public:
    enum class JitterMode : std::uint8_t
    {
        kAuto,   // suite de Halton(2,3) tant qu'un mode temporel est actif
        kManual, // la valeur donnée à setCameraJitter
    };

    static core::Result<std::unique_ptr<SceneRenderer>> create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                               const SceneRendererConfig &config);
    // A75.4 : même fabrique depuis un `RenderContext` (dossier des shaders du contexte si `config.shaderDirectory` est vide).
    static core::Result<std::unique_ptr<SceneRenderer>> create(const RenderContext &context, SceneRendererConfig config = {});
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer &) = delete;
    SceneRenderer &operator=(const SceneRenderer &) = delete;

    // ── Configuration (mêmes options que l'ancien `Renderer`) ───────────────────────────────────────────────────────
    void setOutputResolution(int width, int height) noexcept;
    int outputWidth() const noexcept { return outputWidth_; }
    int outputHeight() const noexcept { return outputHeight_; }
    void setRenderScale(float scale) noexcept; // dans (0, 1] ; < 1 active la mise à l'échelle
    float renderScale() const noexcept { return renderScale_; }
    // Mise à l'échelle désactivée : le mode actif n'est pas exécuté, la scène est copiée 1:1 sur la destination. Exception (A147) :
    // à l'échelle 1, un mode temporel (`IUpscaleMode::runsAtNativeScale`, TAAU) s'exécute quand même (anticrénelage) ; choisir
    // « bilinear-blit » pour la copie 1:1.
    void setUpscalingEnabled(bool enabled) noexcept { upscalingEnabled_ = enabled; }
    bool upscalingEnabled() const noexcept { return upscalingEnabled_; }
    // A63 : dessiner la scène directement dans la sortie d'endFrame (désactivé par défaut). Appliqué seulement aux images où la copie
    // 1:1 « upscale » serait la seule passe entre la scène et la sortie : pas de mise à l'échelle ni de mode actif, pas
    // d'historique, de génération d'images, de post-traitement (IPostProcessPass) ni d'AOV, sortie de même format et de même taille
    // que la couleur de scène, aucun plugin qui post-traite la scène (`RenderFeature::postProcessesScene`), sortie échantillonnable
    // (`kSampled`). Ces images-là, la couleur de scène vue par les plugins EST la sortie (même ressource du graphe) et
    // la cible de scène (`sceneTarget`, `saveColorPng`) n'est pas écrite. La sortie doit pouvoir servir de cible avec la
    // profondeur de la scène : pas le framebuffer de fenêtre OpenGL (refusé par le backend).
    // G1344 : avec un post-traitement, la scène garde sa cible, mais le dernier effet, s'il sait le faire
    // (`RenderFeature::canPresentScene` : tonemapping), écrit la sortie lui-même au lieu de la scène, sans copie « upscale » : mêmes
    // conditions, tout format de sortie, AOV permis, et aucun plugin enregistré après lui ne touche à la scène
    // (`leavesSceneColor`). La cible de scène garde alors l'image d'avant cet effet.
    // G1491 : un effet qui sait corriger la sortie sur place (`RenderFeature::refinesOutput` : SMAA) laisse celui d'avant l'écrire, si elle
    // est en RGBA8 échantillonnable.
    void setRenderIntoOutput(bool enabled) noexcept { renderIntoOutput_ = enabled; }
    bool renderIntoOutput() const noexcept { return renderIntoOutput_; }
    // Vrai si la dernière image construite par endFrame a dessiné la scène, ou son dernier effet, dans la sortie (sans copie).
    bool renderedIntoOutput() const noexcept { return renderedIntoOutput_; }

    void registerUpscaleMode(std::unique_ptr<IUpscaleMode> mode); // les modes enregistrés vivent autant que le renderer
    // Active un mode enregistré : il doit être supporté (`supports`) et s'initialiser (`initialize`), sinon faux et l'ancien mode
    // reste actif. L'ancien mode est arrêté (`shutdown`). « disabled » : aucun mode ; à échelle réduite la destination n'est alors
    // pas touchée, à l'échelle 1 la scène y est copiée 1:1.
    bool setActiveUpscaleMode(const std::string &name);
    std::string activeUpscaleMode() const;
    std::vector<std::string> registeredUpscaleModes() const;
    UpscaleRequirements activeUpscaleModeRequirements() const noexcept;
    void addPostProcessPass(std::unique_ptr<IPostProcessPass> pass);
    // Pendant l'exécution du graphe (depuis une passe ou un post-traitement), le retrait est différé à la fin d'endFrame.
    void removePostProcessPass(const std::string &name);
    // Remplace le mode de génération d'images (nul : aucun). Un mode non supporté ou qui ne s'initialise pas est refusé
    // (kUnsupported) et le mode actif est conservé.
    core::Result<> setFrameGenerationMode(std::unique_ptr<IFrameGenerationMode> mode);
    // Image produite par le mode de génération pendant le dernier endFrame (nulle sinon), valable jusqu'au prochain endFrame.
    rhi::TextureHandle generatedFrame() const noexcept { return generatedFrame_; }

    void setMotionVectorsEnabled(bool enabled) noexcept { motionVectorsEnabled_ = enabled; }
    bool motionVectorsEnabled() const noexcept { return motionVectorsEnabled_; }
    void setDepthAsTextureEnabled(bool enabled) noexcept { depthAsTextureEnabled_ = enabled; }
    // REN-17 : format de la couleur de la scène, appliqué au prochain `beginFrame`. kRGBA8Unorm (défaut, LDR) ; kRGBA16Float ou
    // kRGBA32Float pour une scène HDR (post-traitements HDR, `post_effects.hpp`). Un autre format est refusé (kInvalidArgument).
    core::Result<> setSceneColorFormat(rhi::Format format);
    rhi::Format sceneColorFormat() const noexcept { return sceneColorFormat_; }
    bool depthAsTextureEnabled() const noexcept { return depthAsTextureEnabled_; }
    void setDeltaTime(float seconds) noexcept { deltaTime_ = seconds; }
    void setJitterMode(JitterMode mode) noexcept { jitterMode_ = mode; }
    JitterMode jitterMode() const noexcept { return jitterMode_; }
    void setCameraJitter(const glm::vec2 &jitter) noexcept
    {
        currentJitter_ = jitter;
        jitterMode_ = JitterMode::kManual;
    }
    const glm::vec2 &cameraJitter() const noexcept { return currentJitter_; }
    void setJitterSequenceLength(std::uint32_t length) noexcept;
    // Longueur de la suite de jitter de la dernière image commencée : celle du mode exécuté s'il en impose une
    // (`IUpscaleMode::jitterSequenceLength`, TAAU), sinon `setJitterSequenceLength` (16 par défaut).
    std::uint32_t jitterSequenceLengthInUse() const noexcept { return jitterLengthInUse_; }
    void resetTemporalHistory() noexcept { resetHistoryNextFrame_ = true; }

    // REN-02 : rendu relatif à la caméra. La caméra est à l'origine de la matrice envoyée et chaque maillage est placé par rapport
    // à elle (translation - position de la caméra) : la précision ne dépend plus de la distance au centre du monde.
    void setCameraRelative(bool enabled) noexcept { cameraRelative_ = enabled; }
    bool cameraRelative() const noexcept { return cameraRelative_; }

    // Lumières lues par les shaders ; sans appel, une lumière ambiante nulle. Peut être appelé après beginFrame : chaque dessin
    // enregistré utilise les lumières choisies au moment de son `drawMesh`.
    void setLights(LightManager *lights);
    // G1420 : tant qu'aucune lumière de surface n'a été ajoutée aux lumières de la scène (`LightManager::hadAreaLight`), les programmes de
    // maillage sont compilés sans leur calcul (définition OROSMO_NO_AREA_LIGHTS de `shaderDefines()`) : moitié moins d'instructions. La
    // première les fait recompiler, une fois pour toutes. `keepAreaLights()` avant la première image évite cette compilation à un jeu dont
    // la première lumière de surface (ou le premier objet lumineux) n'apparaît qu'en cours de partie.
    void keepAreaLights();

    // REN-04 : pré-passe de profondeur (docs/03 §9 : « pré-passe de profondeur -> clusters -> passe principale »). Activée, la passe
    // « depth-prepass » joue les maillages (`drawMesh`, hors fil de fer) sans écrire la couleur, puis la passe « scene » garde cette
    // profondeur (test « plus grand ou égal », sans écriture) : chaque pixel n'est éclairé qu'une fois. Les lots
    // d'instances (`InstanceRenderer`) y sont aussi ; les autres dessins externes (`drawCustom` sans second rappel : foules, objets
    // pilotés par le GPU) et les lignes de debug n'y sont pas (ils testent et écrivent la profondeur comme avant). Prise
    // en compte au `beginFrame` suivant. Désactivée par défaut (image et coût inchangés).
    void setDepthPrepass(bool enabled) noexcept { depthPrepass_ = enabled; }
    bool depthPrepass() const noexcept { return depthPrepass_; }
    // G1312 : tuiles de l'éclairage à demi-résolution demandées par les plugins (`RenderFeature::halfLightingTiles`), et celle des lumières
    // de surface (`setHalfAreaLights`) quand il y en a une à y mettre ; 0 : aucune, ou périphérique sans compute. Non nul : pré-passe,
    // normales et profondeur échantillonnable, même sans `setDepthPrepass`.
    std::uint32_t halfLightingTiles() const noexcept;
    const HalfLighting &halfLighting() const noexcept { return half_; }
    // G1315 : bords de l'éclairage à demi-résolution ; `kExact` par défaut. Pris en compte au `beginFrame` suivant (programmes
    // recompilés). En `kFast`, un dessin externe absent de la pré-passe compile ses programmes de maillage avec
    // OROSMO_OUTSIDE_PREPASS (calcul entier), comme les foules et `GpuScene`.
    void setHalfLightingEdges(HalfLightingEdges edges) noexcept { halfEdges_ = edges; }
    HalfLightingEdges halfLightingEdges() const noexcept { return halfEdges_; }
    // G1380, G1470 : lumières locales sans ombre (lumières de surface, ponctuelles, projecteurs) calculées à demi-résolution (tuile
    // `kHalfAreaTile`, passe « area.half ») pour mesh.frag ; faux par défaut. Calcul entier aux bords d'objets et là où leur somme change
    // trop vite pour être agrandie (pied d'une lampe posée sur une surface, reflet étroit), pour celles qui ont une ombre, et pour les
    // matériaux PBR (leur lobe dépend de la rugosité du pixel). Sans effet tant qu'il n'y en a pas assez (`setHalfAreaMinimum` ; la tuile
    // reste kHalfAreaKeptFrames images après la dernière : une lampe qui clignote ne fait pas recompiler les programmes). Comme la
    // demi-résolution d'un plugin : pré-passe et normales, pris en compte au `beginFrame` suivant. La tuile est faite des lumières d'un
    // seul LightManager : une image dont les dessins en ont plusieurs est calculée en entier, et la tuile n'est plus faite ensuite (un
    // avertissement ; `setHalfAreaLights` la rend). Avec une autre demi-résolution ou les bords rapides : `endFrame` refuse, comme pour les
    // autres liaisons des plugins (kUnsupported).
    void setHalfAreaLights(bool enabled) noexcept
    {
        halfAreaLights_ = enabled;
        severalLights_ = false;
        halfEmptied_ = false;
    }
    bool halfAreaLights() const noexcept { return halfAreaLights_; }
    static constexpr std::uint32_t kHalfAreaKeptFrames = 120;
    // G1422 : la tuile n'est faite qu'à partir de ce nombre de lumières à y mettre (`LightManager::unshadowedAreaLightCount`) : en dessous,
    // le calcul à chaque pixel coûte moins cher qu'elle. `shared` : une autre demi-résolution (éclairage global, ombres) a déjà payé la
    // pré-passe avec normales et le repère. En forward+, le double : un pixel n'y calcule que les lampes de son cluster. Une fois faite,
    // elle reste tant que le nombre ne descend pas d'un quart sous le seuil, puis encore kHalfAreaKeptFrames images. Zéro : comme un.
    struct HalfAreaMinimum
    {
        std::uint32_t alone = 10;
        std::uint32_t shared = 3;
        // G1470 : la même chose pour les ponctuelles et projecteurs sans ombre, moins chers à calculer. Les deux sortes s'additionnent :
        // 5 lumières de surface sur 10 et 16 ponctuelles sur 32 suffisent.
        std::uint32_t localsAlone = 32;
        std::uint32_t localsShared = 6;
        // G1471 : lumières de surface à partir desquelles les pixels que la tuile ne sait pas agrandir sont calculés à part, une fois pour
        // toutes (passe « area.edges ») : en dessous, elle coûte plus que le calcul entier dans la scène.
        std::uint32_t edges = 32;
        // En forward+ : jamais. Un pixel de bord n'y calcule que les lumières de son cluster : la passe fait gagner peu avec beaucoup
        // d'objets, et perd autant avec peu d'objets.
        std::uint32_t edgesClustered = std::numeric_limits<std::uint32_t>::max();
    };
    void setHalfAreaMinimum(const HalfAreaMinimum &minimum) noexcept { halfAreaMinimum_ = minimum; }
    const HalfAreaMinimum &halfAreaMinimum() const noexcept { return halfAreaMinimum_; }

    // REN-40 (M10 bis L5) : rendu des objets mélangés (oit.hpp). kSorted (défaut) : tri par objet, image inchangée ;
    // kWeightedBlended : OIT pondéré, indépendant de l'ordre. Lu par `TransparentFeature` à chaque dépôt (`submit`), donc pour
    // l'image en cours si l'appel précède les dépôts. M10 bis L9 (G1101) : en kWeightedBlended, un maillage à matériau PBR
    // mélangé (`Mesh::material()` de mode kBlend ou kPremultiplied, glTF BLEND d'un `RenderModel`) dessiné par `drawMesh` est
    // confié à la `TransparentFeature` enregistrée (accumulé avec ses dépôts) ; sans elle, ou en kSorted, il reste dans la passe de
    // scène, sans tri, comme avant.
    void setTransparencyMode(TransparencyMode mode) noexcept { transparencyMode_ = mode; }
    TransparencyMode transparencyMode() const noexcept { return transparencyMode_; }

    // M10 bis L9 (REN-12c, REN-38) : transmission. Un dessin dont le mode lit la scène (`BlendModeState::readsSceneColor`,
    // kTransmission : matériau PBR transmissif, `PbrMaterial::blend()`) n'est pas joué par la passe « scene » : après elle, la passe
    // « transmission.copy » recopie la couleur de la scène opaque dans une texture gardée avec sa chaîne de mips (liée à la
    // liaison `kTransmissionColorBinding` du groupe 0), puis la passe « transmission » joue ces dessins (test de profondeur sans
    // écriture), avant les passes des plugins (transparents, OIT, post-traitements). Sans tel dessin dans l'image, aucune des deux
    // passes n'existe, la texture n'est pas créée et le groupe 0 ne change pas : image et coût inchangés.
    // Dessins transmissifs de la dernière image (0 : passes absentes).
    std::uint32_t transmissionDrawCount() const noexcept { return transmissionDraws_; }
    // Copie de la scène de la dernière image qui en a eu une (nulle avant) : taille de rendu, format de la couleur, mips complets.
    rhi::TextureHandle transmissionColor() const noexcept { return transmissionColor_; }
    // G1340 : partie de cette copie écrite à la dernière image (texels du niveau 0) : le rectangle d'écran que les dessins
    // transmissifs peuvent lire, niveaux 0 et 1 seulement, quand leurs matériaux sont lisses (niveau de mip sous 1) et leurs sommets
    // fixes ; sinon toute l'image et tous ses mips. Hors de ce rectangle, le contenu de la copie est quelconque.
    rhi::Rect transmissionCopyArea() const noexcept
    {
        return transmissionRead_.levels > 0 ? transmissionRead_.area : rhi::Rect{0, 0, transmissionSize_.width, transmissionSize_.height};
    }
    // M10 bis L9 : programme PBR du matériau avec les définitions de l'image en cours (celles de `drawMesh`) et `extraDefines` en
    // plus (ex. OROSMO_OIT pour l'accumulation de TransparentFeature). Entre beginFrame et endFrame.
    core::Result<std::shared_ptr<ShaderProgram>> pbrProgram(std::uint32_t features, const std::vector<Define> &extraDefines);
    // Change quand `pbrProgram` rend d'autres programmes que pour le dessin d'avant, même au milieu d'une image (première lumière de
    // surface, G1420) : pour qui garde leurs pipelines d'un dessin à l'autre (`TransparentFeature`).
    std::uint64_t programGeneration();
    // Origine du rendu relatif, celle du dernier `setCamera` (`SceneDrawInfo::cameraOrigin` sans la copie des formats) ; zéro sans lui.
    const glm::vec3 &cameraOrigin() const noexcept { return cameraOrigin_; }

    // ── Plugins de rendu (REN-01) ───────────────────────────────────────────────────────────────────────────────────
    // Enregistre un plugin : ses passes sont ajoutées au graphe à chaque `endFrame`, dans l'ordre d'enregistrement (les plugins qui
    // répondent vrai à `staysAfterOthers` passent après tous les autres). Refusé
    // (kUnsupported) si `supports` est faux, (kAlreadyExists) si un plugin du même nom existe, (kBusy) pendant une image (entre
    // beginFrame et la fin d'endFrame). Renvoie le plugin (non possédé).
    core::Result<RenderFeature *> addFeature(std::unique_ptr<RenderFeature> feature);
    // Retire un plugin. Pendant une image (entre beginFrame et la fin d'endFrame), le retrait est différé à la fin de l'image : ses
    // définitions de shader et ses liaisons du groupe 0 restent cohérentes avec les dessins déjà enregistrés.
    void removeFeature(const std::string &name);
    std::vector<std::string> featureNames() const;
    // Plugin enregistré sous ce nom ; nul s'il n'y en a pas. Pour un rappel qui règle son plugin à chaque image : `removeFeature` peut
    // l'avoir détruit depuis, un pointeur gardé ne vaudrait plus rien.
    RenderFeature *findFeature(std::string_view name) const noexcept;
    // G1400 : un plugin enregistré dessine des ombres en temps réel (à donner à `LightManager::setRealtimeShadows`).
    bool drawsRealtimeShadows() const noexcept;

    // A61 C : graphe de passes gardé d'une image à l'autre. `endFrame` le reconstruit seulement quand un plugin, un post-traitement,
    // un mode (mise à l'échelle, génération d'images, debug), une cible (format, AOV, profondeur, historique) ou une taille change,
    // ou qu'un plugin rend une autre `RenderFeature::passSignature` (un plugin sans signature : reconstruit à chaque image). Les
    // `prepare` des plugins sont appelés à chaque image, tous avant les `declarePasses` d'une reconstruction.
    void setRenderGraphCaching(bool enabled) noexcept;
    bool renderGraphCaching() const noexcept { return graphCaching_; }
    // Reconstructions du graphe depuis la création (une image qui réutilise le graphe n'en ajoute pas).
    std::uint64_t graphBuildCount() const noexcept { return graphBuilds_; }
    // Vrai si la dernière image (endFrame) a réutilisé le graphe de l'image précédente.
    bool graphReused() const noexcept { return graphReused_; }
    // Graphe de la dernière image (ordre d'exécution, passes écartées, ressources transitoires).
    const RenderGraph &renderGraph() const noexcept { return graph_; }

    // ── Sorties auxiliaires (REN-21, REN-41) ────────────────────────────────────────────────────────────────────────
    // Demande un AOV : la cible de scène en reçoit une cible de plus à la prochaine image (kUnsupported si le périphérique n'a pas
    // assez d'attachements couleur). Sans demande (ni plugin qui en exige via `RenderFeature::requiredAovs`, ni vecteurs de
    // mouvement, ni mode de debug), la cible de scène n'a que sa couleur : aucune cible, aucun coût de plus.
    core::Result<> declareAov(Aov aov);
    void releaseAov(Aov aov) noexcept { aovDeclared_.remove(aov); }
    // Ensemble effectif : déclarés, exigés par les plugins, mouvement si `setMotionVectorsEnabled`.
    AovSet activeAovs() const;
    // Macros à donner à ShaderLibrary::loadGraphics pour un programme de maillage qui écrit les AOV actifs (à recharger si
    // l'ensemble change) ; vide sans AOV.
    std::vector<std::pair<std::string, std::string>> aovShaderDefines() const { return orosmo::renderer::aovShaderDefines(activeAovs()); }
    // A75.3 : toutes les définitions qu'un programme de maillage doit recevoir pour cette scène, dans un ordre stable : celles des
    // plugins (`RenderFeature::shaderDefines`, ex. OROSMO_FORWARD_PLUS, dans l'ordre d'enregistrement), OROSMO_NO_AREA_LIGHTS s'il n'y a
    // pas de lumière de surface (`keepAreaLights`), puis celles des AOV actifs.
    // Les maillages sans programme imposé (`Mesh::setProgram`) sont compilés avec elles au dessin ; un programme chargé à la main
    // les passe à `ShaderLibrary::loadGraphics` (ou à `ShadowFeature::receiverProgramWith`).
    std::vector<Define> shaderDefines() const;
    // M10 L7c-6 : définitions d'un programme de maillage dessiné AVEC une lightmap (`Mesh::setLightmap`, UV2, plugin de lightmaps
    // chargé) : `shaderDefines()` puis celles que les plugins demandent pour ces dessins (`RenderFeature::lightmapShaderDefines`,
    // ex. OROSMO_LIGHTMAP). Vide : aucun plugin n'en demande, aucun dessin ne lit de lightmap. Les maillages sans programme imposé
    // sont compilés avec elles au dessin ; un programme chargé à la main les reçoit et se donne par `Mesh::setLightmapProgram`.
    std::vector<Define> lightmapShaderDefines() const;
    // Compteur qui change chaque fois que `shaderDefines()` change (plugin ajouté ou retiré, AOV déclaré ou relâché, mode de
    // debug...) : un programme compilé avec une révision plus ancienne est à recharger. Les programmes résolus au dessin le sont
    // automatiquement.
    std::uint64_t revision() const;
    // Attachements de la cible de scène de la dernière image commencée.
    const AovLayout &aovLayout() const noexcept { return aovLayout_; }
    // Mode d'affichage de debug (REN-35) ; kNone (défaut) : aucun effet, aucune allocation. kNormals et kMotion demandent leur AOV
    // (le programme de maillage doit être compilé avec `aovShaderDefines()` APRÈS cet appel) ; kAlbedo, kOverdraw et kWireframe
    // remplacent le programme des maillages par un programme de debug ; kLod n'a d'effet que via `VisibilityOptions::lodColors`.
    // kLightmapUv (M10 L7c-1) aussi : il lit le second flux des UV2 (`Mesh::hasLightmapUvs`) ; un maillage sans UV2 est gris violet.
    // kCascades et kClusters (M10 bis, G1043) : macros OROSMO_CASCADE_DEBUG / OROSMO_CLUSTER_DEBUG ajoutées à `shaderDefines()`
    // (programmes de maillage à recharger, révision relancée) ; sans ombres directionnelles ni forward+, image inchangée.
    // kBusy pendant une image (entre beginFrame et la fin d'endFrame) : rien n'est changé.
    core::Result<> setDebugView(DebugView view);
    DebugView debugView() const noexcept { return debugView_; }

    // ── Données par image (REN-03) ──────────────────────────────────────────────────────────────────────────────────
    void setFrameEnvironment(const FrameEnvironment &environment) noexcept { environment_ = environment; }
    const FrameEnvironment &frameEnvironment() const noexcept { return environment_; }
    // Contenu envoyé au GPU par le dernier `endFrame` (groupe 0, binding kFrameDataBinding).
    const FrameData &frameData() const noexcept { return frameData_; }
    std::uint64_t frameIndex() const noexcept { return frameIndex_; }
    // Nombre de `beginFrame` réussis : identifie l'image ouverte, même quand l'image précédente a échoué dans `endFrame` (avant que
    // frameIndex n'avance).
    std::uint64_t frameSerial() const noexcept { return frameSerial_; }
    // Anneau des données par image : l'image `frameSerial()` écrit la zone `frameSerial() % framesInFlight()` (un tampon kUpload par
    // zone, une seule écriture par image, à endFrame). `frameRingBuffer()` : tampon de l'image ouverte ou de la dernière exécutée.
    std::uint32_t framesInFlight() const noexcept { return ring_.framesInFlight(); }
    rhi::BufferHandle frameRingBuffer() const noexcept { return ring_.buffer(); }

    // ── Image ───────────────────────────────────────────────────────────────────────────────────────────────────────
    // Prépare l'image : cible de la scène (taille de rendu = sortie × échelle), jitter. `encoder` reçoit toutes les commandes de
    // l'image, enregistrées par `endFrame` ; il doit vivre jusque-là.
    core::Result<> beginFrame(rhi::CommandEncoder &encoder, const FrameOptions &options = {});
    // Applique le jitter courant à la caméra et garde ses données : elles partent au GPU avec celles de l'image, à `endFrame` (la
    // dernière caméra donnée sert aux images suivantes tant qu'aucune autre ne la remplace).
    core::Result<> setCamera(Camera &camera);
    // Enregistre le dessin (pipeline, constantes et transformation sont résolus ici ; les tampons du maillage doivent rester
    // valides jusqu'à `endFrame`). Ancienne signature (gardée jusqu'à M10) : le maillage doit avoir un programme (`setProgram`).
    core::Result<> drawMesh(Mesh &mesh, const Camera &camera);
    // A75.6 : même dessin sans caméra ; le fil de fer vient de `setWireframe`, de la caméra donnée au dernier `setCamera`
    // (`Camera::wireframe`) ou du mode de debug kWireframe. Le programme est résolu ici s'il n'est pas imposé (A75.3) : matériau
    // (`Mesh::setMaterial`) ou programme par défaut de la disposition kColored ; kInvalidArgument sinon.
    core::Result<> drawMesh(Mesh &mesh);
    // A75.6 : fil de fer pour tous les maillages (en plus du rendu plein), comme `Camera::setWireframe`.
    void setWireframe(bool enabled) noexcept { wireframe_ = enabled; }
    bool wireframe() const noexcept { return wireframe_; }
    // REN-34 : dessine les segments de `debug` dans la passe de scène (après setCamera). Sans segment ou désactivé : rien (aucun
    // coût). Les shaders `debug_line.vert/frag` sont chargés au premier appel. Les segments sont copiés à l'appel.
    core::Result<> drawDebug(const DebugDraw &debug);
    // REN-28 : dessin externe (InstanceRenderer), enregistré à sa place parmi les dessins et joué dans la passe « scene ». Après
    // setCamera ; `info` donne les formats de la cible (pipelines) et l'origine du rendu relatif à la caméra.
    // La version non constante tient compte d'une première lumière de surface ajoutée depuis beginFrame (G1420).
    core::Result<SceneDrawInfo> sceneDrawInfo();
    core::Result<SceneDrawInfo> sceneDrawInfo() const;
    // M10 bis L10 : historique de mouvement de l'image ouverte, celui que `drawMesh` donne à `Mesh::prepareTransform` : numéro
    // d'image non nul seulement si l'AOV de mouvement est actif (à donner à `VisibilityOptions::motionFrame` ou `TransformTrack`).
    TransformHistory motionHistory() const noexcept;
    // `prepass` (facultatif) : le même dessin pour la pré-passe de profondeur, joué seulement s'il y en a une
    // (`SceneDrawInfo::prepassFlag`). Sans lui, le dessin n'est pas dans la pré-passe : il n'a pas l'éclairage à demi-résolution (calcul
    // entier, même image).
    core::Result<> drawCustom(SceneDrawCallback draw, SceneDrawCallback prepass = {});
    // G1462 : regroupe les dessins identiques à leur bloc du modèle près (défaut : oui) : copies d'un modèle, personnages d'un même
    // fichier, maillage dessiné plusieurs fois ; à partir de 8, sans rien relier entre eux. Même image ; dans une suite de dessins
    // opaques, les dessins d'un groupe sont joués ensemble, à la place du premier (deux surfaces exactement confondues peuvent
    // alors changer de vainqueur). Demande des tampons de stockage lus par le vertex
    // shader (`Capabilities::maxStorageBufferBindings` > 16), sinon sans effet. Un vertex shader qui n'est pas du moteur garde ses
    // dessins un par un. `mergedDrawCount` : dessins regroupés de la dernière image.
    void setDrawMerging(bool enabled) noexcept { mergeDraws_ = enabled; }
    bool drawMerging() const noexcept { return mergeDraws_ && mergeSupported_; }
    std::uint32_t mergedDrawCount() const noexcept { return mergedCount_; }
    // G1483 : les maillages dont la boîte (`Mesh::vertexBounds`) est hors du champ de la caméra ne sont pas dessinés, ni dans la pré-passe
    // ni dans la scène (défaut : oui). Même image. Jamais écartés : boîte inconnue, instances, dessins externes, vertex shader qui n'est
    // pas du moteur (il peut déplacer les sommets). Les plugins qui rejouent la géométrie (sondes, ombres) la gardent entière.
    // `culledDrawCount` : dessins écartés de la dernière image.
    void setFrustumCulling(bool enabled) noexcept { frustumCulling_ = enabled; }
    bool frustumCulling() const noexcept { return frustumCulling_; }
    std::uint32_t culledDrawCount() const noexcept { return culledCount_; }
    // Copie le bloc du modèle de `mesh` (celui de son dernier `prepareTransform` / `uploadTransform`) dans une tranche propre à un dessin
    // de l'image et rend son décalage dynamique dans `FrameResources::modelGroup` (groupe 2). Chaque dessin garde ainsi SA transformation
    // jusqu'à sa lecture par le GPU, même si le maillage est redessiné ailleurs dans l'image. Entre beginFrame et endFrame.
    core::Result<std::uint32_t> recordModelSlice(const Mesh &mesh);
    // Construit et exécute le graphe de l'image : passe de scène (dessins enregistrés), post-traitements, mise à l'échelle vers
    // `output`, génération d'images, historique, puis les passes des plugins. Chaque passe est mesurée par le Profiler sous
    // « RenderGraph/<passe> » (scene, post.<nom>, upscale, frame-generation, history).
    core::Result<> endFrame(const UpscaleTarget &output);
    // A75.7 : même fin d'image vers une texture (backbuffer de `Device::beginFrame`, cible de rendu) dont le format et la taille
    // sont lus sur le périphérique ; la scène y est copiée, étirée si la sortie n'a pas la résolution de `setOutputResolution`.
    // kInvalidArgument si la texture est inconnue.
    core::Result<> endFrame(rhi::TextureHandle output);
    // Abandonne l'image ouverte (revue PR #37) : ferme l'enregistrement sans exécuter le graphe, comme un endFrame qui échoue avant
    // le graphe (dessins, segments de debug et dépôts des plugins retirés, retraits différés appliqués, historique invalidé). Sans
    // image ouverte (ou pendant endFrame), ne fait rien. Pour l'appelant dont une étape échoue entre beginFrame et endFrame.
    void abortFrame();

    // Outil de copie plein écran partagé (présentation, mises à l'échelle de l'application).
    FullscreenBlit &blit() noexcept { return *blit_; }
    int frameWidth() const noexcept { return frameWidth_; }
    int frameHeight() const noexcept { return frameHeight_; }
    const RenderTarget &sceneTarget() const noexcept { return sceneTarget_; }
    // Enregistre la couleur 0 de la cible de scène (résolution de rendu, avant mise à l'échelle) ; valable après endFrame. Refusé
    // si la dernière image a été dessinée dans la sortie (renderedIntoOutput : la cible de scène n'a pas été écrite).
    core::Result<> saveColorPng(const std::filesystem::path &path) const;

  private:
    // Dessin enregistré par drawMesh / drawDebug, joué par la passe « scene ».
    struct SceneDraw
    {
        rhi::PipelineHandle pipeline;
        rhi::PipelineHandle prepassPipeline; // pré-passe de profondeur (nul : absent de la pré-passe)
        std::uint32_t pushOffset = 0;        // constantes poussées, dans pushBytes_
        std::uint32_t pushSize = 0;
        LightManager *lights = nullptr;
        rhi::BindGroupHandle textureGroup;
        std::shared_ptr<const PbrMaterial> material; // garde le groupe 1 du matériau jusqu'à endFrame (Mesh::setMaterial après le dessin)
        std::uint32_t modelOffset = 0;               // tranche du modèle de CE dessin (recordModelSlice), décalage dynamique du groupe 2
        rhi::BufferHandle vertexBuffer;
        rhi::BufferHandle instanceBuffer;
        rhi::BufferHandle lightmapUvBuffer; // M10 L7c-1 : liaison 2, seulement si le programme lit l'UV2
        rhi::BufferHandle indexBuffer;
        std::uint32_t count = 0; // index (maillage) ou sommets (lignes de debug)
        std::uint32_t instanceCount = 1;
        std::int32_t baseVertex = 0;    // premier sommet du maillage dans son tampon (`Mesh::vertexOffset`)
        std::uint64_t vertexOffset = 0; // octets : liaison des sommets (dessin avec UV2) ; ou place dans les lignes de debug de l'image
        bool debugLines = false;
        bool mergeable = false;      // opaque, sans rien que `MergedDraws` ne sache rejouer (G1462)
        bool culled = false;         // G1483 : hors du champ de la caméra
        Aabb bounds = Aabb::empty(); // G1483 : boîte dans le repère des shaders ; non valide : jamais écarté
        bool transmission = false;   // M10 bis L9 : joué par la passe « transmission » (après la copie de la scène), pas par « scene »
        float distance2 = 0.0f;      // M10 bis L9 : carré de la distance du maillage à la caméra (tri arrière -> avant des transmissifs)
        // G1340 : boîte d'un dessin transmissif (repère de la caméra de l'image) et plus grande échelle de sa matrice, pour ne copier
        // que ce qu'il lit de la scène ; boîte vide : inconnue (sommets animés, instances, programme imposé), copie entière.
        Aabb transmissionBox = Aabb::empty();
        float transmissionScale = 1.0f;
        SceneDrawCallback custom;        // dessin externe (drawCustom) : tout le reste est ignoré
        SceneDrawCallback customPrepass; // le même dans la pré-passe (vide : absent de la pré-passe)
    };

    // G1462 : dessins regroupés. Un dessin par `drawMesh`, sauf ceux qui ne diffèrent que par leur bloc du modèle et leur premier
    // sommet : leurs blocs sont lus dans la table de l'image, et rien n'est relié entre eux. Mêmes sommets : un seul dessin à instances ;
    // sinon une commande par dessin.
    struct MergedDraws
    {
        std::uint32_t draw = 0; // un des dessins : pipelines, groupes, tampons et constantes communs
        std::uint32_t count = 0;
        rhi::PipelineHandle pipeline{};
        rhi::PipelineHandle prepassPipeline{};
        std::uint64_t rows = 0;      // octets dans l'anneau : ligne de chaque dessin
        std::uint32_t firstBase = 0; // dans baseVertices_ : premier sommet de chaque dessin
        bool sameVertices = true;    // les mêmes sommets pour tous : un seul dessin à instances
    };
    struct Play
    {
        std::uint32_t draw = 0;   // dans draws_
        std::int32_t merged = -1; // dans mergedDraws_ (alors `draw` est ignoré)
    };
    // De quoi construire les pipelines regroupés d'un dessin, par paire de ses pipelines (scène, pré-passe).
    struct MergeSource
    {
        std::shared_ptr<ShaderProgram> program{};
        GraphicsState state{};
        GraphicsState prepassState{};
        bool refused = false; // le vertex shader ne lit pas la table (shader d'un jeu), ou la variante ne se compile pas
    };
    struct PipelinePair
    {
        rhi::PipelineHandle pipeline;
        rhi::PipelineHandle prepassPipeline;
        bool operator==(const PipelinePair &) const = default;
    };
    struct PipelinePairHash
    {
        std::size_t operator()(const PipelinePair &p) const noexcept
        {
            return std::hash<std::uint64_t>{}(((std::uint64_t{p.pipeline.index} << 32) | p.pipeline.generation) * 0x9E3779B97F4A7C15ull ^
                                              ((std::uint64_t{p.prepassPipeline.index} << 32) | p.prepassPipeline.generation));
        }
    };
    // Pipelines du dernier dessin de chaque sorte dans l'image : les copies d'un modèle, l'une après l'autre, ne refont pas leur état
    // (tableaux, clé de recherche) à chaque dessin. Vidé à chaque image et à chaque changement de mode de debug.
    struct RecordMemo
    {
        std::uint64_t program = 0; // ShaderProgram::id : une adresse peut resservir dans l'image
        std::uint64_t revision = 0;
        rhi::CullMode cull{};
        rhi::FrontFace frontFace{};
        AovMaterial material{};
        std::shared_ptr<const VertexLayouts> layouts{};
        rhi::PipelineHandle pipeline{};
        rhi::PipelineHandle prepassPipeline{};
        std::uint32_t pushSize = 0;
        bool mergeable = false;
        bool keepsVertices = false; // G1483 : vertex shader du moteur, les sommets restent dans la boîte du maillage
    };
    bool keepsVertices(const ShaderProgram &program) const;
    void cullDraws();
    const RecordMemo *findMemo(const Mesh &mesh, const ShaderProgram &program) const;
    // Pipelines d'un dessin (scène, pré-passe) et de quoi le regrouper.
    core::Result<> recordPipelines(const Mesh &mesh, const std::shared_ptr<ShaderProgram> &meshProgram, const ShaderProgram &program,
                                   bool lines, bool lightmapStream, SceneDraw &draw);
    core::Result<> mergeDraws();
    core::Result<> mergeRun(std::size_t first, std::size_t last); // dessins [first, last) sans dessin externe ni transparent entre eux
    core::Result<MergedDraws> mergePipelines(const SceneDraw &lead);
    void playMerged(rhi::CommandEncoder &encoder, const MergedDraws &merged, bool prepass);
    // Après la construction des pipelines d'un dessin opaque : il pourra être regroupé.
    void noteMergeSource(SceneDraw &draw, const std::shared_ptr<ShaderProgram> &program, const GraphicsState &state);
    // Constantes poussées d'un dessin, avec le drapeau de la pré-passe.
    void pushDrawConstants(rhi::CommandEncoder &encoder, const SceneDraw &draw, bool prepass) const;

    SceneRenderer(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines)
        : device_(device), library_(library), pipelines_(pipelines), graph_(device)
    {
    }
    bool scaled() const noexcept { return upscalingEnabled_ && renderScale_ < 1.0f && outputWidth_ > 0 && outputHeight_ > 0; }
    // Mode exécuté : mise à l'échelle active, ou mode temporel à l'échelle 1 (`IUpscaleMode::runsAtNativeScale`, A147).
    bool modeRuns() const noexcept
    {
        return activeUpscaleMode_ != nullptr && (upscalingEnabled_ || (renderScale_ >= 1.0f && activeUpscaleMode_->runsAtNativeScale()));
    }
    bool needsJitter() const noexcept;
    bool needsHistory() const noexcept;
    LightManager &activeLights() noexcept { return lights_ != nullptr ? *lights_ : defaultLights_; }
    bool wantsHalfAreaTile() const noexcept; // G1380
    void followAreaLights();                 // G1420 : `keepAreaLights` si une lumière de surface a été ajoutée depuis beginFrame
    void clearResolvedPrograms() noexcept;   // les programmes sont résolus de nouveau au prochain dessin
    const LightManager &activeLights() const noexcept { return lights_ != nullptr ? *lights_ : defaultLights_; }
    bool usesLightClusters() const noexcept;         // forward+
    std::uint32_t featureHalfTiles() const noexcept; // tuiles demandées par les plugins
    bool halfAreaPays() const noexcept;              // G1422 : assez de lumières locales pour leur tuile
    bool halfAreaEdgesPay() const noexcept;          // G1471 : et pour calculer ses bords à part
    bool wantsHalfAreaEdges() const noexcept;
    core::Result<> rebuildFrameGroup(LightManager &lights, bool featuresDeclared);
    bool outputSampled(rhi::TextureHandle texture) const;
    bool outputRefinable(const UpscaleTarget &output) const; // G1491 : un effet peut la relire et la corriger sur place
    // Le plugin d'après ajoute-t-il à la scène ce que celui-ci lui laisse (G1343) ? La scène n'est-elle que lue après ce plugin, jusqu'à
    // un effet qui la remplace (G1430) ?
    bool acceptsAdditionAfter(std::size_t feature) const noexcept;
    bool sceneReplacedAfter(std::size_t feature) const noexcept;
    RenderFeature *scenePresenter(const UpscaleTarget &output) const; // G1344
    // `lightmapped` (M10 L7c-6) : `meshProgram` lit l'UV2 (variante OROSMO_LIGHTMAP) : le second flux de sommets est ajouté.
    core::Result<> record(Mesh &mesh, const std::shared_ptr<ShaderProgram> &meshProgram, bool lines, std::uint32_t modelOffset,
                          bool lightmapped);
    core::Result<> drawMeshWith(Mesh &mesh, bool wireframe, bool resolve);
    // A75.3 : programme du dessin (imposé, du matériau, ou par défaut), compilé avec `shaderDefines()` de la révision courante.
    // `lightmapped` (M10 L7c-6) : en entrée, le dessin veut la variante avec lightmap ; en sortie, le programme rendu la lit.
    core::Result<std::shared_ptr<ShaderProgram>> resolveProgram(const Mesh &mesh, bool &lightmapped);
    // Écrit les données de l'image dans sa zone de l'anneau (FrameData, caméra, tranches, lignes de debug) : un seul updateBuffer.
    core::Result<> uploadFrameRing();
    // Format de la couleur de la cible de l'image en cours (celui de beginFrame, même si setSceneColorFormat a changé depuis).
    rhi::Format frameColorFormat() const noexcept { return sceneTarget_.valid() ? sceneTarget_.info().colorFormats[0] : sceneColorFormat_; }
    core::Result<> playDraws(rhi::CommandEncoder &encoder, bool prepass = false, bool transmission = false);
    AovSet requestedAovs() const;              // sans les normales que l'éclairage à demi-résolution ajoute (activeAovs)
    std::int32_t prepassFlag() const noexcept; // SceneDrawInfo::prepassFlag de l'image ouverte
    // M10 bis L9 : copie de la scène (avec mips) à la taille de rendu et au format de la couleur ; recréée si l'un change.
    core::Result<> ensureTransmissionColor(rhi::Extent2D size, rhi::Format format);
    core::Result<> copyTransmissionColor(RenderPassContext &ctx, RgTexture sceneColor);
    // G1340 : partie de la copie que lisent les dessins transmissifs de l'image, et niveaux de mip utiles.
    struct TransmissionRead
    {
        rhi::Rect area;           // texels du niveau 0
        std::uint32_t levels = 0; // 1 ou 2 : ces niveaux seuls, dans `area` ; 0 : toute l'image et toute la chaîne
    };
    TransmissionRead transmissionRead() const;
    core::Result<> updateFrameData();
    core::Result<> ensureHistory(RenderTarget &target, bool &fresh);
    core::Result<> buildGraph(const UpscaleTarget &output, bool hadHistory);
    core::Result<> declareGraph(const UpscaleTarget &output, bool intoOutput);
    core::Result<> refreshGraphImports(const UpscaleTarget &output);
    // Mélange et profondeur du matériau (REN-41) puis effets du mode de debug, sur les cibles déjà préparées.
    void configureMaterialState(GraphicsState &state, BlendMode blend, bool lines) const;
    bool replacesMeshProgram() const noexcept { return debugViewReplacesProgram(debugView_); }
    // M10 L7c-1 : le programme lit-il l'UV2 (emplacement 11, `OROSMO_LIGHTMAP`) ? Aujourd'hui : les programmes de la vue kLightmapUv.
    bool readsLightmapUv(const ShaderProgram &program) const noexcept
    {
        return (debugViewLightmapProgram_ && &program == debugViewLightmapProgram_.get()) ||
               (debugViewLightmapTexturedProgram_ && &program == debugViewLightmapTexturedProgram_.get());
    }

    rhi::Device &device_;
    ShaderLibrary &library_;
    PipelineCache &pipelines_;
    std::unique_ptr<FullscreenBlit> blit_;
    std::shared_ptr<ShaderProgram> meshProgram_;
    // A75.3 : programmes résolus au dessin pour la révision `resolvedRevision_` (vidés quand elle change).
    std::unique_ptr<PbrShaderCache> pbrShaders_;
    std::map<std::uint32_t, std::shared_ptr<ShaderProgram>> pbrPrograms_;           // par variante (PbrMaterial::features)
    std::shared_ptr<ShaderProgram> defaultProgram_;                                 // mesh.vert / mesh.frag (disposition kColored)
    std::map<std::vector<Define>, std::shared_ptr<ShaderProgram>> defaultPrograms_; // gardés : les images en vol les référencent
    std::uint64_t resolvedRevision_ = 0;
    std::uint64_t programGeneration_ = 0; // fois où les programmes résolus ont été vidés
    std::vector<Define> resolvedDefines_; // définitions de la révision résolue (beginFrame)
    bool areaLightPrograms_ = false;      // G1420 : les programmes contiennent le calcul des lumières de surface
    // M10 L7c-6 : variantes des dessins avec lightmap (mêmes règles ; vides tant qu'aucun plugin n'en demande).
    std::vector<Define> resolvedLightmapDefines_; // `lightmapShaderDefines()` de la révision résolue ; vide : pas de variante
    std::map<std::uint32_t, std::shared_ptr<ShaderProgram>> pbrLightmapPrograms_;
    std::shared_ptr<ShaderProgram> defaultLightmapProgram_;
    mutable std::vector<Define> lastLightmapDefines_;
    mutable std::vector<Define> lastDefines_;
    mutable std::uint64_t revision_ = 0;
    bool wireframe_ = false;
    bool cameraWireframe_ = false; // Camera::wireframe du dernier setCamera
    std::shared_ptr<ShaderProgram> debugProgram_;
    std::vector<float> debugVertices_; // segments de debug de l'image (envoyés une fois, à endFrame)
    std::filesystem::path shaderDirectory_;
    // Anneau des données par image (perf M5) : zone = [FrameData à 0][CameraData à cameraOffset_][tranches de modèle à modelBase_]
    // [lignes de debug à debugBase_]. Un groupe 0 et un groupe 2 par zone (le tampon change d'une zone à l'autre).
    FrameRing ring_;
    std::uint64_t cameraOffset_ = 0;
    std::uint64_t modelBase_ = 0;
    std::uint64_t debugBase_ = 0;
    CameraData cameraData_{};
    struct SlotGroups
    {
        rhi::BindGroupHandle frame; // groupe 0
        rhi::BufferHandle buffer;   // tampon de la zone visé par `frame`
        rhi::BufferHandle lights;
        std::vector<rhi::BindGroupEntry> features;
        rhi::BindGroupHandle model; // groupe 2 (tranches, décalage dynamique)
        rhi::BufferHandle modelBuffer;
        rhi::BindGroupHandle table; // groupe 2 des dessins regroupés : tout l'anneau, une ligne par tranche (G1462)
        rhi::BufferHandle tableBuffer;
    };
    std::vector<SlotGroups> slotGroups_;
    LightManager defaultLights_;
    LightManager *lights_ = nullptr;
    rhi::BindGroupHandle frameGroup_; // groupe 0 de la zone courante
    // Liaisons du groupe 0 ajoutées par les plugins (RenderGraphBuilder::addFrameBinding) pour cette image.
    std::vector<rhi::BindGroupEntry> featureFrameBindings_;
    FrameResources frameResources_;

    RenderGraph graph_;
    // A61 C : ce dont dépend la structure du graphe ; égale à l'image précédente (et toutes les signatures présentes) : graphe gardé.
    struct GraphKey
    {
        std::uint64_t plugins = 0; // pluginsRevision_
        const IUpscaleMode *upscaleMode = nullptr;
        const IFrameGenerationMode *frameGeneration = nullptr;
        rhi::Format outputFormat = rhi::Format::kRGBA8Unorm;
        rhi::Extent2D outputSize{};
        rhi::Extent2D renderSize{};
        rhi::Format sceneFormat = rhi::Format::kRGBA8Unorm;
        AovSet aovs;
        bool depth = false;
        bool intoOutput = false;
        const RenderFeature *presenter = nullptr; // G1344
        std::vector<RenderFeature *> stages;      // G1442 : effets appliqués par celui d'avant
        std::vector<bool> handOffs;               // G1490 : par plugin, la couleur de scène peut être donnée (`sceneReplacedAfter`)
        bool prepass = false;
        bool clearDepth = true;
        std::array<float, 4> clearColor{};
        DebugView debugView = DebugView::kNone;
        bool runsMode = false;
        bool scaledFrame = false;
        bool history = false;
        bool previousHistory = false;
        bool transmission = false;                            // M10 bis L9 : passes « transmission.copy » et « transmission »
        std::uint32_t halfTiles = 0;                          // G1312
        rhi::TextureHandle halfTexture{};                     // refaite quand sa taille change
        std::vector<std::optional<std::uint64_t>> signatures; // une par plugin, dans l'ordre d'enregistrement
        bool operator==(const GraphKey &) const = default;
    };
    // Ressources importées par le renderer, recopiées à chaque image d'un graphe gardé (leur ressource GPU peut changer).
    struct GraphImports
    {
        RgTexture output;
        RgTexture sceneColor;
        RgTexture nextScene; // G1341 : couleur de rechange de la cible de scène (invalide si aucun effet ne l'a demandée)
        bool sceneReplaced = false;
        RgTexture sceneDepth;
        RgTexture previousHistory;
        RgTexture nextHistory;
        std::array<RgTexture, kAovCount> aovs{};
    };
    bool graphCaching_ = true;
    bool graphValid_ = false; // le graphe déclaré correspond à graphKey_ et peut resservir
    bool graphReused_ = false;
    std::uint64_t graphBuilds_ = 0;
    std::uint64_t pluginsRevision_ = 0; // plugins, post-traitements : change à chaque ajout ou retrait
    GraphKey graphKey_;
    GraphKey frameKey_; // clé de l'image en cours (réutilise sa mémoire)
    GraphImports graphImports_;
    std::vector<rhi::BindGroupEntry> graphFrameBindings_; // liaisons des plugins déclarées avec le graphe gardé
    // Valeurs de l'image lues par les passes du renderer À L'EXÉCUTION (un graphe gardé ne recopie rien à la déclaration).
    UpscaleTarget passOutput_{};
    rhi::TextureHandle passPreviousHistory_;
    bool passResetHistory_ = false;
    bool passResetRequested_ = false;    // resetTemporalHistory seul (A147 : modes qui gardent leur propre historique)
    bool advancedRan_ = false;           // A147 : le mode avancé a tourné avec succès...
    std::uint64_t advancedRunFrame_ = 0; // ...à cette image (frameIndex_) ; sinon son historique est réinitialisé
    std::uint32_t passNextHistory_ = 0;
    std::vector<std::unique_ptr<RenderFeature>> features_;
    std::vector<std::string> pendingRemovals_;     // removeFeature pendant une image : appliqués à sa fin
    std::vector<std::string> pendingPostRemovals_; // removePostProcessPass pendant endFrame : appliqués à sa fin
    std::vector<SceneDraw> draws_;
    // G1462 : ordre joué quand des dessins sont regroupés ; vide : `draws_` dans l'ordre d'enregistrement.
    std::vector<std::byte> pushBytes_; // constantes poussées des dessins de l'image, les unes après les autres
    std::vector<RecordMemo> recordMemos_;
    std::vector<Play> plays_;
    std::vector<MergedDraws> mergedDraws_;
    std::vector<std::int32_t> baseVertices_;
    std::unordered_map<PipelinePair, MergeSource, PipelinePairHash> mergeSources_;
    bool mergeSupported_ = false;
    bool mergeDraws_ = true;
    std::uint32_t mergedCount_ = 0;
    bool frustumCulling_ = true;
    std::uint32_t culledCount_ = 0;
    std::vector<SceneGeometryDraw> geometry_; // M10 L6 : dessins opaques rejouables (si un plugin les demande)
    bool geometryWanted_ = false;             // un plugin demande la géométrie (lu au beginFrame)
    std::uint64_t geometrySignature_ = 0;     // M10 L6b : résumé des dessins de geometry_ (SceneSignature::geometry)
    FrameOptions frameOptions_;

    RenderTarget sceneTarget_;
    // Historique en double tampon : on lit l'image précédente dans l'un pendant que l'image courante est copiée dans l'autre (le
    // graphe n'a ainsi aucune écriture à ordonner après les lecteurs).
    std::array<RenderTarget, 2> history_;
    std::uint32_t lastHistory_ = 0; // tampon écrit par la dernière image qui a réussi sa copie (si historyValid_)
    rhi::CommandEncoder *encoder_ = nullptr;
    bool frameOpen_ = false; // entre beginFrame et endFrame : enregistrement des dessins
    bool executing_ = false; // pendant endFrame (graphe, playDraws) : beginFrame refusé jusqu'au nettoyage de l'image
    // Contenu de la zone de l'image (en-tête FrameData + caméra, puis tranches du modèle (groupe 2, REN-01) : une par dessin
    // enregistré, copiée à l'enregistrement), envoyé une fois à endFrame.
    std::vector<std::byte> ringBytes_;
    rhi::BindGroupHandle modelSliceGroup_; // groupe 2 de la zone courante
    rhi::BindGroupHandle modelTableGroup_; // le même contenu en table, pour les dessins regroupés
    std::uint64_t modelSliceStride_ = 0;

    FrameData frameData_;
    FrameEnvironment environment_;
    glm::mat4 cameraView_{1.0f};
    glm::mat4 cameraProjection_{1.0f};
    glm::dvec3 cameraWorld_{0.0};
    glm::mat4 previousViewProj_{1.0f};
    glm::vec2 previousJitter_{0.0f};
    bool hasPreviousFrame_ = false;
    double timeSeconds_ = 0.0;
    std::uint64_t frameIndex_ = 0;
    std::uint64_t frameSerial_ = 0;

    int outputWidth_ = 0;
    int outputHeight_ = 0;
    float renderScale_ = 1.0f;
    bool upscalingEnabled_ = false;
    bool renderIntoOutput_ = false;      // A63
    bool renderedIntoOutput_ = false;    // dernière image : scène dessinée dans la sortie
    RenderFeature *stageHost_ = nullptr; // G1442 : effet qui applique `stages_` dans sa passe (nul : aucun)
    std::vector<RenderFeature *> stages_;
    void mergePixelStages();
    RenderFeature *presenter_ = nullptr; // G1344 : dernier effet de l'image en cours, qui écrit la sortie lui-même (nul : aucun)
    int frameWidth_ = 0;
    int frameHeight_ = 0;

    std::vector<std::unique_ptr<IUpscaleMode>> upscaleModes_;
    IUpscaleMode *activeUpscaleMode_ = nullptr;
    std::vector<std::unique_ptr<IPostProcessPass>> postProcessPasses_;
    std::unique_ptr<IFrameGenerationMode> frameGenMode_;
    rhi::TextureHandle generatedFrame_;
    bool historyValid_ = false;   // history_[lastHistory_] contient l'image précédente (écrite avec succès à l'image précédente)
    bool historyWritten_ = false; // la passe « history » de l'image en cours a réussi (publié si le graphe entier réussit)

    // AOV (REN-21)
    AovSet aovDeclared_;
    AovSet aovActive_; // ensemble de la cible de scène courante (fixé par beginFrame)
    AovLayout aovLayout_;
    DebugView debugView_ = DebugView::kNone;
    std::shared_ptr<ShaderProgram> debugViewProgram_;
    std::shared_ptr<ShaderProgram> debugViewTexturedProgram_; // même mode pour les maillages texturés (mesh_textured.vert, uv)
    // M10 L7c-1 : vue kLightmapUv des maillages AVEC UV2 (OROSMO_LIGHTMAP) ; les deux programmes ci-dessus servent aux autres.
    std::shared_ptr<ShaderProgram> debugViewLightmapProgram_;
    std::shared_ptr<ShaderProgram> debugViewLightmapTexturedProgram_;
    glm::vec3 previousCameraOrigin_{0.0f};

    bool motionVectorsEnabled_ = false;
    bool depthPrepass_ = false;
    bool prepassThisFrame_ = false; // depthPrepass_ lu au beginFrame (ou éclairage à demi-résolution)
    std::uint32_t halfTiles_ = 0;   // G1312 : tuiles de l'image ouverte
    // Plugins qui en remplissent, figés à beginFrame avec les définitions des programmes : un réglage changé pendant l'image vaut pour
    // la suivante.
    std::vector<RenderFeature *> halfFeatures_;
    HalfLighting half_;
    HalfLightingEdges halfEdges_ = HalfLightingEdges::kExact;
    bool halfAreaLights_ = false;     // G1380
    bool halfEmptied_ = false;        // image à plusieurs LightManager : tuile vide
    bool severalLights_ = false;      // il y en a eu une : plus de tuile
    HalfAreaMinimum halfAreaMinimum_; // G1422
    std::uint32_t halfEdgesKept_ = 0; // la même chose pour ses bords (G1471)
    std::uint32_t halfAreaKept_ = 0;  // images pendant lesquelles la tuile est encore gardée sans lumière à y mettre
    bool cameraRelative_ = false;
    glm::vec3 cameraOrigin_{0.0f};
    bool depthAsTextureEnabled_ = false;
    rhi::Format sceneColorFormat_ = rhi::Format::kRGBA8Unorm;
    float deltaTime_ = 0.0f;
    glm::vec2 currentJitter_{0.0f};
    bool resetHistoryNextFrame_ = false;
    JitterMode jitterMode_ = JitterMode::kAuto;
    TransparencyMode transparencyMode_ = TransparencyMode::kSorted; // REN-40
    // M10 bis L9 : transmission (copie de la scène gardée, son échantillonneur trilinéaire, dessins de la dernière image).
    rhi::TextureHandle transmissionColor_;
    rhi::Extent2D transmissionSize_{};
    rhi::Format transmissionFormat_ = rhi::Format::kRGBA8Unorm;
    rhi::SamplerHandle transmissionSampler_;
    std::uint32_t transmissionDraws_ = 0;
    bool transmissionThisFrame_ = false;
    TransmissionRead transmissionRead_; // G1340 : calculée par la passe « transmission.copy »
    std::uint32_t jitterSequenceLength_ = 16;
    std::uint32_t jitterIndex_ = 0;
    std::uint32_t jitterLengthInUse_ = 16;
    bool warnedDoubleTemporal_ = false; // avertissement donné une fois : TAA et mode temporel actifs ensemble
};

// REN-35 : état de pipeline d'un mode d'affichage de debug, appliqué aux dessins de la passe de scène (maillages et, M10 bis L10,
// objets instanciés) : kOverdraw additionne chaque fragment sans test de profondeur (sauf le passage filaire) ; sinon rien. Vrai si
// l'état a été changé.
bool applyDebugViewState(GraphicsState &state, DebugView view, bool lines);

} // namespace orosmo::renderer
