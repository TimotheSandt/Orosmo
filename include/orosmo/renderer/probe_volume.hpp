// M10 L6 (REN-15, seconde moitié) : données de l'éclairage global par sondes, côté CPU. Formats sauvegardables tels quels
// (L7, REN-16 : la cuisson hors ligne les remplira et les lumières `Baked` les liront) et références CPU des shaders
// (shaders/rhi/gi_common.glsl, gi.glsl, gi_project.comp) : tests/renderer/probe_volume_tests.cpp les compare.
//
// Grille d'irradiance (« Irradiance Volume » de Blender, « Light Probe Group / Adaptive Probe Volumes » d'Unity, « Volumetric
// Lightmap » d'Unreal) : une boîte couverte par une grille régulière de sondes. Placement déterministe (règle 9) : `counts` =
// ceil(taille / espacement) + 1 par axe (au moins 2), sondes aux coins des cellules, de `boxMin` à `boxMax` compris. Chaque sonde
// garde :
//   - l'irradiance / π en harmoniques sphériques d'ordre 2 (`ShIrradiance`, même base et mêmes unités que l'IBL, ibl.hpp) :
//     27 nombres, convolution par le cosinus exacte, une forme commune avec les sondes `LightProbe` existantes ;
//   - la distance aux surfaces autour d'elle (moyenne et moyenne du carré, « moments ») sur une carte octaédrique de 8 × 8 texels :
//     le test de Chebyshev (comme DDGI, Majercik et al. 2019) écarte une sonde cachée derrière un mur du point éclairé, pour que la
//     lumière ne traverse pas les murs. La visibilité demande une résolution par direction que 9 coefficients n'ont pas ;
//   - un état : jamais capturée, valide, ou dans un objet (plus d'un quart de faces arrière vues : la sonde est ignorée).
//
// Sondes de reflet (« Reflection Probe » d'Unity, « Reflection Cubemap » de Blender) : une capture de la scène depuis un point,
// préfiltrée par rugosité (niveau i : rugosité i / (niveaux - 1), comme le cube de l'IBL), rangée en carte octaédrique RGBA16F
// (une couche d'un tableau 2D par sonde), lue dans une boîte d'influence avec correction de parallaxe (« box projection »).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/culling.hpp"
#include "orosmo/renderer/ibl.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <vector>

namespace orosmo::renderer
{

inline constexpr std::uint32_t kMaxIrradianceProbes = 32768;
inline constexpr std::uint32_t kGiVisibilityTexels = 8;                     // côté intérieur de la carte de visibilité d'une sonde
inline constexpr std::uint32_t kGiVisibilityTile = kGiVisibilityTexels + 2; // avec sa bordure d'un texel (filtrage bilinéaire)
inline constexpr std::uint32_t kGiVisibilityTilesPerRow = 64;               // tuiles par ligne de l'atlas de visibilité
inline constexpr std::uint32_t kMaxReflectionProbes = 8;
inline constexpr std::uint32_t kCaptureFaces = 6;

// ── Directions ─────────────────────────────────────────────────────────────────────────────────────────────────────
// Encodage octaédrique dans [0, 1]² (même formule que octEncode / octDecode de shaders/include/orosmo/coords.glsl).
glm::vec2 giOctEncode(const glm::vec3 &direction) noexcept;
glm::vec3 giOctDecode(const glm::vec2 &uv) noexcept;

// Faces d'une capture (six vues à 90 degrés) : face f regarde `captureFaceForward(f)`, haut `captureFaceUp(f)` ; le texel (x, y)
// (ligne 0 en haut, repère du RHI A26) vise forward + right × ndc.x + up × ndc.y, right = forward × up. Mêmes faces dans
// gi_common.glsl (giCaptureDirection).
glm::vec3 captureFaceForward(std::uint32_t face) noexcept;
glm::vec3 captureFaceUp(std::uint32_t face) noexcept;
glm::vec3 captureTexelDirection(std::uint32_t face, std::uint32_t x, std::uint32_t y, std::uint32_t size) noexcept;
// Angle solide d'un texel d'une face de `size` texels (la somme sur les six faces vaut 4π à moins de 1 % près dès size = 4).
float captureTexelSolidAngle(std::uint32_t x, std::uint32_t y, std::uint32_t size) noexcept;
// Vue d'une face (repère des shaders) et projection 90 degrés, carrée, reverse-Z, plan lointain infini (camera.hpp).
glm::mat4 captureFaceView(std::uint32_t face, const glm::vec3 &position) noexcept;
glm::mat4 captureProjection(float nearPlane) noexcept;
// G1481 : faces (bit f : face f) où un objet de boîte `box` peut écrire un texel, pour une capture de `size` texels de côté prise de
// `position`. Une face écartée n'en reçoit aucun, quelle que soit la forme : la boîte est hors de sa pyramide, ou sa projection ne
// contient le centre d'aucun texel (objet petit ou loin). L'image est donc la même sans ce dessin. `box` valide, repère de `position`.
std::uint32_t captureFaceMask(const Aabb &box, const glm::vec3 &position, std::uint32_t size, float nearPlane) noexcept;

// ── Grille d'irradiance ────────────────────────────────────────────────────────────────────────────────────────────
struct IrradianceVolumeDesc
{
    glm::vec3 boxMin{-5.0f};
    glm::vec3 boxMax{5.0f};
    float spacing = 1.0f; // écart voulu entre deux sondes (m) ; l'écart réel est taille / (counts - 1), jamais plus grand
    friend bool operator==(const IrradianceVolumeDesc &, const IrradianceVolumeDesc &) noexcept = default;
};

class IrradianceVolumeLayout
{
  public:
    IrradianceVolumeLayout() = default;
    // kInvalidArgument : boîte vide ou à l'envers, espacement <= 0 ou non fini ; kOutOfRange : plus de kMaxIrradianceProbes sondes.
    static core::Result<IrradianceVolumeLayout> create(const IrradianceVolumeDesc &desc);

    const IrradianceVolumeDesc &desc() const noexcept { return desc_; }
    glm::uvec3 counts() const noexcept { return counts_; }
    std::uint32_t probeCount() const noexcept { return counts_.x * counts_.y * counts_.z; }
    glm::vec3 cellSize() const noexcept { return cell_; }
    float minCellSize() const noexcept { return std::min(cell_.x, std::min(cell_.y, cell_.z)); }
    // Indice = x + counts.x × (y + counts.y × z).
    std::uint32_t probeIndex(const glm::uvec3 &coords) const noexcept { return coords.x + counts_.x * (coords.y + counts_.y * coords.z); }
    glm::uvec3 probeCoords(std::uint32_t index) const noexcept;
    glm::vec3 probePosition(std::uint32_t index) const noexcept;
    bool contains(const glm::vec3 &position) const noexcept;
    // Poids de la grille au point : 1 dans la boîte, puis 0 à une demi-cellule (la plus petite) au-delà.
    float blendWeight(const glm::vec3 &position) const noexcept;
    // Distance maximale gardée dans les moments (un rayon qui ne touche rien la prend) : 1,5 × diagonale d'une cellule.
    float maxVisibilityDistance() const noexcept { return 1.5f * glm::length(cell_); }
    // Atlas de visibilité (texels) et coin de la tuile (bordure comprise) d'une sonde.
    glm::uvec2 visibilityAtlasSize() const noexcept;
    glm::uvec2 visibilityTileOrigin(std::uint32_t index) const noexcept;

    friend bool operator==(const IrradianceVolumeLayout &, const IrradianceVolumeLayout &) noexcept = default;

  private:
    IrradianceVolumeDesc desc_{};
    glm::uvec3 counts_{0};
    glm::vec3 cell_{0.0f};
};

// État d'une sonde (gardé dans le quatrième flottant de son premier coefficient sur le GPU).
inline constexpr float kProbeEmpty = 0.0f; // jamais capturée : ignorée
inline constexpr float kProbeValid = 1.0f;
inline constexpr float kProbeInside = -1.0f; // dans un objet (trop de faces arrière vues) : ignorée

// Contenu complet d'une grille : ce que la cuisson (L7) écrit et ce que `GiFeature::setVolumeData` envoie.
struct IrradianceVolumeData
{
    IrradianceVolumeLayout layout;
    std::vector<ShIrradiance> irradiance; // une par sonde
    std::vector<float> state;             // kProbeEmpty, kProbeValid, kProbeInside
    // Moments (distance moyenne, moyenne du carré), kGiVisibilityTexels² par sonde, ligne par ligne (texel (i, j) : direction
    // giOctDecode(((i, j) + 0,5) / kGiVisibilityTexels)).
    std::vector<glm::vec2> visibility;

    // Sondes vides, visibilité à la distance maximale (rien ne cache rien).
    static IrradianceVolumeData empty(const IrradianceVolumeLayout &layout);
    bool consistent() const noexcept;
    glm::vec2 moments(std::uint32_t probe, std::uint32_t i, std::uint32_t j) const noexcept
    {
        return visibility[(std::size_t{probe} * kGiVisibilityTexels + j) * kGiVisibilityTexels + i];
    }
};

// Poids de Chebyshev : 1 si la distance ne dépasse pas la moyenne, sinon variance / (variance + (d - moyenne)²), au cube (DDGI).
float chebyshevVisibility(const glm::vec2 &moments, float distance) noexcept;
// Moments lus comme le GPU (filtrage bilinéaire de l'atlas, bordure octaédrique comprise) dans la direction `direction`.
glm::vec2 sampleVisibility(const IrradianceVolumeData &data, std::uint32_t probe, const glm::vec3 &direction) noexcept;

struct VolumeSample
{
    glm::vec3 irradiance{0.0f}; // irradiance / π (une surface blanche la renvoie telle quelle)
    float weight = 0.0f;        // poids de la grille (0 : hors de la grille ou aucune sonde utilisable, repli)
};
// Irradiance au point `position` de normale `normal` (unitaire), vu dans la direction `toEye` (unitaire, vers l'observateur) :
// huit sondes de la cellule, pondérées par la position (trilinéaire), l'orientation (sonde derrière la surface) et la visibilité
// (Chebyshev), position décalée de `normalBias` le long de la normale et `viewBias` vers l'observateur (m). Référence CPU de
// giIrradiance (gi.glsl).
VolumeSample sampleIrradianceVolume(const IrradianceVolumeData &data, const glm::vec3 &position, const glm::vec3 &normal,
                                    const glm::vec3 &toEye, float normalBias, float viewBias) noexcept;

// ── M10 bis L12 : plusieurs grilles (A139 Q14 et Q15, réponses de l'auteur du 2026-12-11) ─────────────────────────────
// Jusqu'à kMaxGiVolumes volumes manuels (« Light Probe Group » d'Unity, « Irradiance Volume » de Blender) et kMaxGiCascades
// cascades qui suivent la caméra (« clipmap » / « cascades » de SDFGI de Godot, « scrolling volume » de DDGI) ; leurs sondes
// partagent le tampon et l'atlas de visibilité, kMaxIrradianceProbes au plus en tout.
inline constexpr std::uint32_t kMaxGiVolumes = 8;
inline constexpr std::uint32_t kMaxGiCascades = 4;
inline constexpr std::uint32_t kMaxGiGrids = kMaxGiVolumes + kMaxGiCascades;

// Ordre de lecture de plusieurs grilles (Q15) : la plus fine d'abord (plus petite cellule), à égalité l'ordre d'ajout (l'ordre de
// `minCellSizes`). Rend les indices de `minCellSizes` dans cet ordre (tri stable ; mêmes valeurs, même ordre sur toutes les
// machines).
std::vector<std::uint32_t> giGridPriority(std::span<const float> minCellSizes);

// Mélange d'une grille de plus dans le résultat des grilles plus prioritaires (`accumulated`, poids dans [0, 1]) : la suivante ne
// prend que la part laissée, `next.weight × (1 − accumulated.weight)`. La première grille lue (poids encore nul) est prise telle
// quelle, sans calcul : une seule grille donne exactement le résultat d'avant (L6). Le volume prioritaire couvre seul sa boîte
// (poids 1) ; son fondu d'une demi-cellule hors de la boîte se mélange à la grille suivante. Référence CPU de giIrradiance
// (gi.glsl), même ordre d'opérations.
void accumulateGridSample(VolumeSample &accumulated, const VolumeSample &next) noexcept;

// Irradiance au point lue dans plusieurs grilles (`volumes` dans l'ordre d'ajout ; ordre de lecture `giGridPriority`), décalages
// `normalBias` et `viewBias` en part de la plus petite cellule de chaque grille (comme GiSettings). Référence CPU de giIrradiance.
VolumeSample sampleIrradianceVolumes(std::span<const IrradianceVolumeData> volumes, const glm::vec3 &position, const glm::vec3 &normal,
                                     const glm::vec3 &toEye, float normalBias, float viewBias);

// Atlas de visibilité de `probeCount` sondes mises bout à bout (même règle que IrradianceVolumeLayout::visibilityAtlasSize ; la
// tuile de la sonde i est au même endroit, quel que soit le nombre de sondes).
glm::uvec2 giVisibilityAtlasSize(std::uint32_t probeCount) noexcept;

// Capture d'une sonde : six faces de `size` × `size` texels, rgb radiance, a distance à la sonde (0 : rien touché ; < 0 : face
// arrière, à cette distance).
struct ProbeCapture
{
    std::uint32_t size = 0;
    std::array<std::vector<glm::vec4>, kCaptureFaces> faces;
};
struct ProbeProjection
{
    ShIrradiance irradiance;
    std::array<glm::vec2, kGiVisibilityTexels * kGiVisibilityTexels> visibility{};
    float backfaceFraction = 0.0f; // part de l'angle solide vue sur des faces arrière
};
using SkyRadiance = std::function<glm::vec3(const glm::vec3 &direction)>;
// Projection d'une capture (référence CPU de gi_project.comp) : irradiance / π (texels pondérés par leur angle solide, ciel `sky`
// là où rien n'est touché, noir sur les faces arrière), moments pondérés par max(0, cos)^`sharpness` × angle solide, distances
// bornées à `maxDistance`.
ProbeProjection projectProbeCapture(const ProbeCapture &capture, const SkyRadiance &sky, float maxDistance, float sharpness = 50.0f);
// Mélange temporel : nouvelle valeur = mix(projection, ancienne, `hysteresis`), sans hystérésis pour une sonde jamais capturée ;
// état : kProbeInside si plus d'un quart de faces arrière, sinon kProbeValid.
void blendProbe(IrradianceVolumeData &data, std::uint32_t probe, const ProbeProjection &projection, float hysteresis) noexcept;

// Atlas de visibilité tel que le GPU le lit : RGBA16F, tuiles de kGiVisibilityTile texels avec bordure octaédrique (rg : moments).
std::vector<std::uint16_t> visibilityAtlasTexels(const IrradianceVolumeData &data);
// Inverse (lecture du GPU) : intérieur des tuiles. kInvalidArgument si la taille ne correspond pas à `layout`.
core::Result<std::vector<glm::vec2>> visibilityFromAtlas(const IrradianceVolumeLayout &layout, std::span<const std::uint16_t> texels);
// Coordonnée intérieure (0 à 7) d'un texel de tuile avec bordure (0 à 9) : la bordure recopie le texel voisin par l'arête repliée
// de la carte octaédrique (comme DDGI). Même règle dans gi_project.comp.
glm::uvec2 visibilityBorderSource(const glm::uvec2 &tileTexel) noexcept;

// Format binaire « OGIV » version 1 (petit-boutiste) : en-tête, boîte et espacement, puis par sonde état, 9 coefficients RGB et
// 64 moments (flottants 32 bits). Le décodage refait la grille depuis la boîte (règle 9) et refuse un fichier incohérent (kParse).
std::vector<std::byte> encodeIrradianceVolume(const IrradianceVolumeData &data);
core::Result<IrradianceVolumeData> decodeIrradianceVolume(std::span<const std::byte> bytes);
core::Result<> saveIrradianceVolume(const std::filesystem::path &path, const IrradianceVolumeData &data);
core::Result<IrradianceVolumeData> loadIrradianceVolume(const std::filesystem::path &path);

// ── Sondes de reflet ───────────────────────────────────────────────────────────────────────────────────────────────
struct ReflectionProbeDesc
{
    glm::vec3 position{0.0f}; // point de capture (monde)
    glm::vec3 boxMin{-5.0f};  // boîte d'influence et de parallaxe (monde), contient `position`
    glm::vec3 boxMax{5.0f};
    float blendDistance = 0.5f; // fondu vers le repli près des faces de la boîte (m)
    friend bool operator==(const ReflectionProbeDesc &, const ReflectionProbeDesc &) noexcept = default;
};
// kInvalidArgument : boîte vide, point hors de la boîte, fondu négatif ou valeur non finie.
core::Result<> validateReflectionProbe(const ReflectionProbeDesc &desc);
// Poids au point : 1 dans la boîte à plus de `blendDistance` des faces, 0 dehors (référence de giReflection).
float reflectionProbeWeight(const ReflectionProbeDesc &desc, const glm::vec3 &position) noexcept;
// Correction de parallaxe : direction, vue depuis le point de capture, du point où le rayon (position, direction) sort de la boîte.
glm::vec3 boxProjectedDirection(const ReflectionProbeDesc &desc, const glm::vec3 &position, const glm::vec3 &direction) noexcept;

// Contenu d'une sonde de reflet : niveaux octaédriques préfiltrés, RGBA16F (4 demi-flottants par texel), niveau i de côté
// max(size >> i, 1).
struct ReflectionProbeData
{
    ReflectionProbeDesc desc;
    std::uint32_t size = 0;
    std::uint32_t mipLevels = 0;
    std::vector<std::vector<std::uint16_t>> levels;
    bool consistent() const noexcept;
};
// Format binaire « OGIR » version 1 : description, taille, niveaux.
std::vector<std::byte> encodeReflectionProbe(const ReflectionProbeData &data);
core::Result<ReflectionProbeData> decodeReflectionProbe(std::span<const std::byte> bytes);
core::Result<> saveReflectionProbe(const std::filesystem::path &path, const ReflectionProbeData &data);
core::Result<ReflectionProbeData> loadReflectionProbe(const std::filesystem::path &path);

} // namespace orosmo::renderer
