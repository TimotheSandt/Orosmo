// REN-15 (première moitié, M10 L3) : réflexions écran (SSR), en effet de post-traitement du graphe de passes (`PostEffect`).
//
// Pour chaque pixel assez lisse (rugosité sous `SsrSettings::maxRoughness`), le rayon réfléchi est suivi dans l'image : il avance
// en espace écran (interpolation correcte en perspective, McGuire et Mara 2014) et compare sa profondeur à la profondeur linéaire
// de la scène. Le point touché donne la couleur réfléchie (couleur de la scène de cette image, avant les effets suivants).
// Deux marches (règle 11, `ssrTraceFor`) :
//   - Hi-Z : pyramide de la profondeur la plus PROCHE (minimum de la profondeur linéaire) construite en compute, parcourue en
//     montant d'un niveau quand le rayon passe devant toute la case et en descendant sinon ; chemin choisi si le périphérique a
//     le compute (`Capabilities::compute`) et si `preferHiZ` ;
//   - linéaire : pas réguliers d'au moins un pixel (le pas grandit avec la longueur du rayon à l'écran pour tenir en `steps` pas),
//     puis recherche par dichotomie entre les deux derniers pas. Chemin de repli, sans compute ni mip de profondeur.
//
// Entrées : les AOV de la passe de scène (REN-21) normales, matériau (rugosité, métal), profondeur linéaire et albédo, demandés
// tant que l'effet est enregistré (`requiredAovs`) ; FrameData (groupe 0 de l'image) ; l'IBL du groupe 0 s'il est enregistré AVANT
// cet effet (`IblFeature`, liaisons 5 à 7).
//
// Composition (même split-sum que `iblShade`, ibl.glsl) : couleur += intensité × confiance × S × (touché − E), où S est la part
// spéculaire du matériau (table BRDF de l'IBL, ou son approximation analytique `ssrEnvBrdfApprox` sans IBL) et E le reflet de
// l'environnement que le matériau a déjà reçu (cube préfiltré × intensité spéculaire de l'IBL ; 0 sans IBL). Un rayon qui sort de
// l'écran, part trop loin ou ne touche rien a une confiance nulle : le pixel garde son reflet d'IBL (repli). La confiance
// s'atténue près des bords de l'écran (`edgeFade`), avec la rugosité (`roughnessFadeStart` à `maxRoughness`), en fin de rayon et
// sur la face arrière d'un objet. Désactivé ou non enregistré : l'image ne change pas.
//
// Les fonctions pures ci-dessous (`ssr*`) sont les références CPU de shaders/rhi/post/ssr_common.glsl (même formules, mêmes
// parcours) : tests/renderer/ssr_tests.cpp les compare entre elles et au GPU.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/post_effects.hpp"
#include "orosmo/rhi/capabilities.hpp"

#include <glm/glm.hpp>

#include <cstdint>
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

// Qualité : nombre de pas (ou d'itérations Hi-Z) par rayon, `ssrStepsFor`.
enum class SsrQuality : std::uint8_t
{
    kLow,    // 16
    kMedium, // 32
    kHigh,   // 64
};
std::uint32_t ssrStepsFor(SsrQuality quality) noexcept;

struct SsrSettings
{
    std::uint32_t steps = 32;        // pas (linéaire) ou itérations (Hi-Z) au plus par rayon, borné à [1, 256]
    float intensity = 1.0f;          // 0 : aucun effet ; 1 : le reflet trouvé remplace celui de l'environnement
    float maxRoughness = 0.5f;       // rugosité à partir de laquelle il n'y a plus de réflexion
    float roughnessFadeStart = 0.3f; // réflexion entière jusqu'ici, puis diminue jusqu'à `maxRoughness`
    float maxDistance = 50.0f;       // longueur du rayon (unités monde)
    float thickness = 0.5f;          // épaisseur supposée d'une surface vue de face (unités monde) : derrière, le rayon passe
    float edgeFade = 0.1f;           // part de l'écran, depuis chaque bord, où la réflexion s'éteint (0 : aucune atténuation)
    bool preferHiZ = true;           // Hi-Z si le périphérique a le compute ; sinon (ou faux) marche linéaire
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

// Profondeur linéaire d'une image (0 = pas de géométrie), lignes serrées, première ligne en haut.
struct SsrDepthImage
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<float> depth;
    float at(std::uint32_t x, std::uint32_t y) const noexcept { return depth[std::size_t{y} * width + x]; }
};
// Pyramide de la profondeur la plus proche : niveau 0 = l'image (0 remplacé par kSsrFar), niveau i = minimum des cases 2x..2x+1
// du niveau i - 1, la dernière case d'un bord impair prenant aussi le reste (même règle que shaders/rhi/post/ssr_hiz.comp).
std::vector<SsrDepthImage> ssrBuildPyramid(const SsrDepthImage &linearDepth);

struct SsrHit
{
    bool hit = false;
    float t = 0.0f;
    glm::vec2 uv{0.0f};
    std::uint32_t iterations = 0;
};
// Marches de référence : `steps` au plus (ou itérations), `thickness` en unités monde.
SsrHit ssrTraceLinear(const SsrRay &ray, const SsrDepthImage &linearDepth, std::uint32_t steps, float thickness) noexcept;
SsrHit ssrTraceHiZ(const SsrRay &ray, std::span<const SsrDepthImage> pyramid, std::uint32_t steps, float thickness) noexcept;

// Marche retenue : Hi-Z si `settings.preferHiZ` et si le périphérique a le compute, linéaire sinon.
SsrTrace ssrTraceFor(const rhi::Capabilities &capabilities, const SsrSettings &settings) noexcept;

// ── Effet ───────────────────────────────────────────────────────────────────────────────────────────────────────────
class SsrFeature final : public PostEffect
{
  public:
    static constexpr const char *kName = "post.ssr";
    static constexpr const char *kPyramidTexture = "post.ssr.hiz";
    // Les programmes des deux marches (et la pyramide, si le compute existe) sont compilés ici.
    static core::Result<std::unique_ptr<SsrFeature>> create(std::shared_ptr<PostContext> context);
    std::string name() const override { return kName; }
    // Marche aussi sur une scène RGBA8 (les reflets y restent bornés à [0, 1]) : ne force pas la scène HDR.
    bool needsHdr() const noexcept override { return false; }
    // Normales, matériau, profondeur linéaire, albédo : demandés tant que l'effet est enregistré, même désactivé (les programmes
    // de maillage ne changent pas quand on l'allume ou l'éteint).
    AovSet requiredAovs() const override;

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
    core::Result<std::shared_ptr<ShaderProgram>> traceProgram(SsrTrace trace, bool environment, bool probes);

    SsrSettings settings_;
    std::shared_ptr<ShaderProgram> programs_[2][2][2]; // [marche][avec IBL][avec les sondes de reflet (M10 L6)]
    std::shared_ptr<ShaderProgram> pyramidFromDepth_;
    std::shared_ptr<ShaderProgram> pyramidReduce_;
    SsrTrace lastTrace_ = SsrTrace::kLinear;
    bool usedEnvironment_ = false;
    bool usedProbes_ = false;
};

} // namespace orosmo::renderer
