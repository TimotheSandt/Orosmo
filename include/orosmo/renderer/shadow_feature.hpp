// REN-06 à REN-08 : plugin d'ombres (RenderFeature). Ajoute au graphe de l'image, AVANT la passe « scene » (addSceneInput), les
// passes qui tiennent à jour un atlas d'ombres persistant : cascades de la première lumière directionnelle ombrée (REN-07) et une
// vue par projecteur ombré (REN-08), six vues (faces d'un cube) par lumière ponctuelle ombrée ou projecteur de plus de 85 degrés
// (REN-09), tuiles allouées par priorité dans l'atlas, budget de mises à jour par image, mises à jour des
// cascades lointaines amorties, fondu à distance, et CACHE : en mode Cached, la géométrie fixe d'une vue est dessinée une fois dans
// un atlas de cache, puis recopiée sous les casters mobiles seulement quand quelque chose a bougé dans la vue ; rien n'est redessiné
// quand rien ne bouge. Les casters sont des maillages (Mesh), les objets instanciés d'un ObjectSet (culling par vue d'ombre,
// un drawIndexed instancié par lot) ou les éléments d'une source dessinés par elle (M10 L8c, shadow_caster_source.hpp : foules). Les
// matériaux récepteurs lisent l'atlas par le groupe 1 (bindings 6 à 8) avec `shaders/rhi/shadow_receiver.glsl` (mesh.frag compilé avec
// OROSMO_SHADOWS). Ni le graphe, ni SceneRenderer, ni les backends ne changent pour ce plugin.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/bind_group_cache.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/culling.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/instance_batch.hpp"
#include "orosmo/renderer/light.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/object_set.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/renderer/render_feature.hpp"
#include "orosmo/renderer/shadow_caster_source.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/shadows.hpp"
#include "orosmo/renderer/state_order.hpp"
#include "orosmo/renderer/transparent_shadow.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

class Mesh;
class ObjectSet;
class InstanceRenderer;

inline constexpr std::uint32_t kMaxShadowCascades = 4;
inline constexpr std::uint32_t kMaxSpotShadows = 8;
// REN-09 : lumières ponctuelles (et projecteurs larges) ombrées au plus, six faces chacune.
inline constexpr std::uint32_t kMaxPointShadows = 4;
inline constexpr std::uint32_t kMaxPointShadowFaces = kMaxPointShadows * kPointShadowFaces;
// Ombres dédiées lues par le récepteur au plus (toutes lumières) : borne du bloc uniforme (16 Ko garantis) ; la place de l'atlas
// est atteinte avant.
inline constexpr std::uint32_t kMaxDedicatedShadows = 128;
// Liaisons du groupe 1 (matériau) lues par shadow_receiver.glsl : l'atlas avec l'échantillonneur de comparaison (6), le bloc des
// ombres (7) et, M10 L4b, le même atlas sans comparaison, au plus proche (8 : profondeur des bloqueurs de la pénombre variable).
inline constexpr std::uint32_t kShadowAtlasBinding = 6;
inline constexpr std::uint32_t kShadowDataBinding = 7;
inline constexpr std::uint32_t kShadowDepthBinding = 8;
// M10 bis L11 : liaison du groupe 0 de l'image (`RenderGraphBuilder::addFrameBinding`) qui porte la profondeur de la scène de l'image
// précédente, lue par les ombres de contact (variante OROSMO_CONTACT_SHADOWS des récepteurs, `ShadowFeature::shaderDefines`).
inline constexpr std::uint32_t kContactDepthBinding = 15;
// G1450 : liaison du groupe 0 du masque des ombres de contact calculées avant la scène (variante OROSMO_CONTACT_MASK), et côté (pixels) des
// carrés que son calcul saute d'un coup (OROSMO_CONTACT_TILE, shaders/rhi/contact_common.glsl).
inline constexpr std::uint32_t kContactMaskBinding = 14;
inline constexpr std::uint32_t kContactTile = 16;

// Une tuile de plus lue par le récepteur : images des casters mobiles (deux résolutions) et ombres dédiées.
struct alignas(16) ShadowTileData
{
    glm::mat4 matrix{1.0f}; // repère des shaders -> atlas (projecteur : clip, à diviser par w)
    glm::vec4 rect{0.0f};   // u0, v0, u1, v1
    glm::vec4 params{0.0f}; // orthographique : texel (m), 1 / profondeur (m), dessinée ; projecteur : texel à 1 m, proche,
                            // lointain, dessinée ; ombre dédiée d'une lumière locale (M10 L8) : texel à 1 m, proche, lointain,
                            // index de la lumière
};

// Vues d'ombre publiées de l'image, par lumière (ShadowFeature::gpuData). packShadowReceiver en fait le bloc envoyé au GPU.
struct alignas(16) ShadowGpuData
{
    glm::mat4 cascadeMatrix[kMaxShadowCascades];    // repère des shaders -> (u, v, profondeur) de l'atlas
    glm::vec4 cascadeRect[kMaxShadowCascades];      // u0, v0, u1, v1
    glm::vec4 cascadeParams[kMaxShadowCascades];    // texel (m), 1 / profondeur couverte (m), dessinée (0/1), 0
    glm::vec4 directional{-1.0f, 0.0f, 0.0f, 0.0f}; // index de la lumière (-1 : aucune), cascades, début et fin du fondu (m)
    glm::vec4 filter{0.0f};                         // rayon PCF, biais constant, biais de pente, décalage normal (texels)
    glm::vec4 atlas{0.0f};                          // 1 / taille, taille, projecteurs, ombres dédiées
    glm::mat4 spotMatrix[kMaxSpotShadows];          // repère des shaders -> clip (u, v après division par w)
    glm::vec4 spotRect[kMaxSpotShadows];
    glm::vec4 spotParams[kMaxSpotShadows];            // index de la lumière, proche, lointain, texel à 1 m
    glm::vec4 spotPosition[kMaxSpotShadows];          // position (repère des shaders), début du fondu
    glm::vec4 spotDirection[kMaxSpotShadows];         // direction, fin du fondu
    ShadowTileData cascadeMoving[kMaxShadowCascades]; // casters mobiles d'une lumière à deux résolutions (params.z : 0 sans)
    ShadowTileData spotMoving[kMaxSpotShadows];       // idem pour les projecteurs, même rang (params.w : 0 sans)
    // REN-09 : ombres omnidirectionnelles (ponctuelles, projecteurs de plus de 85 degrés). Face f de la lumière p : rang p × 6 + f.
    glm::vec4 points{0.0f};                          // x : lumières ombrées ; y : ombres dédiées des lumières locales (M10 L8) ; z, w : 0
    glm::vec4 pointPosition[kMaxPointShadows];       // position (repère des shaders), début du fondu
    glm::vec4 pointParams[kMaxPointShadows];         // index de la lumière, proche, lointain, fin du fondu
    glm::vec4 pointFaceRect[kMaxPointShadowFaces];   // u0, v0, u1, v1
    glm::vec4 pointFaceParams[kMaxPointShadowFaces]; // tangente du demi-angle, texel à 1 m, dessinée (0/1), rayon de la source (m, PCSS)
    // M10 L4 : pénombre variable (PCSS). x : échantillons du filtre (0 : éteinte, PCF ordinaire), y : échantillons de la recherche des
    // bloqueurs, z : rayon maximal du noyau (texels de l'atlas), w : 1 si le disque d'échantillons tourne par pixel.
    glm::vec4 soft{0.0f};
    glm::vec4 softSun{0.0f};                   // x : tangente du rayon apparent du soleil ; y, z, w : 0
    glm::vec4 spotSource[kMaxSpotShadows / 4]; // rayon de la source (m) du projecteur s : spotSource[s / 4][s % 4]
    // M10 bis L11 : ombres de contact (directionnelle ombrée). Repère des shaders de cette image -> clip de l'image précédente (dont la
    // profondeur est relue, liaison kContactDepthBinding du groupe 0).
    glm::mat4 contactMatrix{1.0f};
    glm::vec4 contact{0.0f};      // x : longueur de la marche (m), y : pas, z : épaisseur (m), w : 1 si la profondeur relue est valide
    glm::vec4 contactDepth{0.0f}; // profondeur reverse-Z -> distance : x : A = P[2][2], y : B = P[3][2], z : 1 si orthographique, w :
                                  // taille d'un pixel (à 1 m en perspective)
    // Ombres dédiées : d'abord celles de la directionnelle (atlas.w, orthographiques), puis celles des projecteurs et des ponctuelles
    // (points.y, perspectives depuis la lumière, M10 L8) ; seules les premières sont envoyées.
    ShadowTileData dedicated[kMaxDedicatedShadows];
};
// G1316 : bloc std140 lu par shaders/rhi/shadow_receiver.glsl (même ordre, mêmes tailles). Toutes les vues ont la même forme : le
// récepteur n'a qu'une boucle et qu'un filtre.
struct alignas(16) ShadowReceiverView
{
    glm::vec4 u{0.0f};     // produit avec (position, 1) : u × w ; w : 1 en orthographique, distance le long de l'axe en perspective
    glm::vec4 v{0.0f};     // v × w
    glm::vec4 depth{0.0f}; // orthographique : profondeur de l'atlas ; perspective : distance le long de l'axe (m)
    glm::vec4 tile{0.0f};  // centre (uv), demi-côté (uv), pénombre (texels par unité de profondeur de l'atlas ; 0 : PCF)
    // Texel (m ; à 1 m en perspective ; 0 : vue pas dessinée), largeur du fondu (uv), puis a, b : profondeur de l'atlas = a − b / distance
    // (perspective) ; orthographique : 0, 1 / profondeur couverte.
    glm::vec4 params{0.0f};
};
struct alignas(16) ShadowReceiverLight
{
    glm::vec4 position{0.0f}; // repère des shaders ; w : première vue (omnidirectionnelle : première des six `faces`)
    // Directionnelle : axe des ombres dédiées ; projecteur : direction ; omnidirectionnelle : rayon de la source (m), texel des faces à 1
    // m, 0. w : vues ordinaires (cascades puis casters mobiles ; projecteur puis mobiles ; une face).
    glm::vec4 axis{0.0f};
    glm::vec4 range{0.0f};     // fondu selon la distance à la caméra (début, fin, m), plans proche et lointain (m)
    glm::vec4 dedicated{0.0f}; // première ombre dédiée, leur nombre, vues du premier groupe (cascades), 1 si omnidirectionnelle (six faces)
    // Volume qui contient toutes ses ombres dédiées (un point dehors n'en lit aucune). Directionnelle : cylindre d'axe `axis`, centre et
    // rayon² ; lumière locale : cône depuis la lumière, axe et cos² du demi-angle (négatif : pas de borne).
    glm::vec4 bound{0.0f};
};
// Rangs de `lights` : la directionnelle, les projecteurs, les omnidirectionnelles.
inline constexpr std::uint32_t kShadowReceiverLights = 1 + kMaxSpotShadows + kMaxPointShadows;
// Disque de Vogel (vogelDiskSample) de la recherche et du filtre du PCSS, deux échantillons par vec4.
inline constexpr std::uint32_t kShadowDiskSearch = 16;
inline constexpr std::uint32_t kShadowDiskFilter = 32;
inline constexpr std::uint32_t kShadowReceiverOrdinaryViews = 2 * (kMaxShadowCascades + kMaxSpotShadows);
struct alignas(16) ShadowReceiverData
{
    glm::vec4 filter{0.0f}; // ShadowGpuData::filter
    glm::vec4 atlas{0.0f};  // 1 / taille, taille, rangs de `lights` utilisés
    glm::vec4 soft{0.0f};   // ShadowGpuData::soft
    glm::vec4 owners[4];    // index de la lumière de chaque rang (-1 : aucune)
    glm::mat4 contactMatrix{1.0f};
    glm::vec4 contact{0.0f};
    glm::vec4 contactDepth{0.0f};
    glm::vec4 faces[kMaxPointShadowFaces]{}; // faces de cube : centre (uv), demi-côté (uv ; 0 : pas dessinée), texel à 1 m (m)
    glm::vec4 disk[kShadowDiskSearch + kShadowDiskFilter]{};
    ShadowReceiverLight lights[kShadowReceiverLights];
    ShadowReceiverView views[kShadowReceiverOrdinaryViews + kMaxDedicatedShadows]; // seules les premières sont envoyées
};
static_assert(std::is_standard_layout_v<ShadowReceiverData> && std::is_trivially_copyable_v<ShadowReceiverData>);
static_assert(sizeof(ShadowReceiverView) == 80 && sizeof(ShadowReceiverLight) == 80);
static_assert(offsetof(ShadowReceiverData, owners) == 48 && offsetof(ShadowReceiverData, contactMatrix) == 112 &&
              offsetof(ShadowReceiverData, contact) == 176 && offsetof(ShadowReceiverData, faces) == 208);
static_assert(offsetof(ShadowReceiverData, disk) == 592 && offsetof(ShadowReceiverData, lights) == 1360 &&
              offsetof(ShadowReceiverData, views) == 2400 && sizeof(ShadowReceiverData) <= 16384);

// Écrit `out` depuis les vues publiées ; rend le nombre de vues écrites (`ShadowReceiverData::views`, les autres sont inchangées).
std::uint32_t packShadowReceiver(const ShadowGpuData &data, ShadowReceiverData &out) noexcept;

struct ShadowSettings
{
    std::uint32_t atlasSize = 4096; // côté de l'atlas (puissance de deux) ; le cache a la même taille
    std::uint32_t minTileSize = 64;
    std::uint32_t cascadeCount = 4; // 1 à kMaxShadowCascades
    std::uint32_t cascadeResolution = 1024;
    float maxDistance = 80.0f;    // portée des ombres directionnelles depuis la caméra (m)
    float splitLambda = 0.75f;    // cascadeSplits
    float fadeFraction = 0.1f;    // fondu sur la dernière fraction de maxDistance
    float depthExtension = 60.0f; // casters vers la lumière hors de la sphère d'une cascade (m)
    // Amortissement : une cascade n'est mise à jour qu'une image sur N (N = 1 : à chaque image où elle doit l'être).
    std::array<std::uint32_t, kMaxShadowCascades> cascadeUpdateInterval{1, 1, 2, 4};
    std::uint32_t maxViewUpdatesPerFrame = 8; // budget : vues (tuiles) redessinées au plus par image, par priorité
    int pcfRadius = 1;                        // PCF (2r + 1)^2
    float constantBias = 1.0f;                // en texels de la vue
    float slopeBias = 1.5f;                   // en texels, × tan(angle)
    float normalOffset = 1.0f;                // décalage du récepteur le long de la normale, en texels
    std::uint32_t spotResolution = 1024;      // résolution d'un projecteur proche (divisée par deux à chaque doublement de distance)
    std::uint32_t maxSpotShadows = kMaxSpotShadows;
    // REN-09 : côté d'une face d'une ombre omnidirectionnelle proche (six par lumière ; divisé par deux à chaque doublement de
    // distance, comme un projecteur) ; lumières ponctuelles (et projecteurs de plus de 85 degrés) ombrées au plus, les plus
    // prioritaires puis les plus proches.
    std::uint32_t pointResolution = 512;
    std::uint32_t maxPointShadows = kMaxPointShadows;
    // Côté d'une ombre dédiée (setCasterDedicated), par lumière ; jamais réduit : sans place, ombre ordinaire.
    std::uint32_t dedicatedResolution = 1024;
    // M10 L4 (REN-09) : pénombre variable (PCSS). Éteinte par défaut (le PCF de `pcfRadius` reste, image inchangée). Allumée : le bord
    // d'une ombre s'élargit avec la distance entre le bloqueur et le récepteur et avec la taille de la source
    // (`LightShadowParams::sourceRadius`, `sourceAngle`), pour toutes les vues (cascades, ombres dédiées, projecteurs, faces de cube,
    // lumières de surface). Recherche des bloqueurs (`softSearchSamples` + 1 lectures de profondeur, M10 L4b : profondeur moyenne des
    // bloqueurs), puis filtre de `softSamples` échantillons d'un disque de Vogel de rayon la pénombre, au moins `pcfRadius`, au plus
    // `softMaxRadius` texels.
    bool softShadows = false;
    std::uint32_t softSamples = 16;      // 4 à 64, arrondi au pair au-dessus
    std::uint32_t softSearchSamples = 8; // 4 à 32, arrondi au pair au-dessus
    float softMaxRadius = 8.0f;          // texels de l'atlas, 1 à 32 ; élargit la bande de garde des faces de cube (pointShadowGuardTexels)
    bool softRotate = true;              // disque tourné par pixel (bruit fin, lissé par le TAA) ; faux : même motif partout

    // M10 bis L11 (REN-08) : fondu entre cascades (cascade blending). Largeur de la zone de transition au bord de la tuile d'une
    // cascade, en fraction de son demi-côté, 0 à 0,5 (0 : éteint, image inchangée ; 0,1 : le dernier dixième). Dans la zone, la
    // visibilité passe progressivement à celle de la cascade suivante qui contient le point (éclairé s'il n'y en a pas) : plus de
    // couture où la résolution change. PCF, PCSS et image des casters mobiles (deux résolutions) compris ; les ombres dédiées n'ont
    // pas de cascades. Coût : deux lectures de l'ombre dans la zone.
    float cascadeBlend = 0.0f;
    // M10 bis L11 (G156) : cellule du cache des cascades (texels de la cascade, 0 à 256). Lumière en mode Cached : la géométrie fixe
    // d'une cascade n'est redessinée que si la caméra emmène la vue à plus de `cascadeCacheTexels` texels de celle du cache (ou si
    // la géométrie fixe change) ; en deçà, le cache est recopié décalé d'un nombre entier de texels et seules les bandes qui entrent
    // dans la vue sont dessinées. 0 : redessinée dès que la vue bouge d'un texel (comportement d'avant M10 bis L11). Limites : G1145.
    std::uint32_t cascadeCacheTexels = 32;
    // M10 bis L11 (REN-08) : ombres de contact (screen-space contact shadows) de la directionnelle ombrée. Éteintes par défaut
    // (image inchangée). Allumées : courte marche de `contactSteps` pas sur `contactLength` m vers la lumière dans la profondeur de la
    // scène de l'image PRÉCÉDENTE (exige `SceneRenderer::setDepthAsTextureEnabled(true)`, G1147), un pas est caché si la profondeur lue
    // est devant lui de moins de `contactThickness` m. Les programmes récepteurs reçoivent OROSMO_CONTACT_SHADOWS (shaderDefines).
    bool contactShadows = false;
    float contactLength = 0.25f;     // m, 0,01 à 10
    std::uint32_t contactSteps = 12; // 2 à 64
    float contactThickness = 0.15f;  // m, 0,001 à 10

    // G1312 : ombres calculées pour un pixel sur quatre avant la scène, puis agrandies en suivant les surfaces (calcul entier aux bords
    // des objets, pour les transparents, et au-delà de quatre lumières ombrées). Trois à quatre fois moins cher ; les pénombres ont
    // un grain un peu plus gros, les détails d'ombre d'un pixel s'adoucissent. Les ombres de contact restent par pixel. Demande le
    // compute ; la pré-passe de profondeur tourne alors toujours (half_lighting.hpp).
    bool halfResolution = false;

    // G1317 : une vue d'une lumière en mode Dynamic n'est pas redessinée quand rien n'y a changé (sa matrice, ses casters, leurs sommets :
    // mêmes empreintes que le mode Cached). Même image. Faux : le mode Dynamic redessine à chaque mise à jour, pour des casters dont le
    // contenu change sans que le renderer le sache (tampon écrit par un shader, sans `setCasterRevision`).
    bool keepUnchangedViews = false;

    // M10 L6b : comparaison exacte (flottants compris), pour ne compter que les vrais changements (`lightingRevision`).
    friend bool operator==(const ShadowSettings &, const ShadowSettings &) noexcept = default;
};

// M10 L4 : tailles de source par défaut (réglage négatif) : diamètre apparent du soleil (degrés, celui d'Unreal), rayon d'une lampe
// ponctuelle ou d'un projecteur (m). Une lumière de surface prend sa vraie taille.
inline constexpr float kDefaultSourceAngleDegrees = 0.5357f;
inline constexpr float kDefaultSourceRadius = 0.1f;
// Rayon de la source vu par le PCSS : tangente du demi-angle apparent pour une directionnelle (`sourceAngle`, degrés), rayon (m)
// sinon (`sourceRadius`) ; négatif : la taille par défaut (ci-dessus) ou celle de la lumière de surface (disque de même aire pour un
// rectangle). 0 : ombre nette.
float pcssSourceRadius(const Light &light, float sourceRadius, float sourceAngle) noexcept;

// Réglages d'une lumière (par index dans le LightManager).
struct LightShadowParams
{
    int priority = 0;                // plus grand : servi d'abord (atlas et budget)
    std::uint32_t maxResolution = 0; // 0 : résolution par défaut (cascadeResolution, spotResolution ou pointResolution, par face)
    float spotNear = 0.1f;           // projecteur et ponctuelle : plans proche et lointain (m)
    float spotRange = 30.0f;
    float fadeStart = 40.0f; // projecteur et ponctuelle : fondu de l'ombre selon la distance caméra-lumière (m)
    float fadeEnd = 50.0f;   // au-delà : aucune vue (statut kFaded)
    // Deux résolutions : la géométrie fixe dans une image gardée (maxResolution), les casters mobiles redessinés à chaque mise à jour
    // dans une seconde (movingResolution, 0 : défaut). Les tailles sont réduites (les plus grandes, les plus loin d'abord) pour que
    // toutes les vues tiennent dans l'atlas. Sans effet sur une ombre omnidirectionnelle (une seule image par face, G922).
    bool splitMoving = false;
    std::uint32_t movingResolution = 0;
    // M10 L4 : taille de la source pour la pénombre (PCSS, `ShadowSettings::softShadows`), noms d'Unreal. `sourceRadius` : rayon (m)
    // d'une ponctuelle, d'un projecteur ou d'une lumière de surface ; `sourceAngle` : diamètre apparent (degrés) d'une directionnelle.
    // Négatif : par défaut (pcssSourceRadius) ; 0 : ombre nette.
    float sourceRadius = -1.0f;
    float sourceAngle = -1.0f;

    // M10 L6b : comparaison exacte (flottants compris), pour ne compter que les vrais changements (`lightingRevision`).
    friend bool operator==(const LightShadowParams &, const LightShadowParams &) noexcept = default;
};

// Compteurs de la dernière image (outils de debug, mesures du cache).
struct ShadowStats
{
    std::uint32_t views = 0;          // vues voulues (tuiles demandées)
    std::uint32_t viewsUpdated = 0;   // vues redessinées cette image (toute action de dessin)
    std::uint32_t staticRedraws = 0;  // vues dont la géométrie fixe a été redessinée dans le cache
    std::uint32_t movableRedraws = 0; // vues dont les casters mobiles ont été redessinés par-dessus le cache
    std::uint32_t fullRedraws = 0;    // vues en mode Dynamic redessinées entièrement
    std::uint32_t cacheCopies = 0;    // tuiles recopiées depuis le cache
    std::uint32_t cacheHits = 0;      // vues valides gardées telles quelles (rien n'a bougé)
    std::uint32_t deferred = 0;       // vues à mettre à jour reportées (budget ou amortissement)
    std::uint32_t dropped = 0;        // vues sans tuile (atlas plein)
    std::uint32_t renderPasses = 0;   // passes de rendu GPU enregistrées (0 à 2)
    std::uint32_t drawCalls = 0;
    std::uint32_t casterInstances = 0;
    std::uint32_t uploadedInstances = 0;  // instances envoyées au GPU cette image (seulement celles des dessins retenus)
    std::uint32_t mobilityViolations = 0; // lumières Static/Stationary déplacées (cumul depuis la création)
    std::uint32_t dedicatedViews = 0;     // ombres dédiées servies (une par objet et par lumière)
    std::uint32_t dedicatedDropped = 0;   // ombres dédiées sans place : leurs casters restent dans les vues ordinaires de la lumière
    std::uint32_t dedicatedUpdated = 0;   // M10 L8 (G622) : ombres dédiées redessinées cette image (comprises dans `viewsUpdated`)
    std::uint32_t shrunkViews = 0;        // M10 L8 (G623) : vues dont la tuile est plus petite que la taille demandée (atlas trop petit)
    std::uint32_t pointFaces = 0;         // REN-09 : faces d'ombres omnidirectionnelles demandées (comprises dans `views`)
    // M10 bis L11 (G156) : cascades dont le cache a été recopié décalé (vue bougée dans sa cellule, géométrie fixe non redessinée) et
    // celles dont les bandes entrantes ont été dessinées.
    std::uint32_t cacheShifts = 0;
    std::uint32_t stripRedraws = 0;
    bool contactShadows = false; // M10 bis L11 : ombres de contact actives pour cette image (profondeur précédente lisible)
};

class ShadowFeature : public RenderFeature
{
  public:
    static constexpr const char *kHalfPass = "shadow.half";                  // G1312
    static constexpr const char *kContactTilesPass = "shadow.contact.tiles"; // G1450
    static constexpr const char *kContactReachPass = "shadow.contact.reach";
    static constexpr const char *kContactPass = "shadow.contact";
    using CasterId = std::uint32_t;

    // `shaderDirectory` : shaders/rhi (shadow_*.vert/frag, mesh.vert/frag pour les variantes réceptrices).
    static core::Result<std::unique_ptr<ShadowFeature>> create(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines,
                                                               const std::filesystem::path &shaderDirectory,
                                                               const ShadowSettings &settings = {});
    // A75.4 : même fabrique depuis un `RenderContext`.
    static core::Result<std::unique_ptr<ShadowFeature>> create(const RenderContext &context, const ShadowSettings &settings = {})
    {
        return create(context.device(), context.library(), context.pipelines(), context.shaderDirectory(), settings);
    }
    ~ShadowFeature() override;
    ShadowFeature(const ShadowFeature &) = delete;
    ShadowFeature &operator=(const ShadowFeature &) = delete;

    std::string name() const override { return "shadows"; }
    bool drawsRealtimeShadows() const noexcept override { return true; }
    bool leavesSceneColor() const noexcept override { return true; }
    void observePrepass(const PrepassContent &content) noexcept override;
    core::Result<> prepare(const FrameData &frame) override;
    core::Result<> declarePasses(RenderGraphBuilder &builder) override;
    std::uint32_t halfLightingTiles() const noexcept override; // G1312
    core::Result<> declareHalfLighting(RenderGraphBuilder &builder, const HalfLightingTargets &targets) override;
    void frameEnded() noexcept override;
    // A61 C : atlas, cache et passes que le plan de l'image demande (cache statique, copies, atlas) ; un cache d'ombres stable
    // garde le graphe, une vue à redessiner ou à recopier le reconstruit.
    std::optional<std::uint64_t> passSignature() const override;
    // M10 L6b : change quand `setSettings` ou `setLightParams` change vraiment une valeur (comparaison exacte, après les bornes de
    // `setSettings`) ; réappliquer les mêmes réglages à chaque image le laisse tel quel (les captures de l'éclairage global lisent les
    // ombres : un compteur qui avance réveille les sondes).
    std::uint64_t lightingRevision() const noexcept override { return revision_; }
    // M10 bis L11 : OROSMO_CONTACT_SHADOWS quand `ShadowSettings::contactShadows` est allumé (les récepteurs lisent la profondeur de
    // l'image précédente, liaison kContactDepthBinding du groupe 0) ; rien sinon (programmes inchangés).
    std::vector<Define> shaderDefines() const override;

    // Lumières lues à chaque image (mobilité, mode, position, direction) ; non possédé.
    void setLights(const LightManager *lights) noexcept { lights_ = lights; }
    void setLightParams(std::size_t lightIndex, const LightShadowParams &params);
    // Réglages actuels de cette lumière (valeurs par défaut s'il n'y en a pas).
    LightShadowParams lightParams(std::size_t lightIndex) const { return paramsFor(lightIndex); }
    // Change les réglages ; un changement de taille d'atlas recrée les atlas (le groupe récepteur change : relire receiverGroup).
    core::Result<> setSettings(const ShadowSettings &settings);
    const ShadowSettings &settings() const noexcept { return settings_; }

    // Casters (non possédés : ils doivent vivre jusqu'à leur retrait ou au dernier endFrame). `localBounds` : boîte du maillage
    // (culling par vue) ; invalide : celle que le maillage connaît à chaque image (`Mesh::vertexBounds`, G1480), sinon toujours dessiné. Un
    // maillage avec ses propres données d'instance est refusé (kUnsupported).
    core::Result<CasterId> addMeshCaster(const Mesh &mesh, const Aabb &localBounds, CasterMobility mobility);
    // Tous les objets de `objects` (culling et LOD par vue d'ombre ; LOD choisi depuis la caméra), maillages de `meshes`.
    CasterId addObjectCasters(ObjectSet &objects, const InstanceRenderer &meshes, CasterMobility mobility);
    // M10 L8c (G199, G940) : casters dessinés par `source` (non possédée : elle doit vivre jusqu'au retrait du caster ou au dernier
    // endFrame), ex. une foule skinnée qui lit ses palettes (`anim::CrowdRenderer`). Ses éléments (`setSourceItems`) sont rejetés par vue
    // d'ombre comme des maillages, entrent dans les empreintes du cache par leur révision, et ont leur ombre dédiée par leur groupe ;
    // la source dessine ceux d'une vue en un appel (instancié). Sans élément : rien n'est dessiné.
    CasterId addSourceCaster(ShadowCasterSource &source, CasterMobility mobility);
    // Éléments de l'image (copiés ; à redonner quand ils changent). kNotFound (caster inconnu ou pas une source), kInvalidArgument (groupe
    // non nul et sphère vide ou non finie).
    core::Result<> setSourceItems(CasterId id, std::span<const ShadowSourceItem> items);
    void removeCaster(CasterId id);
    // API-26 (préchauffage) : construit d'avance les pipelines qui dessinent `mesh` dans les vues d'ombre (seul et instancié) : son
    // premier caster ne crée plus rien. Sans effet sur les casters inscrits.
    core::Result<> prepareCasterPipelines(const Mesh &mesh);
    // Place de CE caster, à la place de celle du maillage : un maillage partagé par plusieurs nœuds projette depuis chacun
    // (un caster par place). Casters de maillage seulement. kNotFound.
    core::Result<> setCasterPlacement(CasterId id, const glm::mat4 &model);
    // Ombre dédiée : les casters d'un même `group` (non nul ; 0 : ordinaire) sont dessinés, pour CHAQUE lumière ombrée qui les
    // atteint, dans une vue à eux cadrée sur la sphère (monde ; plusieurs casters : sphères réunies) au lieu des vues ordinaires de
    // cette lumière : orthographique pour la directionnelle, perspective depuis la lumière pour un projecteur ou une ponctuelle
    // (M10 L8, G620 ; lumière dans la sphère : ombre ordinaire). Sans place dans l'atlas, une ombre dédiée prend la tuile d'une plus
    // lointaine, sinon : ombre ordinaire (quand un objet perd sa tuile, les vues de la lumière sont redessinées la même image, hors
    // amortissement et budget). À redonner quand l'objet bouge. Une vue dédiée est gardée tant que ses casters (matrice, révision,
    // transparence), la lumière et le cadre ne changent pas ; ses mises à jour suivantes entrent dans le budget (G622). Casters d'un
    // ObjectSet : kUnsupported (setObjectDedicated).
    core::Result<> setCasterDedicated(CasterId id, std::uint64_t group, const glm::vec3 &center, float radius);
    // M10 L8 (G620) : ombre dédiée d'UN objet d'un ObjectSet inscrit par addObjectCasters (même sens que setCasterDedicated) : il
    // est dessiné seul (niveau de détail 0) dans ses vues dédiées et retiré des vues ordinaires des lumières qui les ont. `group` 0 :
    // ordinaire de nouveau. kNotFound (caster ou objet inconnu), kInvalidArgument (caster de maillage, sphère vide ou non finie).
    core::Result<> setObjectDedicated(CasterId id, ObjectId object, std::uint64_t group, const glm::vec3 &center, float radius);
    // M10 L8 (G622) : révision du contenu d'un caster maillage dont les sommets changent sans que sa matrice change (skinning) :
    // une autre valeur redessine les vues qui le contiennent (cache compris). kNotFound.
    core::Result<> setCasterRevision(CasterId id, std::uint64_t revision);
    // REN-39 : mode d'ombre d'un caster maillage transparent (défaut : kFull, ombre pleine). kNone : plus dessiné ; kMasked / kDithered :
    // `alpha` et `cutoff` sont lus à chaque image, et leur changement invalide la vue (cache compris) de ce caster. Casters d'un ObjectSet
    // : kUnsupported (ombre pleine).
    core::Result<> setCasterTransparency(CasterId id, const TransparentShadow &shadow);
    // Oublie tout le contenu (cache compris) : tout sera redessiné.
    void invalidate() noexcept;

    // Groupe 1 des matériaux récepteurs qui n'ont pas d'autre texture (atlas + bloc) ; changé par setSettings.
    rhi::BindGroupHandle receiverGroup() const noexcept { return receiverGroup_; }
    // Ajoute les trois liaisons des ombres (6, 7 et 8) au groupe 1 d'un matériau qui a ses propres textures.
    void appendReceiverBindings(rhi::BindGroupDesc &desc) const;
    // Programmes récepteurs : mesh.vert + mesh.frag (ou mesh_instanced.vert + mesh.frag instancié) avec OROSMO_SHADOWS.
    const std::shared_ptr<ShaderProgram> &receiverProgram() const noexcept { return receiverProgram_; }
    const std::shared_ptr<ShaderProgram> &instancedReceiverProgram() const noexcept { return instancedReceiverProgram_; }
    // Variante réceptrice avec des définitions en plus (ex. forwardPlusDefines() : forward+ et ombres ensemble). API-26 : une variante
    // par (définitions, instancié) est compilée une fois puis gardée par le plugin et rendue à chaque appel (même programme, donc même
    // pipeline dans le PipelineCache) : ajouter un objet d'un genre déjà vu ne compile rien.
    core::Result<std::shared_ptr<ShaderProgram>> receiverProgramWith(const std::vector<Define> &extraDefines, bool instanced = false) const;
    // Variantes réceptrices gardées (les deux programmes de base compris).
    std::size_t receiverVariantCount() const noexcept { return receiverVariants_.size(); }

    const ShadowStats &stats() const noexcept { return stats_; }
    ShadowStatus lightStatus(std::size_t lightIndex) const noexcept;
    const ShadowGpuData &gpuData() const noexcept { return gpu_; }
    rhi::TextureHandle atlasTexture() const noexcept { return atlas_; }
    rhi::TextureHandle cacheTexture() const noexcept { return cache_; }
    std::uint64_t frameCounter() const noexcept { return frame_; }

  private:
    bool staticWorkPlanned() const noexcept;
    bool copiesPlanned() const noexcept;
    struct MeshCaster
    {
        const Mesh *mesh = nullptr;
        Aabb localBounds;
        CasterMobility mobility = CasterMobility::kStatic;
        TransparentShadow transparency;       // REN-39
        std::optional<glm::mat4> placement{}; // sinon la matrice du maillage
        std::uint64_t group = 0;              // ombre dédiée (0 : aucune) et sphère monde qui la cadre
        glm::vec3 center{0.0f};
        float radius = 0.0f;
        std::uint64_t revision = 0; // setCasterRevision
    };
    struct DedicatedObject // M10 L8 : un objet d'un ObjectSet à ombre dédiée
    {
        ObjectId object;
        std::uint64_t group = 0;
        glm::vec3 center{0.0f};
        float radius = 0.0f;
    };
    struct ObjectCasters
    {
        ObjectSet *objects = nullptr;
        const InstanceRenderer *meshes = nullptr;
        CasterMobility mobility = CasterMobility::kStatic;
        std::vector<DedicatedObject> dedicated;
    };
    struct SourceCasters // M10 L8c : casters dessinés par une source (addSourceCaster)
    {
        ShadowCasterSource *source = nullptr;
        CasterMobility mobility = CasterMobility::kMovable;
        std::vector<ShadowSourceItem> items;
    };
    struct Caster
    {
        CasterId id = 0;
        bool object = false;
        bool sourced = false; // M10 L8c : `source` (ni maillage, ni ObjectSet)
        MeshCaster mesh;
        ObjectCasters objects;
        SourceCasters source;
    };
    // G1482 : caster maillage de l'image, préparé une fois pour toutes ses vues (`frameMeshes_`, rangés par état : ceux d'un même état se
    // suivent dans chaque vue, dessinés sans rien relier entre eux).
    struct FrameMesh
    {
        const Mesh *mesh = nullptr;
        std::uint32_t state = 0; // dans frameStates_
        CasterMobility mobility = CasterMobility::kStatic;
        std::uint64_t group = 0;
        std::uint64_t digest = 0; // tout ce qui change son ombre : place, forme, révision, transparence
        Aabb bounds;              // monde ; non valide : inconnue, jamais écarté
        glm::mat4 model{1.0f};
        TransparentShadow transparency;
    };
    struct MeshState
    {
        rhi::BufferHandle vertices;
        rhi::BufferHandle indices;
        const VertexLayouts *layouts = nullptr; // un seul objet par disposition (`Mesh::create`)
        bool alphaTest = false;
        bool operator==(const MeshState &) const = default;
        std::size_t hash() const noexcept { return hashHandles({vertices.index, indices.index, alphaTest ? 1u : 0u}); }
    };
    // Ce que le rejet par vue lit de chaque caster, à part : des milliers de casters pour des dizaines de vues.
    struct MeshCull
    {
        Aabb bounds;
        bool bounded = false;
        bool movable = false;
        bool dedicated = false;
    };
    // Maillages qui se suivent avec les mêmes sommets : un appel à instances, une matrice (clip × modèle) chacune dans frameMatrices_.
    struct MeshRun
    {
        std::uint32_t mesh = 0; // dans frameMeshes_
        std::uint32_t first = 0;
        std::uint32_t count = 0;
    };
    // Autre dessin d'une vue : un maillage seul (matrice complète en push constants) ou un lot instancié (tampon de l'image).
    struct CasterDraw
    {
        const Mesh *mesh = nullptr;
        bool instanced = false;
        glm::mat4 matrix{1.0f}; // maillage : clip × modèle ; instancié : clip
        std::uint32_t firstInstance = 0;
        std::uint32_t instanceCount = 0;
        // M10 L8c : dessin d'une source (`mesh` nul) : éléments [firstInstance, + instanceCount) de sa liste de l'image, `matrix` : clip
        ShadowCasterSource *source = nullptr;
        glm::mat4 model{1.0f}; // M10 bis L11 : maillage : modèle (matrix = clip × model), pour redessiner dans une autre vue
    };
    struct ViewDraws
    {
        glm::mat4 viewProjection{1.0f};
        std::vector<std::uint32_t> meshes; // dans frameMeshes_
        std::vector<MeshRun> runs;         // les mêmes, une fois la vue retenue
        std::vector<CasterDraw> others;
        bool empty() const noexcept { return meshes.empty() && others.empty(); }
        void clear() noexcept;
        void append(const ViewDraws &draws);
        void retarget(const glm::mat4 &clip); // même contenu, dessiné dans une autre vue
    };
    enum class Action : std::uint8_t
    {
        kNone,
        kFull,       // Dynamic : effacer + tout dessiner
        kStaticCopy, // Cached : cache redessiné, recopié, casters mobiles par-dessus
        kCopy,       // Cached : recopie du cache + casters mobiles
    };
    struct ViewKey
    {
        std::size_t light = 0;
        std::uint32_t cascade = 0;
        std::uint32_t layer = 0; // 1 : casters mobiles d'une lumière à deux résolutions ; kCubeLayer : face d'un cube (REN-09)
        std::uint64_t group = 0; // ombre dédiée
        auto operator<=>(const ViewKey &) const = default;
    };
    struct ViewState
    {
        std::optional<AtlasTile> tile;
        bool rendered = false;   // la tuile de l'atlas contient la vue `renderedFit`
        bool cacheValid = false; // la tuile du cache contient la géométrie fixe de `renderedFit`
        ShadowViewFit renderedFit;
        std::uint64_t staticHash = 0;
        std::uint64_t movableHash = 0;
        std::uint64_t lastUpdate = 0;
        std::uint32_t requestedSize = 0;
        bool requested = false;
        bool spot = false;
        bool cube = false;        // REN-09 : face d'une ombre omnidirectionnelle (ViewKey::cascade : la face)
        LightShadowParams params; // projecteur : plans et fondu de la vue dessinée
        // M10 bis L11 (G156) : cascade en cache : vue pour laquelle la géométrie fixe est dans le cache (l'ancre).
        bool cacheAnchored = false;
        ShadowViewFit cacheFit;
    };
    struct Request
    {
        ViewKey key;
        std::uint32_t size = 0;
        int priority = 0;
        bool spot = false; // vue perspective d'une lumière locale (projecteur, face d'un cube, ombre dédiée d'une lumière locale)
        bool cube = false; // REN-09 : face `key.cascade` d'une ombre omnidirectionnelle
        float distance = 0.0f;
        std::uint32_t asked = 0; // G623 : taille avant fitRequestsInAtlas (comparée à la tuile allouée)
        ShadowViewFit fit;
        ShadowBehavior behavior;
        std::uint32_t interval = 1;
        // De quoi recalculer `fit` à la résolution réellement allouée (la tuile peut être plus petite que `size`).
        CameraShape camera;
        Light light;
        float sliceNear = 0.0f;
        float sliceFar = 0.0f;
        float halfAngle = 0.0f;
        LightShadowParams lightParams;
        bool split = false;     // layer 0 : géométrie fixe seule ; layer 1 : casters mobiles seuls
        glm::vec3 center{0.0f}; // ombre dédiée
        float radius = 0.0f;
    };
    struct PlannedView
    {
        ViewKey key;
        AtlasTile tile;
        Action action = Action::kNone;
        ViewDraws staticDraws; // dans le cache (kStaticCopy) ou dans l'atlas (kFull : statiques + mobiles)
        ViewDraws movableDraws;
        // M10 bis L11 (G156) : recopie du cache décalée (colonnes, rangées, profondeur ajoutée) et bandes entrantes dessinées depuis la
        // géométrie fixe (pixels de la tuile, dessins de la vue de l'image).
        glm::ivec2 cacheOffset{0};
        float cacheDepthBias = 0.0f;
        std::uint32_t stripCount = 0;
        std::array<TileRect, 2> strips{};
        std::array<ViewDraws, 2> stripDraws;
    };

    static constexpr std::uint32_t kCubeLayer = 2;
    // REN-09 : bande de texels autour de la région dominante d'une face (PCF ou noyau du PCSS, marge du récepteur, arrondis).
    std::uint32_t pointGuardTexels() const noexcept
    {
        return pointShadowGuardTexels(settings_.pcfRadius, settings_.softShadows, settings_.softMaxRadius);
    }
    ShadowFeature(rhi::Device &device, ShaderLibrary &library, PipelineCache &pipelines)
        : device_(device), library_(library), pipelines_(pipelines)
    {
    }
    core::Result<> createAtlases(const ShadowSettings &settings);
    void appendReceiverBindings(rhi::BindGroupDesc &desc, rhi::TextureHandle atlas) const;
    void destroyAtlases() noexcept;
    LightShadowParams paramsFor(std::size_t light) const;
    void collectRequests(const FrameData &frame, std::vector<Request> &requests);
    void allocateTiles(std::vector<Request> &requests);
    // `group` non nul : les casters de cette ombre dédiée seuls ; sinon, ceux qui ont la leur pour la lumière `light` sont écartés.
    std::uint64_t gatherCasters(const ShadowViewFit &fit, const glm::vec3 &eye, CasterMobility mobility, ViewDraws &draws,
                                std::uint64_t group, std::size_t light);
    void collectFrameMeshes(); // G1482
    // Casters maillages que la lumière `light`, de portée `reach`, peut éclairer (gardés pour les autres vues de cette lumière).
    const std::vector<std::uint32_t> &meshesNear(std::size_t light, float reach);
    void placeMeshes(ViewDraws &draws); // G1482 : matrices et suites d'une vue retenue
    bool servedFor(std::size_t light, std::uint64_t group) const noexcept;
    // M10 L8b : caster d'identifiant `id` (nul s'il n'y en a pas), par recherche dichotomique : `casters_` reste trié par identifiant
    // (ajouts en fin avec un identifiant croissant, retraits qui gardent l'ordre). Un caster par entité : des milliers de réglages
    // par image.
    Caster *findCaster(CasterId id) noexcept;
    void fitRequestsInAtlas(std::vector<Request> &requests) const;
    // Ombres dédiées de la directionnelle (`sun`) et des lumières locales ombrées (`locals` : une demande par lumière).
    void collectDedicated(const glm::vec3 &eye, const std::optional<Request> &sun, const std::vector<Request> &locals,
                          std::vector<Request> &requests) const;
    void warnShrunk(const std::vector<Request> &requests);
    ShadowViewFit fitFor(const Request &request, std::uint32_t resolution) const;
    void invalidatePending() noexcept;
    core::Result<> uploadFrame();
    core::Result<> recordStatic(RenderPassContext &ctx);
    core::Result<> recordAtlas(RenderPassContext &ctx);
    core::Result<> recordContactDepth(RenderPassContext &ctx, RgTexture sceneDepth);
    core::Result<> ensureContactHistory(rhi::Extent2D size);
    // G1450 : ombres de contact calculées avant la scène, dans la profondeur de la pré-passe.
    bool contactMaskWanted() const noexcept;
    core::Result<> ensureContactMask(rhi::Extent2D size);
    core::Result<> declareContactMask(RenderGraphBuilder &builder, const HalfLightingTargets &targets);
    void updateContactView(const FrameData &frame);
    core::Result<> drawCasters(rhi::CommandEncoder &e, const ViewDraws &draws);
    core::Result<> drawMeshRuns(rhi::CommandEncoder &e, const ViewDraws &draws);
    enum class CasterKind : std::uint8_t
    {
        kSingle,    // clip × modèle en push constants
        kAlphaTest, // le même, avec le rejet masqué ou tramé (REN-39)
        kInstanced, // lot d'un ObjectSet : clip en push constants, modèle par instance
        kMerged,    // G1482 : clip × modèle par instance
    };
    core::Result<rhi::PipelineHandle> casterPipeline(const Mesh &mesh, CasterKind kind);
    void writeGpuData(const glm::vec3 &origin);

    rhi::Device &device_;
    ShaderLibrary &library_;
    PipelineCache &pipelines_;
    std::filesystem::path shaderDirectory_;
    ShadowSettings settings_;
    const LightManager *lights_ = nullptr;
    std::map<std::size_t, LightShadowParams> params_;
    std::uint64_t revision_ = 0; // M10 L6b : lightingRevision
    std::vector<Light> previousLights_;
    std::vector<ShadowStatus> statuses_;

    std::shared_ptr<ShaderProgram> casterProgram_;
    std::shared_ptr<ShaderProgram> mergedCasterProgram_; // G1482 : OROSMO_SHADOW_MERGED
    std::shared_ptr<ShaderProgram> instancedCasterProgram_;
    std::shared_ptr<ShaderProgram> alphaCasterProgram_; // REN-39 : OROSMO_SHADOW_ALPHA (rejet masqué / tramé)
    std::shared_ptr<ShaderProgram> clearProgram_;
    std::shared_ptr<ShaderProgram> copyProgram_;
    std::shared_ptr<ShaderProgram> receiverProgram_;
    std::shared_ptr<ShaderProgram> instancedReceiverProgram_;
    // G1315 : plus de quatre lumières ombrées vues depuis le dernier setSettings : les programmes gardent le calcul entier (collant : une
    // recompilation au plus).
    bool halfOverflow_ = false;
    bool halfChannelsSuffice() const noexcept;   // compté sur les lumières de l'image, avant de choisir les programmes
    std::shared_ptr<ShaderProgram> halfProgram_; // shadow_half.comp, chargé à la première image à demi-résolution (G1312)
    BindGroupCache halfGroups_;                  // ses groupes
    // API-26 : variantes de receiverProgramWith, par (définitions dans l'ordre donné, instancié).
    mutable std::map<std::pair<std::vector<Define>, bool>, std::shared_ptr<ShaderProgram>> receiverVariants_;

    rhi::TextureHandle atlas_;
    rhi::TextureHandle cache_;
    rhi::SamplerHandle compareSampler_;
    rhi::SamplerHandle pointSampler_;
    rhi::BindGroupHandle receiverGroup_;
    rhi::BindGroupHandle copyGroup_;
    GpuBuffer dataBuffer_;
    GpuBuffer instanceBuffer_;
    GpuBuffer matrixBuffer_; // frameMatrices_
    bool atlasFresh_ = true; // contenu indéfini : effacer l'atlas et le cache à la première passe
    bool cacheFresh_ = true;

    ShadowAtlasAllocator allocator_;
    std::map<ViewKey, ViewState> views_;
    std::vector<ViewKey> pending_; // vues mises à jour cette image, pas encore validées (enregistrement de la passe de l'atlas réussi)
    std::vector<Caster> casters_;
    std::size_t lastCaster_ = 0; // findCaster : place du dernier trouvé
    // (lumière, groupe) des ombres dédiées qui ont une tuile cette image (triés).
    std::vector<std::pair<std::size_t, std::uint64_t>> served_;
    bool dedicatedWarned_ = false;
    std::uint64_t shrinkSignature_ = 0; // G623 : réductions déjà signalées au journal
    CasterId nextCaster_ = 1;
    std::vector<PlannedView> planned_;
    std::vector<GpuInstance> frameInstances_;
    std::vector<FrameMesh> frameMeshes_;
    std::vector<FrameMesh> unsortedMeshes_;
    std::vector<MeshCull> frameCulls_;           // comme frameMeshes_
    std::vector<std::uint32_t> dedicatedMeshes_; // dans frameMeshes_ : ceux qui ont une ombre dédiée
    std::vector<std::uint32_t> nearMeshes_;      // meshesNear, pour la lumière nearLight_
    std::optional<std::size_t> nearLight_;
    StateOrder<MeshState> frameStates_;
    std::vector<rhi::PipelineHandle> framePipelines_; // par état, trouvés au premier dessin
    std::vector<glm::mat4> frameMatrices_;
    std::vector<std::uint32_t> frameSourceItems_; // M10 L8c : éléments des sources choisis par vue (gatherCasters)
    InstanceBatchBuilder scratchBatches_;
    ShadowGpuData gpu_{};
    ShadowReceiverData receiver_{}; // `gpu_` compacté (packShadowReceiver), tel qu'envoyé
    ShadowStats stats_;
    std::uint32_t mobilityViolations_ = 0;
    bool bakedFallbackWarned_ = false; // M10 L7 : avertissement « Baked sans données cuites » déjà écrit
    std::uint64_t frame_ = 0;

    // M10 bis L11 : ombres de contact. Profondeur de la scène recopiée à la fin de chaque image (passe « shadow.contact.depth »), lue
    // à l'image suivante avec la vue de l'image qui l'a écrite.
    rhi::TextureHandle contactHistory_;
    rhi::Extent2D contactSize_{};
    rhi::BindGroupHandle contactSourceGroup_;
    rhi::TextureHandle contactSource_;
    std::uint64_t contactWritten_ = 0; // image (frame_) dont la profondeur est dans contactHistory_ (0 : aucune)
    bool contactCopyDeclared_ = false;
    // G1450 : masque (un texel pour 2 × 2 pixels) et carrés. `contactOutside_` : un dessin opaque absent de la pré-passe a été vu depuis le
    // dernier setSettings (foule, objets pilotés par le GPU) : son ombre de contact demande la profondeur de l'image précédente (collant :
    // une recompilation au plus).
    bool contactOutside_ = false;
    bool contactMaskFrame_ = false; // cette image calcule le masque
    std::shared_ptr<ShaderProgram> contactTilesProgram_;
    std::shared_ptr<ShaderProgram> contactReachProgram_;
    std::shared_ptr<ShaderProgram> contactProgram_;
    rhi::TextureHandle contactMask_;
    rhi::TextureHandle contactTiles_;
    rhi::TextureHandle contactReach_;
    rhi::Extent2D contactMaskSize_{}; // taille de la scène pour laquelle ils sont faits
    RgTexture contactMaskRead_;       // masque dans le graphe en cours de déclaration
    bool contactWarned_ = false;
    struct ContactView
    {
        glm::mat4 viewProj{1.0f};
        glm::mat4 proj{1.0f};
        glm::dvec3 origin{0.0};
        rhi::Extent2D size{};
        std::uint64_t frame = 0;
    };
    ContactView contactView_;     // vue de l'image en cours (prepare), celle de la profondeur recopiée à sa fin
    ContactView contactPrevious_; // vue de l'image dont la profondeur est relue
};

} // namespace orosmo::renderer
