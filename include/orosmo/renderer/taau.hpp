// REN-20c (M10 bis L13) : TAAU maison (temporal anti-aliasing upsampling), mode de mise à l'échelle temporel (`IAdvancedUpscaleMode`,
// passe « upscale » du graphe, à la place de FSR1 ou de la copie bilinéaire). La scène est rendue à échelle réduite avec un jitter
// sous-pixel (suite de Halton(2,3) du renderer, plus longue quand l'échelle baisse) ; chaque image ajoute ses échantillons à un
// historique gardé À LA TAILLE DE SORTIE, ce qui reconstruit peu à peu les détails d'une image plein écran. Approche d'Unreal
// (« TAAU », B. Karis, « High Quality Temporal Supersampling », SIGGRAPH 2014 ; Epic, « Temporal Anti-Aliasing Upsampling ») :
//   1. reconstruction : pour chaque pixel de sortie, les 3 × 3 pixels de rendu voisins dont l'échantillon (centre + jitter) est
//      pondéré par sa distance au centre du pixel de sortie, mesurée en pixels de SORTIE (gaussienne exp(−2,29 d²), approximation de
//      Blackman-Harris) : un échantillon tombé près du centre compte beaucoup, un échantillon lointain presque rien ;
//   2. reprojection : uv précédent = uv − mouvement (AOV de mouvement, pris au pixel le plus proche de la caméra des 3 × 3 :
//      contours des objets en mouvement), historique échantillonné en Catmull-Rom (5 lectures bilinéaires) ;
//   3. rejet : hors de l'image, demande de `SceneRenderer::resetTemporalHistory`, mouvement trop différent de celui de l'historique
//      (désocclusion, au-delà de `motionTolerancePixels`) ; puis écrêtage de l'historique dans la boîte de variance YCoCg du
//      voisinage (moyenne ± `clipGamma` × écart type, ∩ min/max ; Salvi, « An Excursion in Temporal Supersampling », GDC 2016) ;
//   4. accumulation : moyenne pondérée de l'historique (poids accumulé, borné à `maxAccumulatedWeight`) et des échantillons du
//      pas 1 ; tant que l'historique est faible (première image, rejet), une reconstruction lissée (gaussienne en pixels de rendu)
//      comble les pixels de sortie éloignés de tout échantillon ;
//   5. netteté optionnelle : RCAS de FSR1 (`fsr1_rcas.frag`, port du code d'AMD) de l'historique vers la destination ; sinon la
//      passe de résolution écrit elle-même la destination (G1431), ou l'historique y est copié si elle refuse une autre cible à côté.
//
// Historique : couleur RGBA16F (alpha de la scène) et information RGBA16F (poids accumulé, mouvement) en double tampon, à la taille
// de sortie : un changement d'échelle (résolution dynamique) ne le remet PAS à zéro (G1052) ; seul un changement de la taille de
// sortie le refait. À l'échelle 1, le mode s'exécute encore (`runsAtNativeScale`, A147) : c'est alors un TAA à la taille de sortie.
//
// Choisi par l'application, jamais par défaut. Il REMPLACE le TAA (`TaaFeature`) : ne pas activer les deux (double accumulation ;
// le renderer l'écrit une fois au journal). FXAA et SMAA sont inutiles avec lui.
//     auto taau = enableTaau(renderer, context);     // crée, enregistre, active « taau » ; mouvement et profondeur demandés
//     renderer.setRenderScale(0.5f);                  // ou DynamicResolution (échelle variable)
//     renderer.resetTemporalHistory();                // à une coupure de caméra
//
// Place dans l'image : la passe « upscale » s'exécute après la scène et tous les post-traitements (bloom, tonemapping, étalonnage,
// vignettage), donc sur l'image tonemappée (valeurs affichées), comme FSR1 ; les post-traitements tournent à la résolution de rendu
// (G1116).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/upscaling.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/vec2.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace orosmo::renderer
{

class SceneRenderer;

struct TaauSettings
{
    // Poids accumulé maximal de l'historique, en « échantillons tombés au centre d'un pixel de sortie » : le poids de l'image
    // courante est au moins (poids de ses échantillons) / (maxAccumulatedWeight + poids). Dans [2, 256].
    float maxAccumulatedWeight = 16.0f;
    // Écrêtage par la variance : moyenne ± clipGamma × écart type (∩ min/max du voisinage). Dans [0, 8] ; 0 : boîte réduite à la
    // moyenne (aucune accumulation utile, pour les tests).
    float clipGamma = 1.0f;
    bool clampHistory = true; // faux : aucun écrêtage (debug et tests du rejet par le mouvement)
    // Écart (pixels de sortie) entre le mouvement du pixel et celui stocké dans l'historique au-delà duquel l'historique est rejeté
    // progressivement (rejet complet au double). Fini et > 0.
    float motionTolerancePixels = 2.0f;
    // Netteté : RCAS de FSR1 sur l'historique (stops, 0 = maximale, comme `Fsr1Settings::sharpness`), dans [0, 20].
    bool sharpen = false;
    float sharpness = 0.5f;
    // Phases de jitter à l'échelle 1 (Unreal r.TemporalAASamples) ; à l'échelle s : ceil(base / s²), bornée à maxJitterPhases.
    std::uint32_t baseJitterPhases = 8;
    std::uint32_t maxJitterPhases = 64;
    // G1495 : écrêtage de l'historique insensible aux arrondis, et moins cher dans les zones unies (voir `TaaSettings::stableClip`). Plus
    // proche d'une image de référence, mais des pixels de contours changent : éteint par défaut.
    bool stableClip = false;
};

// Longueur de la suite de Halton pour l'échelle `renderScale` : ceil(base / s²) dans [base, maxPhases] (Unreal : 8 phases par pixel
// de sortie à l'échelle 1, autant d'échantillons par pixel de sortie quelle que soit l'échelle). Échelle non finie ou ≤ 0 : base.
std::uint32_t taauJitterSequenceLength(float renderScale, std::uint32_t basePhases = 8, std::uint32_t maxPhases = 64) noexcept;

// Décalage de l'échantillon d'un pixel de rendu par rapport à son centre, en pixels de rendu, pour un jitter de caméra en NDC
// (`Camera::setJitter`, NDC décalé de +jitter) : l'échantillon du pixel i est en (i + 0,5 + décalage). Repère A26 (v vers le bas,
// y NDC vers le haut) : décalage = (−jitter.x · largeur / 2, +jitter.y · hauteur / 2).
glm::vec2 taauSampleOffset(glm::vec2 jitterNdc, glm::vec2 renderResolution) noexcept;

// Poids d'un échantillon à `distanceOutputPixels` du centre du pixel de sortie : exp(−2,29 d²) (approximation de Blackman-Harris
// de Karis, rayon 1 pixel de sortie). Même formule que `taau_resolve.frag`.
float taauSampleWeight(glm::vec2 distanceOutputPixels) noexcept;

// Compteurs du mode (tests, journal).
struct TaauStats
{
    std::uint64_t frames = 0;             // exécutions réussies
    std::uint64_t historyResets = 0;      // images sans historique (première, demande, sortie redimensionnée, mode réactivé)
    std::uint64_t historyAllocations = 0; // créations de l'historique (taille de sortie)
    std::uint64_t renderSizeChanges = 0;  // changements de la taille de rendu vus (échelle), historique gardé
};

class TaauUpscaleMode final : public IAdvancedUpscaleMode
{
  public:
    static constexpr const char *kName = "taau";

    // Compile `post/taau_resolve.frag` et `post/fsr1_rcas.frag` (avec `blit.vert`) depuis `shaderDirectory` (shaders/rhi/).
    // kInvalidArgument si les réglages sont hors bornes ; erreur du compilateur de shaders sinon.
    static core::Result<std::unique_ptr<TaauUpscaleMode>> create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                                 const std::filesystem::path &shaderDirectory,
                                                                 const TaauSettings &settings = {});
    static core::Result<std::unique_ptr<TaauUpscaleMode>> create(const RenderContext &context, const TaauSettings &settings = {})
    {
        return create(context.device(), context.library(), context.pipelines(), context.shaderDirectory(), settings);
    }
    static core::Result<> validate(const TaauSettings &settings);

    ~TaauUpscaleMode() override;
    TaauUpscaleMode(const TaauUpscaleMode &) = delete;
    TaauUpscaleMode &operator=(const TaauUpscaleMode &) = delete;

    std::string name() const noexcept override { return kName; }
    const UpscaleModeDesc &description() const noexcept override { return desc_; }
    // Deux cibles de couleur à la fois (couleur et information de l'historique).
    bool isSupported(const rhi::Capabilities &capabilities) const noexcept override { return capabilities.maxColorAttachments >= 2; }
    bool initialize(rhi::Device &device) override
    {
        (void)device;
        return true;
    }
    // Libère l'historique et les groupes de liaison (le mode cesse d'être actif) : la prochaine exécution repart sans historique.
    void shutdown() override;
    core::Result<> execute(FrameContext &context, const UpscaleInput &input, UpscaleOutput &output) override;
    bool runsAtNativeScale() const noexcept override { return true; }
    std::uint32_t jitterSequenceLength(float renderScale) const noexcept override
    {
        return taauJitterSequenceLength(renderScale, settings_.baseJitterPhases, settings_.maxJitterPhases);
    }

    // Refusés (kInvalidArgument, rien ne change) hors bornes ; pris en compte à la prochaine image.
    core::Result<> setSettings(const TaauSettings &settings);
    const TaauSettings &settings() const noexcept { return settings_; }
    const TaauStats &stats() const noexcept { return stats_; }
    // Vrai si la dernière exécution a ignoré l'historique.
    bool lastFrameReset() const noexcept { return lastReset_; }
    // Taille de l'historique (sortie) ; {0, 0} avant la première image ou après `shutdown`.
    rhi::Extent2D historySize() const noexcept { return historySize_; }
    // Lecture CPU (bloquante) de l'information d'historique de la dernière image : par pixel (poids accumulé, mouvement x, y, 0),
    // lignes de haut en bas. kNotFound sans historique.
    core::Result<std::vector<std::array<float, 4>>> readHistoryInfo() const;

  private:
    TaauUpscaleMode(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines, std::filesystem::path shaderDirectory);
    // Variante de taau_resolve.frag pour les réglages courants, compilée à son premier usage.
    core::Result<const ShaderProgram *> resolveProgram(bool toOutput);
    core::Result<> ensureHistory(rhi::Extent2D size);
    void destroyHistory() noexcept;
    void releaseGroups();
    core::Result<rhi::BindGroupHandle> makeGroup(const rhi::BindGroupDesc &desc);

    rhi::Device &device_;
    ShaderLibrary &library_;
    PipelineCache &pipelines_;
    std::filesystem::path shaderDirectory_;
    TaauSettings settings_;
    UpscaleModeDesc desc_;
    std::array<std::shared_ptr<ShaderProgram>, 4> resolve_; // 1 : écrit aussi la destination (G1431) ; 2 : écrêtage stable (G1495)
    std::shared_ptr<ShaderProgram> rcas_;
    rhi::SamplerHandle linear_;
    rhi::SamplerHandle nearest_;
    std::vector<rhi::BindGroupHandle> groups_; // groupes de l'image précédente (destruction différée par le RHI)

    std::array<rhi::TextureHandle, 2> color_{};
    std::array<rhi::TextureHandle, 2> info_{};
    rhi::Extent2D historySize_{};
    rhi::Extent2D lastRenderSize_{};
    std::uint32_t last_ = 0; // tampon écrit par la dernière exécution (si historyValid_)
    bool historyValid_ = false;
    bool lastReset_ = false;
    TaauStats stats_;
};

// Crée le mode TAAU, l'enregistre dans `renderer` et l'active (`setActiveUpscaleMode("taau")`) ; demande les vecteurs de mouvement
// et la profondeur échantillonnable (`setMotionVectorsEnabled`, `setDepthAsTextureEnabled`). Rend le mode (possédé par le renderer).
// À appeler une fois par renderer. kUnsupported si le renderer refuse de l'activer (l'ancien mode reste actif). Le TAA de
// l'application (`TaaFeature`) est à désactiver : le TAAU le remplace.
core::Result<TaauUpscaleMode *> enableTaau(SceneRenderer &renderer, rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                           const std::filesystem::path &shaderDirectory, const TaauSettings &settings = {});
core::Result<TaauUpscaleMode *> enableTaau(SceneRenderer &renderer, const RenderContext &context, const TaauSettings &settings = {});

} // namespace orosmo::renderer
