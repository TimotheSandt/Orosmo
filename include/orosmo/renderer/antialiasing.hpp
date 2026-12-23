// REN-19 : anticrénelage. Chaque technique est un plugin du graphe de passes (`RenderFeature`, comme les post-traitements de
// `post_effects.hpp`, dont il réutilise `PostContext` et `PostEffect`), activable à l'exécution (`setEnabled`) :
//
//   - FXAA (`FxaaFeature`, « aa.fxaa ») : une passe, sur les valeurs affichées (après le tonemapping) ;
//   - SMAA 1x (`SmaaFeature`, « aa.smaa ») : détection des contours (seuil prédiqué par la profondeur en option), poids de mélange
//     (diagonales, coins arrondis), mélange du voisinage ; variante sans les tables d'aire et de recherche précalculées (voir la
//     classe) ;
//   - TAA (`TaaFeature`, « aa.taa ») : jitter de Halton du renderer, reprojection par les vecteurs de mouvement (AOV), écrêtage
//     du voisinage dans l'espace YCoCg, rejet de l'historique (profondeur, mouvement), accumulation en HDR.
//
// Ordre dans le graphe (docs/03 §11, testé par `tests/renderer/antialiasing_tests.cpp`) : scène (et ses plugins : transparents,
// 2D monde) → TAA (HDR, AVANT l'exposition automatique, le bloom et le tonemapping : il accumule des valeurs de scène) → post
// HDR → tonemapping → étalonnage → FXAA ou SMAA (sur les valeurs affichées) → mise à l'échelle → superpositions. L'ordre entre
// plugins est leur ordre d'enregistrement : `addTemporalAntiAliasing` AVANT `addPostEffects`, `addEdgeAntiAliasing` APRÈS.
// MSAA : absent (le RHI n'a ni nombre d'échantillons ni résolution de cibles, voir src/renderer/README.md).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/post_effects.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace orosmo::renderer
{

class SceneRenderer;

enum class AntiAliasingMode : std::uint8_t
{
    kNone,
    kFxaa,
    kSmaa,
    kTaa,
};

const char *toString(AntiAliasingMode mode) noexcept;
// « none », « fxaa », « smaa », « taa » (casse indifférente).
std::optional<AntiAliasingMode> parseAntiAliasingMode(std::string_view name) noexcept;

// ── FXAA (algorithme de T. Lottes, FXAA 3.11 « qualité », réécrit ici) ─────────────────────────────────────────────────
struct FxaaSettings
{
    float edgeThreshold = 0.125f;     // contraste local minimal (relatif à la luminance maximale du voisinage)
    float edgeThresholdMin = 0.0312f; // contraste minimal absolu (zones sombres)
    float subpixel = 0.75f;           // force du lissage sous-pixel (0 : aucun)
};

class FxaaFeature final : public PostEffect
{
  public:
    static constexpr const char *kName = "aa.fxaa";
    static core::Result<std::unique_ptr<FxaaFeature>> create(std::shared_ptr<PostContext> context);
    std::string name() const override { return kName; }
    bool needsHdr() const noexcept override { return false; }
    FxaaSettings &settings() noexcept { return settings_; }
    bool canPresentScene() const noexcept override { return enabled(); } // G1433 : dernier effet, droit dans la sortie
    core::Result<> presentScene(RenderPassContext &ctx, rhi::Format format) override { return draw(ctx, format); }

  private:
    explicit FxaaFeature(std::shared_ptr<PostContext> context) : PostEffect(std::move(context)) {}
    core::Result<> declare(RenderGraphBuilder &builder) override;
    SceneColorUse activeSceneColorUse(bool) const noexcept override { return SceneColorUse::kReplaces; }
    std::optional<std::uint64_t> declareSignature() const override;
    core::Result<> draw(RenderPassContext &ctx, rhi::Format format);

    struct Push
    {
        glm::vec4 params;
        glm::vec4 extra;
    };

    FxaaSettings settings_;
    RgTexture scene_; // lue par la passe déclarée
    Push push_{};
    std::shared_ptr<ShaderProgram> program_;
};

// ── SMAA 1x (Jimenez et al., 2012), variante analytique ─────────────────────────────────────────────────────────────
// Trois étapes : `aa.smaa.edges` (contours de luminance, seuil + adaptation au contraste local, RG8 : r = contour à gauche du
// pixel, g = contour au-dessus), `aa.smaa.weights` (diagonales, puis pour chaque contour horizontal ou vertical : longueur de la
// ligne de part et d'autre, formes des extrémités, aire couverte par la ligne de reconstruction, arrondi des coins ; RGBA8) et
// `aa.smaa.blend` (mélange du voisinage selon les poids). M10 bis L6 : détection des diagonales (SMAACalculateDiagWeights),
// arrondi des coins (SMAADetect*CornerPattern) et seuil prédiqué par la profondeur (SMAACalculatePredicatedThreshold), réglages
// par défaut du préréglage « High » de la référence (seuil prédiqué désactivé, comme dans la référence).
// G1434 : `aa.smaa.tiles` marque les carrés qui ont un contour ; les poids et le mélange ne dessinent qu'eux, et le mélange
// revient sur place dans la scène (`aa.smaa.copy`). Dernier effet de l'image : pas de carrés, le mélange écrit toute la sortie (G1433).
// Variante : aucune table précalculée n'est embarquée (ni AreaTex ni SearchTex, donc ni provenance ni licence de données à
// suivre) ; la recherche le long des contours lit les texels un par un, et les aires sont calculées dans le shader par la même
// construction géométrique que celle qui produit AreaTex (formes L, Z, U ; pour les diagonales, les 16 formes d'extrémités de
// AreaTex.py, aire exacte de chaque cellule au lieu de son échantillonnage). Absents : modes T2x, S2x et 4x (G1040).
struct SmaaSettings
{
    float threshold = 0.1f;                   // contraste de luminance minimal d'un contour
    float localContrastFactor = 2.0f;         // un contour plus faible que (contraste voisin maximal / facteur) est ignoré
    std::uint32_t maxSearchSteps = 16;        // texels cherchés de chaque côté d'un pixel le long d'un contour (1 à 64)
    std::uint32_t maxDiagonalSearchSteps = 8; // pixels cherchés de chaque côté le long d'une diagonale (0 : pas de diagonales, au plus 20)
    float cornerRounding = 0.25f;             // SMAA_CORNER_ROUNDING / 100 : part du lissage gardée sur un vrai coin (1 : aucun traitement)
    // Seuil prédiqué par la profondeur : la profondeur de la scène doit être échantillonnable (`SceneRenderer::
    // setDepthAsTextureEnabled(true)`) ; sinon, ou sans profondeur, le seuil reste `threshold` (pas d'erreur).
    bool predication = false;
    float predicationThreshold = 0.01f; // écart relatif de profondeur de vue qui fait un contour géométrique
    float predicationScale = 2.0f;      // seuil hors contour géométrique : threshold × scale
    float predicationStrength = 0.4f;   // sur un contour géométrique : threshold × scale × (1 - strength)
    // G1491 : dernier effet de l'image, vrai : l'effet d'avant (tonemapping, FXAA) écrit lui-même la sortie, et le SMAA y corrige sur place
    // les seuls carrés qui ont un contour (moins cher ; sortie RGBA8 échantillonnable, `SceneRenderer::setRenderIntoOutput`). Il lit alors
    // des valeurs arrondies à 8 bits : un contour dont le contraste tombe juste au seuil peut basculer. Éteint par défaut : image
    // inchangée.
    bool onOutput = false;
};

class SmaaFeature final : public PostEffect
{
  public:
    static constexpr const char *kName = "aa.smaa";
    static constexpr const char *kEdgesTexture = "aa.smaa.edges";
    static constexpr const char *kWeightsTexture = "aa.smaa.weights";
    static core::Result<std::unique_ptr<SmaaFeature>> create(std::shared_ptr<PostContext> context);
    std::string name() const override { return kName; }
    bool needsHdr() const noexcept override { return false; }
    // Projection inverse de la caméra (seuil prédiqué).
    core::Result<> prepare(const FrameData &frame) override;
    SmaaSettings &settings() noexcept { return settings_; }
    bool canPresentScene() const noexcept override { return enabled(); } // G1433 : dernier effet, le mélange va droit dans la sortie
    core::Result<> presentScene(RenderPassContext &ctx, rhi::Format format) override;
    bool refinesOutput() const noexcept override { return enabled() && settings_.onOutput; } // G1491
    // Vrai si la dernière image exécutée a détecté ses contours avec le seuil prédiqué (réglage actif et profondeur échantillonnable).
    bool lastFramePredicated() const noexcept { return lastFramePredicated_; }

  private:
    explicit SmaaFeature(std::shared_ptr<PostContext> context) : PostEffect(std::move(context)) {}
    core::Result<> declare(RenderGraphBuilder &builder) override;
    std::optional<std::uint64_t> declareSignature() const override;
    core::Result<> draw(RenderPassContext &ctx, const ShaderProgram &program, rhi::Format format, std::initializer_list<RgTexture> inputs,
                        std::span<const std::byte> push, const char *name, RgTexture tiles = {}, rhi::SamplerHandle sampler = {});

    SmaaSettings settings_;
    RgTexture sceneInput_; // lues par `presentScene`
    RgTexture weightsInput_;
    glm::mat4 invProj_{1.0f};
    bool lastFramePredicated_ = false;
    std::shared_ptr<ShaderProgram> edges_;
    std::shared_ptr<ShaderProgram> edgesPredicated_;
    // Compilés à leur premier usage : les quatre premiers quand la suite relit la scène, les deux derniers quand le mélange va dans la
    // sortie.
    std::shared_ptr<ShaderProgram> tiles_; // carrés qui ont un contour (G1434) ; les trois suivants ne dessinent qu'eux
    std::shared_ptr<ShaderProgram> weights_;
    std::shared_ptr<ShaderProgram> blend_;
    std::shared_ptr<ShaderProgram> copy_;
    std::shared_ptr<ShaderProgram> weightsAll_; // tout l'écran
    std::shared_ptr<ShaderProgram> blendAll_;
};

// ── TAA ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct TaaSettings
{
    std::uint32_t maxAccumulatedFrames = 12; // poids minimal de l'image courante : 1 / maxAccumulatedFrames (2 à 64)
    float clipGamma = 1.0f;                  // écrêtage par la variance : moyenne ± gamma × écart type (∩ min/max du voisinage)
    bool clampHistory = true;                // faux : aucun écrêtage (debug et tests du rejet)
    float depthTolerance = 0.1f;             // écart relatif de profondeur linéaire toléré entre l'historique reprojeté et le pixel
    float motionTolerancePixels = 2.0f;      // écart de mouvement (pixels) au-delà duquel l'historique est rejeté progressivement
    // G1436 : vrai : lit la profondeur de la scène au lieu de l'AOV de profondeur linéaire (une cible R32F de moins dans la passe de
    // scène). Elle contient aussi ce qui n'écrit pas les AOV (foules, programmes à une seule sortie), que l'AOV ne voit pas : l'image
    // change là. À changer entre deux images ; comme pour tout changement d'AOV, les programmes de maillage chargés à la main sont à
    // recharger avec `SceneRenderer::aovShaderDefines()`.
    bool sceneDepth = false;
    // G1495 : vrai : la boîte d'écrêtage est élargie d'un pas de l'historique (demi-flottants). Sans cette marge, dans un voisinage où un
    // canal YCoCg ne varie pas, l'arrondi de l'historique suffit à le sortir de la boîte, et l'écrêtage l'efface en partie : contours
    // moins lissés, sensibles au moindre arrondi. L'historique n'est alors pas lu non plus dans un voisinage presque uni (moins cher).
    // Des pixels de contours changent : éteint par défaut. Même réglage : `TaauSettings::stableClip`.
    bool stableClip = false;
};

// Historique propre au plugin (deux couleurs et deux informations RGBA16F en double tampon, à la résolution de rendu) :
// celui de SceneRenderer (`needsHistory`, RGBA8, après les post-traitements) ne convient pas à une accumulation en HDR.
class TaaFeature final : public PostEffect
{
  public:
    static constexpr const char *kName = "aa.taa";
    static constexpr const char *kHistoryTexture = "aa.taa.history"; // couleur accumulée (RGBA16F), image précédente
    static constexpr const char *kInfoTexture = "aa.taa.info";       // RGBA16F : r profondeur gardée (taa.cpp), gb mouvement, a images
    static core::Result<std::unique_ptr<TaaFeature>> create(std::shared_ptr<PostContext> context);
    ~TaaFeature() override;

    std::string name() const override { return kName; }
    bool needsHdr() const noexcept override { return false; } // accepte une scène LDR ; son historique est RGBA16F de toute façon
    // Mouvement et profondeur linéaire, tant que le plugin est enregistré (même désactivé : les programmes de maillage restent
    // compilés pour les mêmes sorties). Avec `TaaSettings::sceneDepth`, la profondeur de la scène remplace le second.
    AovSet requiredAovs() const override { return settings_.sceneDepth ? AovSet{Aov::kMotion} : AovSet{Aov::kMotion, Aov::kLinearDepth}; }
    bool samplesSceneDepth() const noexcept override { return enabled() && settings_.sceneDepth; }
    bool wantsJitter() const noexcept override { return enabled(); }
    // G1492 : dernier effet, il écrit la sortie avec son historique, dans la même passe. Le framebuffer d'une fenêtre OpenGL ne s'attache
    // qu'à une passe à une seule cible.
    bool canPresentScene() const noexcept override
    {
        const rhi::Capabilities &can = context_->device().capabilities();
        return enabled() && can.maxColorAttachments >= 3 && can.backend != rhi::Backend::kOpenGL;
    }
    core::Result<> presentScene(RenderPassContext &ctx, rhi::Format format) override { return resolve(ctx, format); }
    core::Result<> prepare(const FrameData &frame) override;

    TaaSettings &settings() noexcept { return settings_; }
    // La prochaine image ignore l'historique (coupure de scène, téléportation). Aussi fait automatiquement : première image,
    // changement de taille, image sautée (plugin désactivé entre-temps).
    void resetHistory() noexcept { resetRequested_ = true; }
    // Vrai si la dernière image exécutée a produit un historique.
    bool historyValid() const noexcept { return historyValid_; }
    // Lecture CPU (bloquante) de l'information d'historique de la dernière image : 4 flottants par pixel (profondeur, mouvement,
    // images accumulées), lignes de haut en bas.
    core::Result<std::vector<std::array<float, 4>>> readHistoryInfo() const;

  private:
    explicit TaaFeature(std::shared_ptr<PostContext> context) : PostEffect(std::move(context)) {}
    core::Result<> declare(RenderGraphBuilder &builder) override;
    // G1490 : rien de l'image n'est copié à la déclaration ; un graphe gardé reçoit les tampons de l'historique, échangés à chaque image.
    std::optional<std::uint64_t> declareSignature() const override { return 0; }
    core::Result<> refreshPasses(RenderGraph &graph) override;
    void beginImage() noexcept; // choisit le tampon lu et le tampon écrit de cette image, et si l'historique vaut encore
    // `extra` : format de la cible 0, qui reçoit la même couleur que l'historique (kUndefined : aucune).
    core::Result<> resolve(RenderPassContext &ctx, rhi::Format extra);
    core::Result<> ensureTargets(rhi::Extent2D size);
    void destroyTargets() noexcept;

    TaaSettings settings_;
    // Variante de taa_resolve.frag, compilée à son premier usage : profondeur linéaire (AOV), une cible de plus (G1430, G1492), écrêtage
    // stable (G1495).
    core::Result<const ShaderProgram *> program(bool linearDepth, bool withScene);
    std::array<std::shared_ptr<ShaderProgram>, 8> programs_;
    glm::mat4 proj_{1.0f};      // projection de l'image (`prepare`)
    bool orthographic_ = false; // projection et échelle des profondeurs de la dernière information écrite
    float depthScale_ = 0.0f;
    std::array<rhi::TextureHandle, 2> color_{};
    std::array<rhi::TextureHandle, 2> info_{};
    rhi::Extent2D size_{};
    std::uint32_t last_ = 0; // tampon écrit par la dernière image exécutée (si historyValid_)
    bool historyValid_ = false;
    bool resetRequested_ = true;
    std::uint64_t prepared_ = 0;     // images préparées (prepare est appelé à chaque image, plugin activé ou non)
    std::uint64_t lastResolved_ = 0; // valeur de prepared_ à la dernière exécution (une image sautée : historique ignoré)
    bool reset_ = true;              // image en cours : historique ignoré (`beginImage`)
    struct Graph                     // ressources de la passe déclarée
    {
        RgTexture scene;
        RgTexture motion;
        RgTexture sceneDepth;
        RgTexture linearDepth;
        RgTexture previousColor;
        RgTexture previousInfo;
        RgTexture nextColor;
        RgTexture nextInfo;
    } in_;
};

// ── Enregistrement ──────────────────────────────────────────────────────────────────────────────────────────────────
// Plugins enregistrés (pointeurs non possédés, valables tant que le renderer les garde ; nuls s'ils ne sont pas enregistrés).
struct AntiAliasing
{
    TaaFeature *taa = nullptr;
    FxaaFeature *fxaa = nullptr;
    SmaaFeature *smaa = nullptr;

    // Active la technique demandée, désactive les autres (kNone : toutes). kUnsupported si elle n'est pas enregistrée.
    core::Result<> select(AntiAliasingMode mode) noexcept;
    AntiAliasingMode mode() const noexcept;
};

// TAA (désactivé) : à enregistrer après les plugins de la scène et AVANT `addPostEffects` (il travaille sur la scène HDR).
core::Result<TaaFeature *> addTemporalAntiAliasing(SceneRenderer &renderer, std::shared_ptr<PostContext> context);
// FXAA et SMAA (désactivés) : à enregistrer APRÈS `addPostEffects` (valeurs affichées) et avant les superpositions.
core::Result<AntiAliasing> addEdgeAntiAliasing(SceneRenderer &renderer, std::shared_ptr<PostContext> context);

} // namespace orosmo::renderer
