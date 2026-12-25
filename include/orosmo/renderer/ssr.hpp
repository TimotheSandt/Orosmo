// REN-15 (première moitié, M10 L3) : réflexions écran (SSR), en effet de post-traitement du graphe de passes (`PostEffect`).
//
// Pour chaque pixel assez lisse (rugosité sous `SsrSettings::maxRoughness`), le rayon réfléchi est suivi dans l'image : il avance
// en espace écran (interpolation correcte en perspective, McGuire et Mara 2014) et compare sa profondeur à la profondeur linéaire
// de la scène. Le point touché donne la couleur réfléchie (couleur de la scène de cette image, avant les effets suivants).
// Deux marches (règle 11, `ssrTraceFor`) :
//   - Hi-Z : une pyramide construite en compute, la profondeur la plus PROCHE et la plus LOINTAINE de chaque case. Le rayon saute la
//     case et monte d'un niveau quand il passe devant tout ce qu'elle couvre, ou derrière tout au-delà de l'épaisseur ; sinon il avance
//     jusqu'à la profondeur la plus proche de la case et descend (G1354) ; au niveau 0, le point touché est l'intersection avec la
//     profondeur du texel (sous-pixel). Chemin choisi si le périphérique a le compute (`Capabilities::compute`) et si `preferHiZ` ;
//   - linéaire : pas réguliers d'au moins un pixel (le pas grandit avec la longueur du rayon à l'écran pour tenir en `steps` pas),
//     puis recherche par dichotomie entre les deux derniers pas. Chemin de repli, sans compute ni mip de profondeur.
// Un rayon qui passe derrière une surface plus loin que `thickness` continue (il peut toucher ce qui est derrière un objet fin).
// M10 bis (correction après test de l'auteur) : la pyramide la plus lointaine évite au Hi-Z de traverser pixel par pixel ce qui
// est devant le rayon (il épuisait ses itérations derrière la sphère de la scène `lighting` : colonnes sans reflet, traînées).
//
// Entrées : la profondeur de la scène (`samplesSceneDepth`) et deux AOV de la passe de scène (REN-21), normales et réflectance (F0 et
// rugosité), demandés tant que l'effet est enregistré (`requiredAovs`) ; FrameData (groupe 0 de l'image) ; l'IBL du groupe 0 s'il est
// enregistré AVANT cet effet (`IblFeature`, liaisons 5 à 7).
//
// Composition (même split-sum que `iblShade`, ibl.glsl) : couleur += intensité × confiance × S × (touché − E), où S est la part
// spéculaire du matériau (table BRDF de l'IBL, ou son approximation analytique `ssrEnvBrdfApprox` sans IBL) et E le reflet de
// l'environnement que le matériau a déjà reçu (cube préfiltré × intensité spéculaire de l'IBL ; 0 sans IBL). Un rayon qui sort de
// l'écran, part trop loin ou ne touche rien a une confiance nulle : le pixel garde son reflet d'IBL (repli). La confiance
// s'atténue près des bords de l'écran (`edgeFade`), avec la rugosité (`roughnessFadeStart` à `maxRoughness`), en fin de rayon, sur
// la face arrière d'un objet, quand le point touché est loin derrière la surface vue (`ssrThicknessFade` : bord d'une silhouette,
// au lieu d'un escalier) et quand le rayon revient vers la caméra (`ssrTowardCameraFade`). La couleur touchée est lue en
// bilinéaire et moyennée sur le cône du reflet (`ssrConeRadius` : rugosité² × longueur du rayon à l'écran, neuf lectures fixes,
// sans bruit) : un sol un peu rugueux a un reflet un peu flou, comme son reflet d'IBL. Désactivé ou non enregistré : l'image ne
// change pas.
//
// Limites (docs/GAPS.md G1298 à G1300) : seul ce qui est à l'écran se reflète (le dessous d'une sphère posée, l'arrière d'un
// objet, ce qui sort du cadre retombent sur l'IBL ou les sondes de reflet) ; l'épaisseur des objets est inconnue (une seule
// couche de profondeur) ; le flou est un cône de lectures, pas une pyramide de couleurs filtrée ni une accumulation temporelle.
//
// Les fonctions pures ci-dessous (`ssr*`) sont les références CPU de shaders/rhi/post/ssr_common.glsl (même formules, mêmes
// parcours) : tests/renderer/ssr_tests.cpp les compare entre elles et au GPU.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/post_effects.hpp"
#include "orosmo/rhi/capabilities.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace orosmo::renderer
{

enum class SsrTrace : std::uint8_t
{
    kLinear, // pas réguliers (repli)
    kHiZ,    // pyramide de profondeur (compute)
};
const char *toString(SsrTrace trace) noexcept;

// Qualité : nombre de pas par rayon (deux fois plus d'itérations en Hi-Z, `ssrHiZIterations`), `ssrStepsFor`.
enum class SsrQuality : std::uint8_t
{
    kLow,    // 16
    kMedium, // 32
    kHigh,   // 64
};
std::uint32_t ssrStepsFor(SsrQuality quality) noexcept;

struct SsrSettings
{
    std::uint32_t steps = 32;        // pas (linéaire) au plus par rayon, borné à [1, 256] ; Hi-Z : ssrHiZIterations(steps) itérations
    float intensity = 1.0f;          // 0 : aucun effet ; 1 : le reflet trouvé remplace celui de l'environnement
    float maxRoughness = 0.5f;       // rugosité à partir de laquelle il n'y a plus de réflexion
    float roughnessFadeStart = 0.3f; // réflexion entière jusqu'ici, puis diminue jusqu'à `maxRoughness`
    float maxDistance = 50.0f;       // longueur du rayon (unités monde)
    float thickness = 0.5f;          // épaisseur supposée d'une surface vue de face (unités monde) : derrière, le rayon passe
    float edgeFade = 0.1f;           // part de l'écran, depuis chaque bord, où la réflexion s'éteint (0 : aucune atténuation)
    bool preferHiZ = true;           // Hi-Z si le périphérique a le compute ; sinon (ou faux) marche linéaire
    // Rayons guides (Hi-Z) : un rayon complet tous les `guideSpacing` pixels dans chaque sens (2, 4 ou 8) ; là où les quatre qui
    // l'entourent touchent au même endroit, le rayon d'un pixel part juste avant, au lieu de refaire tout le chemin. Le point touché
    // reste celui du rayon du pixel. Seule perte : un objet plus étroit que l'espacement dans le reflet, que les quatre guides
    // manquent. 0 ou 1 : aucun guide, chaque rayon fait tout son chemin.
    std::uint32_t guideSpacing = 1;
};

// ── Références CPU (ssr_common.glsl) ────────────────────────────────────────────────────────────────────────────────
inline constexpr float kSsrFar = 1.0e30f; // profondeur d'un pixel sans géométrie dans la pyramide

// 1 jusqu'à `fadeStart`, 0 à partir de `maxRoughness`, linéaire entre les deux. `maxRoughness` <= 0 : toujours 0.
float ssrRoughnessFade(float roughness, float fadeStart, float maxRoughness) noexcept;
// Atténuation au bord : 0 sur le bord de l'écran, 1 à `border` (part de l'écran) du bord et au-delà ; `border` <= 0 : 1 partout
// dans l'écran ; 0 hors de l'écran (uv hors de [0, 1]).
float ssrEdgeFade(const glm::vec2 &uv, float border) noexcept;
// Atténuation en fin de rayon : 1 jusqu'aux trois quarts de sa longueur, puis 0 au bout (`fraction` : 0 au départ, 1 au bout).
float ssrDistanceFade(float fraction) noexcept;
// Confiance d'un point touché selon la profondeur `penetration` (unités monde, >= 0) du rayon derrière la surface vue à ce pixel :
// 1 jusqu'à la moitié de `thickness`, puis lissée (smoothstep) jusqu'à 0 à `thickness`. Le bord d'une silhouette (où le rayon
// entre déjà loin derrière) s'estompe vers le repli au lieu de montrer les marches des pixels de la profondeur. `thickness` <= 0 :
// 1 seulement à 0.
float ssrThicknessFade(float penetration, float thickness) noexcept;
// Atténuation d'un rayon qui revient vers la caméra (`directionZ` : z de sa direction unitaire en espace de vue, la caméra regarde
// vers -z) : 1 jusqu'à 0,25, 0 à partir de 0,75 (smoothstep). Il ne peut toucher que l'arrière des objets, invisible à l'écran.
float ssrTowardCameraFade(float directionZ) noexcept;
// Rayon (en pixels) du cône du reflet au point touché : rugosité² (alpha de GGX, tangente du demi-angle du lobe) × longueur
// `rayPixels` du rayon à l'écran, bornée à `kSsrMaxConeRadius`. Sous un demi-pixel, une seule lecture.
inline constexpr float kSsrMaxConeRadius = 8.0f;
float ssrConeRadius(float roughness, float rayPixels) noexcept;
// Part spéculaire d'un environnement (split-sum) sans table : approximation analytique de B. Karis (2014), f0 × A + B.
glm::vec3 ssrEnvBrdfApprox(const glm::vec3 &f0, float roughness, float nDotV) noexcept;

// Rayon en espace écran : uv (0 à 1, origine en haut à gauche, comme blit.vert) des deux bouts et termes d'interpolation correcte
// en perspective (1/w et z/w). `tMax` : fin du rayon dans l'écran (< 1 s'il en sort avant `maxDistance`).
struct SsrRay
{
    glm::vec2 s0{0.0f};
    glm::vec2 s1{0.0f};
    float k0 = 1.0f, k1 = 1.0f; // 1 / w
    float q0 = 0.0f, q1 = 0.0f; // z vue / w
    float tMax = 0.0f;
    bool leavesScreen = false;
    bool valid = false;
};
// `viewPosition` et `direction` (unitaire) en espace de vue (caméra vers -z) ; `nearZ` : z vue du plan proche (négatif ; le
// rayon s'arrête avant lui). Invalide si le départ est derrière le plan proche ou hors de l'écran.
SsrRay ssrMakeRay(const glm::vec3 &viewPosition, const glm::vec3 &direction, const glm::mat4 &projection, float maxDistance,
                  float nearZ) noexcept;
// Profondeur linéaire (distance le long de l'axe de la vue) du rayon au paramètre t (0 à 1 entre s0 et s1).
float ssrRayDepth(const SsrRay &ray, float t) noexcept;
// Paramètre t où le rayon atteint la profondeur linéaire `depth` (non borné ; t courant si le rayon ne change pas de profondeur).
float ssrRayTAtDepth(const SsrRay &ray, float depth, float fallback) noexcept;

// G1411 : profondeur de la scène (z inversé, 0 : pas de géométrie) vers la profondeur linéaire. La marche Hi-Z compare des grandeurs
// affines en la profondeur de la scène, `terms.x + terms.y × profondeur` : l'inverse de la profondeur linéaire en perspective, son opposé
// en orthographique.
bool ssrOrthographic(const glm::mat4 &projection) noexcept;
glm::vec2 ssrDepthTerms(const glm::mat4 &projection) noexcept;
float ssrLinearDepth(float sceneDepth, const glm::vec2 &terms, bool orthographic) noexcept; // 0 sans géométrie

// Profondeur linéaire d'une image (0 = pas de géométrie), lignes serrées, première ligne en haut.
struct SsrDepthImage
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> depth;
    float at(std::uint32_t x, std::uint32_t y) const noexcept { return depth[std::size_t{y} * width + x]; }
};
// Pyramide de la profondeur la plus proche : niveau 0 = l'image (0 remplacé par kSsrFar), niveau i = minimum des cases 2x..2x+1
// du niveau i - 1 ; la case x du niveau i couvre les pixels de x << i à (x + 1) << i, bornés à l'image, et un niveau a la moitié de
// la taille du précédent, arrondie au-dessus (mêmes valeurs que shaders/rhi/post/ssr_hiz.comp).
std::vector<SsrDepthImage> ssrBuildPyramid(const SsrDepthImage &linearDepth);
// Pyramide de la profondeur la plus lointaine (mêmes cases) : niveau 0 = l'image (0, pas de géométrie, reste 0 : rien à toucher),
// niveau i = maximum. Le Hi-Z saute une case entière quand le rayon est derrière tout ce qu'elle couvre, au-delà de l'épaisseur.
std::vector<SsrDepthImage> ssrBuildFarthestPyramid(const SsrDepthImage &linearDepth);

struct SsrHit
{
    bool hit = false;
    float t = 0.0f;
    glm::vec2 uv{0.0f};
    float penetration = 0.0f; // profondeur du rayon derrière la surface touchée (unités monde, 0 : il la traverse au pixel)
    std::uint32_t iterations = 0;
};
// Marches de référence : `steps` pas au plus (`ssrHiZIterations(steps)` itérations en Hi-Z), `thickness` en unités monde. Un touché
// a `penetration` <= `thickness`.
SsrHit ssrTraceLinear(const SsrRay &ray, const SsrDepthImage &linearDepth, std::uint32_t steps, float thickness) noexcept;
// Itérations de la marche Hi-Z pour `steps` pas (borné à [1, 256]) : deux par pas, une descente et un saut par case, ce que coûte
// le passage le long d'une silhouette (M10 bis : avec une seule, les rayons qui longeaient le bord de la sphère de la scène
// `lighting` s'arrêtaient avant le mur, en colonnes).
std::uint32_t ssrHiZIterations(std::uint32_t steps) noexcept;
// Espacement appliqué des rayons guides : puissance de deux de 1 (aucun) à 8.
std::uint32_t ssrGuideSpacing(std::uint32_t spacing) noexcept;
// `nearest` : ssrBuildPyramid ; `farthest` : ssrBuildFarthestPyramid (mêmes niveaux) ; vide : aucune case n'est sautée par
// derrière (parcours d'avant la correction, gardé pour la comparaison des tests). `start` : t de départ donné par ssrGuidedStart (0 :
// au pixel).
SsrHit ssrTraceHiZ(const SsrRay &ray, std::span<const SsrDepthImage> nearest, std::span<const SsrDepthImage> farthest, std::uint32_t steps,
                   float thickness, float start = 0.0f) noexcept;
// Départ d'un rayon d'après les uv touchées par les quatre rayons guides qui entourent son pixel (kSsrGuideMiss : rien touché ;
// kSsrGuideNone : pixel qui ne reflète pas). Les quatre touchent à moins de kSsrGuideAgreement × `spacing` pixels les uns des autres : un
// pixel avant le plus proche des quatre points, le long du rayon. `missed` : les quatre n'ont rien touché, le rayon n'est pas suivi.
inline constexpr float kSsrGuideMiss = -1.0f;
inline constexpr float kSsrGuideNone = -2.0f;
inline constexpr float kSsrGuideAgreement = 6.0f;
struct SsrGuidedStart
{
    bool missed = false;
    float t = 0.0f; // 0 : pas d'accord, départ au pixel
};
SsrGuidedStart ssrGuidedStart(const SsrRay &ray, const std::array<glm::vec2, 4> &guides, const glm::vec2 &size,
                              std::uint32_t spacing) noexcept;

// Marche retenue : Hi-Z si `settings.preferHiZ` et si le périphérique a le compute, linéaire sinon.
SsrTrace ssrTraceFor(const rhi::Capabilities &capabilities, const SsrSettings &settings) noexcept;

// ── Effet ───────────────────────────────────────────────────────────────────────────────────────────────────────────
class SsrFeature final : public PostEffect
{
  public:
    static constexpr const char *kName = "post.ssr";
    static constexpr const char *kPyramidTexture = "post.ssr.hiz";   // RG32F : la plus proche, la plus lointaine (ssr_hiz.comp)
    static constexpr const char *kTilesTexture = "post.ssr.tiles";   // R32UI : 1 par carré de 16 × 16 pixels où un pixel peut refléter
    static constexpr const char *kGuidesTexture = "post.ssr.guides"; // RG32F : uv touchée par les rayons guides
    // Les programmes des deux marches (et la pyramide, si le compute existe) sont compilés ici.
    static core::Result<std::unique_ptr<SsrFeature>> create(std::shared_ptr<PostContext> context);
    std::string name() const override { return kName; }
    // Marche aussi sur une scène RGBA8 (les reflets y restent bornés à [0, 1]) : ne force pas la scène HDR.
    bool needsHdr() const noexcept override { return false; }
    // Normales et réflectance (F0, rugosité) : demandées tant que l'effet est enregistré, même désactivé (les programmes de maillage
    // ne changent pas quand on l'allume ou l'éteint). La profondeur est celle de la scène.
    AovSet requiredAovs() const override;
    bool samplesSceneDepth() const noexcept override { return true; }
    core::Result<> prepare(const FrameData &frame) override;

    SsrSettings &settings() noexcept { return settings_; }
    const SsrSettings &settings() const noexcept { return settings_; }
    // Marche déclarée à la dernière image (kLinear avant la première).
    SsrTrace lastTrace() const noexcept { return lastTrace_; }
    // Vrai si la dernière image a lu l'IBL du groupe 0 (repli des rayons perdus et part déjà reçue retirée).
    bool usedEnvironment() const noexcept { return usedEnvironment_; }
    // M10 L6 : vrai si la dernière image a lu les sondes de reflet de l'éclairage global (GiFeature enregistré avant l'effet) :
    // la part de l'environnement déjà reçue par le matériau les comprend là où elles couvrent le point.
    bool usedProbes() const noexcept { return usedProbes_; }

  private:
    explicit SsrFeature(std::shared_ptr<PostContext> context) : PostEffect(std::move(context)) {}
    core::Result<> declare(RenderGraphBuilder &builder) override;
    std::optional<std::uint64_t> declareSignature() const override;
    struct HiZTextures
    {
        RgTexture pyramid;
        RgTexture tiles; // un texel par carré de 16 × 16 pixels : non nul si un pixel peut y refléter
    };
    HiZTextures declareHiZ(RenderGraph &graph, RgTexture depth, RgTexture reflectance, rhi::Extent2D size);
    // Ce que dessinent la marche et la composition : les carrés réfléchissants en Hi-Z, un triangle plein écran sinon.
    std::filesystem::path vertexShader(SsrTrace trace) const;
    enum class March : std::uint8_t // variantes de ssr.frag
    {
        kLinear,
        kHiZ,
        kGuide,  // Hi-Z, un rayon tous les `guideSpacing` pixels : écrit l'uv touchée
        kGuided, // Hi-Z, départ donné par les guides
        kCount,
    };
    core::Result<std::shared_ptr<ShaderProgram>> traceProgram(March march, bool environment, bool probes);

    SsrSettings settings_;
    std::shared_ptr<ShaderProgram> programs_[static_cast<std::size_t>(March::kCount)][2][2]; // [marche][IBL][sondes de reflet (M10 L6)]
    std::shared_ptr<ShaderProgram> pyramidFromDepth_;
    std::shared_ptr<ShaderProgram> pyramidReduce_;
    std::shared_ptr<ShaderProgram> composite_[2]; // [marche] : plein écran, ou les carrés réfléchissants (ssr_tiles.vert)
    SsrTrace lastTrace_ = SsrTrace::kLinear;
    bool usedEnvironment_ = false;
    bool usedProbes_ = false;
    // Projection de l'image : la pyramide porte des profondeurs linéaires à l'écran (ssr_hiz.comp).
    bool orthographic_ = false;
    glm::vec2 depthTerms_{0.0f}; // ssrDepthTerms (ssr_common.glsl)
};

} // namespace orosmo::renderer
