// REN-20a (M10 bis L2) : effets de caméra, profondeur de champ (depth of field) et flou de mouvement (motion blur). Deux effets de
// post-traitement du graphe de passes (`PostEffect`), ÉTEINTS par défaut : éteints, ils ne déclarent aucune passe et l'image ne
// change pas au pixel près (règle 2).
//
// Place dans la chaîne (ordre d'enregistrement, docs/03 §11) : scène → TAA → profondeur de champ → flou de mouvement → exposition
// automatique → bloom → tonemapping → étalonnage → FXAA/SMAA. `addCameraEffects` s'appelle donc APRÈS `addTemporalAntiAliasing`
// et AVANT `addPostEffects`. Les deux effets travaillent à la résolution de rendu, sur la scène HDR ou LDR (ils ne forcent pas la
// scène en virgule flottante).
//
// Profondeur : les deux effets lisent la profondeur de la scène (D32F, reverse-Z) et la linéarisent avec la projection de l'image
// (`FrameData::proj`). Elle couvre aussi les objets instanciés et pilotés par le GPU, qui n'écrivent pas d'AOV (G169).
// `addCameraEffects` rend donc la profondeur échantillonnable (`SceneRenderer::setDepthAsTextureEnabled(true)`).
//
// ── Profondeur de champ (`DepthOfFieldFeature`, « post.dof ») ──
// Cercle de confusion (circle of confusion, CoC) d'une lentille mince (thin lens) : un point à la distance z, pour une mise au point
// à S, une focale f et une ouverture N (f-stop, diamètre de la pupille A = f / N), fait sur le capteur un disque de diamètre
//     c = A · f · |z − S| / (z · (S − f)).
// Ramené en pixels par la hauteur du capteur (`sensorHeight`) et la hauteur de l'image, divisé par deux (rayon), et SIGNÉ : négatif
// devant la mise au point (champ proche, near field), positif derrière (champ lointain, far field). En pratique
//     rayon(z) = K · (1 − S / z),   K = ½ · hauteur image / hauteur capteur · f² / (N · (S − f)),
// borné à ± `maxCocRadius`. Passes (`post.dof.*`) :
//   1. `setup` (demi-résolution) : couleur moyenne de 2×2 pixels et CoC du plus proche des quatre (alpha) ;
//   2. `tiles` puis `dilate` : CoC proche maximal par tuile de 16 pixels, étendu aux tuiles voisines (le premier plan flou déborde), et
//      classe de la tuile : nette, de couleur unie (rien à flouter) ou floue. `gather` et `composite` ne dessinent que les carrés de 64
//      pixels qui ont une tuile floue ou unie (G1441) ;
//   3. `gather` (demi-résolution, deux sorties) : disque d'échantillons (spirale de l'angle d'or). Champ proche (near field) = les
//      échantillons nettement devant le pixel et devant la mise au point, en « scatter-as-gather » : chacun répartit sa couleur
//      sur son disque, d'où une couleur et une couverture (alpha, prémultiplié) ; champ du pixel = moyenne des autres échantillons
//      dont le CoC couvre la distance (un échantillon plus loin que le pixel ne s'étend pas au-delà de deux fois son CoC lointain :
//      le fond ne bave pas sur un objet net) ;
//   4. `composite` (pleine résolution) : net → champ du pixel selon |CoC| (agrandissement bilatéral : un texel de CoC trop
//      différent est écarté), puis champ proche par-dessus selon sa
//      couverture, mélangé sur place à la scène ; un pixel au point (|CoC| < 1 pixel) sans premier plan flou voisin garde sa couleur
//      exacte.
//
// ── Flou de mouvement (`MotionBlurFeature`, « post.motion-blur ») ──
// Par objet, reconstruction de McGuire et al. 2012 (« A Reconstruction Filter for Plausible Motion Blur »). Vecteur de flou d'un
// pixel : son déplacement depuis l'image précédente (AOV `motion`, en pixels) × `shutter` (fraction de l'image pendant laquelle
// l'obturateur est ouvert), borné à `maxBlurPixels` : c'est la longueur de la traînée. Passes (`post.motion-blur.*`) :
//   1. `tiles-x` puis `tiles` : demi-vecteur le plus long de chaque tuile de K = ⌈maxBlurPixels / 2⌉ pixels (K pixels d'une ligne,
//      puis K lignes) ;
//   2. `neighbor` : le plus long des 3×3 tuiles voisines (couvre tout pixel qu'un voisin peut atteindre) ;
//   3. `reconstruct` : `sampleCount` échantillons le long du vecteur du voisinage ; chacun prend la couleur de l'échantillon si,
//      plus proche, il passe sur le pixel pendant l'ouverture, ou si le pixel, en mouvement, le laisse voir derrière lui (profondeur
//      douce, cylindres de vitesse), et la couleur du pixel sinon : traînée en rampe linéaire de largeur vitesse × shutter, centrée
//      sur la position courante. Différence avec l'article : parts « tout ou rien » au lieu de ses cônes et de son poids 1 / |v|
//      du pixel, qui raccourcissent la traînée. Un pixel dont le voisinage ne bouge pas (moins d'un demi-pixel) garde sa couleur
//      exacte. Caméra immobile, seuls les carrés de 64 pixels où un objet bouge sont reconstruits, puis remis dans la scène par `copy`
//      (G1444) ; caméra qui bouge, toute l'image l'est, sans copie sur une scène HDR.
// Limites : les objets instanciés et pilotés par le GPU n'ont pas de vecteur de mouvement (G169, jusqu'au lot L10) ; le ciel
// (aucune géométrie) n'a pas de mouvement de caméra (G1031).
//
// Les fonctions pures ci-dessous sont les références CPU des shaders (shaders/rhi/post/camera_effects_common.glsl, dof_*.frag,
// motion_blur_*.frag) : tests/renderer/camera_effects_tests.cpp les compare à la lentille mince et à des données synthétiques.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/post_effects.hpp"
#include "orosmo/rhi/capabilities.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace orosmo::renderer
{

class SceneRenderer;

// ── Profondeur de champ ─────────────────────────────────────────────────────────────────────────────────────────────
// Réglages physiques (A139 Q7). Les distances sont en unités monde, lues comme des mètres ; focale et capteur en millimètres.
// Un modèle simplifié (`focusDistance`, `focusRange`) pourrait s'ajouter ici à côté : `depthOfFieldCoc` est le seul endroit qui
// transforme ces réglages en CoC (`DofCoc`), le reste de l'effet ne lit que ce résultat.
struct DepthOfFieldSettings
{
    float focusDistance = 10.0f;    // distance de mise au point (m), le long de l'axe de la vue
    float aperture = 2.8f;          // ouverture en f-stop (N) : plus petit = pupille plus grande = plus de flou
    float focalLength = 0.0f;       // focale (mm) ; <= 0 : déduite du champ de vision de la caméra, sensorHeight / (2 tan(fov / 2))
    float sensorHeight = 24.0f;     // hauteur du capteur (mm) ; 24 : plein format 36 × 24
    float maxCocRadius = 16.0f;     // rayon de flou maximal (pixels de la résolution de rendu), 1 à 64
    std::uint32_t sampleCount = 48; // échantillons du disque par pixel de demi-résolution, 8 à 128
};

// CoC d'une image : rayon(z) = scale · (1 − focusDistance / z), borné à ± maxRadius (pixels, négatif devant la mise au point).
struct DofCoc
{
    float scale = 0.0f;         // K, en pixels (rayon d'un point à l'infini)
    float focusDistance = 1.0f; // S (m)
    float maxRadius = 0.0f;
    float focalLength = 0.0f; // focale utilisée (mm)
};

// Diamètre (mm, signé : négatif devant) du cercle de confusion d'une lentille mince sur le capteur, pour un point à `distance` (m).
float thinLensCocDiameter(float distance, float focusDistance, float aperture, float focalLengthMm) noexcept;
// Focale (mm) d'un champ de vision vertical donné par la projection (`proj[1][1]` = 1 / tan(fov / 2)) et la hauteur du capteur.
float focalLengthFromProjection(float projYScale, float sensorHeightMm) noexcept;
// CoC de l'image : `projYScale` = proj[1][1] de la caméra, `imageHeight` en pixels (résolution de rendu).
DofCoc depthOfFieldCoc(const DepthOfFieldSettings &settings, float projYScale, float imageHeight) noexcept;
// Rayon signé (pixels) du CoC à `distance` (m) ; même formule que `dofCocRadius` (camera_effects_common.glsl).
float dofCocRadius(const DofCoc &coc, float distance) noexcept;

class DepthOfFieldFeature final : public PostEffect
{
  public:
    static constexpr const char *kName = "post.dof";
    static constexpr std::uint32_t kTileSize = 8; // tuile en pixels de demi-résolution (16 pixels de rendu)
    static core::Result<std::unique_ptr<DepthOfFieldFeature>> create(std::shared_ptr<PostContext> context);

    std::string name() const override { return kName; }
    bool needsHdr() const noexcept override { return false; }
    // Deux cibles couleur dans la passe `gather` (champ proche, champ du pixel).
    static bool supportedBy(const rhi::Capabilities &capabilities) noexcept { return capabilities.maxColorAttachments >= 2; }
    bool supports(const rhi::Capabilities &capabilities) const noexcept override { return supportedBy(capabilities); }
    core::Result<> prepare(const FrameData &frame) override;

    DepthOfFieldSettings &settings() noexcept { return settings_; }
    const DepthOfFieldSettings &settings() const noexcept { return settings_; }
    // CoC de la dernière image exécutée (focale utilisée comprise) ; scale = 0 avant la première ou avec une caméra orthographique.
    const DofCoc &lastCoc() const noexcept { return lastCoc_; }

  private:
    explicit DepthOfFieldFeature(std::shared_ptr<PostContext> context) : PostEffect(std::move(context)) {}
    core::Result<> declare(RenderGraphBuilder &builder) override;
    std::optional<std::uint64_t> declareSignature() const override;
    // Mélangée sur place à la scène, ou écrite dans la couleur de rechange si la scène est l'historique du TAA (G1493). Rien avec une
    // caméra orthographique.
    SceneColorUse activeSceneColorUse(bool) const noexcept override
    {
        return projYScale_ > 0.0f ? SceneColorUse::kModifiesOrReplaces : SceneColorUse::kNone;
    }
    // Constantes de toutes les passes (dof_common.glsl).
    struct Push
    {
        glm::vec4 coc;
        glm::vec4 depth;
        glm::vec4 params;
        glm::vec4 target;
    };
    struct Input
    {
        std::uint32_t binding = 0;
        RgTexture texture;
        bool linear = false;
    };
    Push constants(rhi::Extent2D size) const;
    core::Result<> draw(RenderPassContext &ctx, const ShaderProgram &program, std::initializer_list<rhi::Format> targets,
                        std::initializer_list<Input> inputs, const Push &push, std::uint32_t vertices = 3);

    DepthOfFieldSettings settings_;
    std::shared_ptr<ShaderProgram> setup_;
    std::shared_ptr<ShaderProgram> tiles_;
    std::shared_ptr<ShaderProgram> dilate_;
    std::shared_ptr<ShaderProgram> gather_;
    std::shared_ptr<ShaderProgram> composite_;
    std::shared_ptr<ShaderProgram> compositeAll_; // toute l'image, vers une autre texture (G1493) ; compilé à son premier usage
    glm::vec4 depthParams_{0.0f};                 // linéarisation de la profondeur (voir camera_effects_common.glsl)
    float projYScale_ = 0.0f;                     // proj[1][1] ; 0 : caméra orthographique (pas de profondeur de champ)
    DofCoc lastCoc_;
};

// ── Flou de mouvement ───────────────────────────────────────────────────────────────────────────────────────────────
struct MotionBlurSettings
{
    float shutter = 0.5f;           // fraction de l'intervalle entre deux images (0,5 : obturateur à 180°) ; 0 à 1
    float maxBlurPixels = 32.0f;    // longueur maximale de la traînée (pixels de la résolution de rendu), 2 à 128
    std::uint32_t sampleCount = 16; // échantillons le long du vecteur du voisinage, 4 à 64
};

// Vecteur de flou (pixels, y vers le bas de l'image) d'un mouvement AOV `motion` ((NDC courant − NDC précédent) / 2) sur une image
// `width` × `height` : déplacement × shutter, borné à maxBlurPixels.
glm::vec2 motionBlurVector(const glm::vec2 &motion, float width, float height, const MotionBlurSettings &settings) noexcept;
// Côté des tuiles (pixels) : ⌈maxBlurPixels / 2⌉, au moins 1.
std::uint32_t motionBlurTileSize(const MotionBlurSettings &settings) noexcept;
// Références CPU des passes `tiles` et `neighbor` : `halfVectors` (largeur × hauteur, lignes de haut en bas) contient le
// demi-vecteur de flou de chaque pixel ; rend, par tuile, le plus long (à égalité, le premier rencontré dans l'ordre des lignes).
std::vector<glm::vec2> motionBlurTileMax(std::span<const glm::vec2> halfVectors, std::uint32_t width, std::uint32_t height,
                                         std::uint32_t tileSize);
// Plus long des 3×3 tuiles voisines (bords bornés).
std::vector<glm::vec2> motionBlurNeighborMax(std::span<const glm::vec2> tiles, std::uint32_t tilesX, std::uint32_t tilesY);

class MotionBlurFeature final : public PostEffect
{
  public:
    static constexpr const char *kName = "post.motion-blur";
    static core::Result<std::unique_ptr<MotionBlurFeature>> create(std::shared_ptr<PostContext> context);

    std::string name() const override { return kName; }
    bool needsHdr() const noexcept override { return false; }
    // Vecteurs de mouvement, tant que l'effet est enregistré (même éteint : les programmes de maillage ne changent pas quand on
    // l'allume ou l'éteint, comme le TAA).
    AovSet requiredAovs() const override { return {Aov::kMotion}; }
    core::Result<> prepare(const FrameData &frame) override;

    MotionBlurSettings &settings() noexcept { return settings_; }
    const MotionBlurSettings &settings() const noexcept { return settings_; }

  private:
    explicit MotionBlurFeature(std::shared_ptr<PostContext> context) : PostEffect(std::move(context)) {}
    core::Result<> declare(RenderGraphBuilder &builder) override;
    std::optional<std::uint64_t> declareSignature() const override;
    // Caméra immobile (connue après `prepare`), les carrés qui bougent sont remis dans la scène ; sinon, toute l'image est remplacée.
    SceneColorUse activeSceneColorUse(bool) const noexcept override
    {
        return cameraStill_ ? SceneColorUse::kModifies : SceneColorUse::kReplaces;
    }
    // Constantes de toutes les passes (motion_blur_common.glsl).
    struct Push
    {
        glm::vec4 params;
        glm::vec4 depth;
        glm::vec4 squares;
    };
    struct Input
    {
        std::uint32_t binding = 0;
        RgTexture texture;
    };
    Push constants(rhi::Extent2D size) const;
    core::Result<> draw(RenderPassContext &ctx, const ShaderProgram &program, rhi::Format format, std::initializer_list<Input> inputs,
                        const Push &push, std::uint32_t vertices = 3);

    MotionBlurSettings settings_;
    std::shared_ptr<ShaderProgram> tiles_;
    std::shared_ptr<ShaderProgram> neighbor_;
    std::shared_ptr<ShaderProgram> reconstruct_;        // toute l'image
    std::shared_ptr<ShaderProgram> reconstructSquares_; // carrés qui bougent (G1444)
    std::shared_ptr<ShaderProgram> apply_;
    glm::vec4 depthParams_{0.0f};
    // Caméra de la dernière image préparée, sans son décalage de sous-pixel : immobile, seuls des objets bougent (G1444).
    glm::mat4 lastView_{0.0f};
    glm::mat4 lastProjection_{0.0f};
    glm::vec4 lastCameraHigh_{0.0f};
    glm::vec4 lastCameraLow_{0.0f};
    bool cameraStill_ = false;
};

// ── Enregistrement ──────────────────────────────────────────────────────────────────────────────────────────────────
// Effets enregistrés (pointeurs non possédés, valables tant que le renderer les garde ; nuls s'ils ne sont pas pris en charge).
struct CameraEffects
{
    DepthOfFieldFeature *depthOfField = nullptr;
    MotionBlurFeature *motionBlur = nullptr;

    void disableAll() noexcept;
};

// Crée les deux effets (ÉTEINTS) et les enregistre : APRÈS `addTemporalAntiAliasing`, AVANT `addPostEffects`. Rend la profondeur
// de la scène échantillonnable. La profondeur de champ est absente (pointeur nul) sans deux cibles couleur (règle 11).
core::Result<CameraEffects> addCameraEffects(SceneRenderer &renderer, std::shared_ptr<PostContext> context);

} // namespace orosmo::renderer
