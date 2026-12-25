// REN-06 à REN-08 : partie des ombres SANS dépendance graphique (testable sans GPU). Mobilité des lumières et mode d'ombre (avec le
// comportement résolu de chaque combinaison), découpage des cascades, ajustement stable d'une cascade (sphère englobante de taille
// constante, ancrée sur la grille de texels : pas de scintillement quand la caméra bouge ou tourne), matrices des projecteurs,
// faces des ombres omnidirectionnelles (ponctuelles et projecteurs larges, REN-09 : six vues perspectives dans l'atlas), allocateur
// de l'atlas d'ombres (tuiles carrées en puissances de deux, « buddy »), hachage des listes de casters (cache).
// Le plugin qui dessine les ombres est `shadow_feature.hpp`.
#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace orosmo::renderer
{

// docs/03 §11 : chaque lumière porte sa mobilité et son mode d'ombre (`Light::mobility`, `Light::shadowMode`).
enum class LightMobility : std::uint8_t
{
    kStatic,     // ne bouge pas et ne change pas (ni position, ni direction, ni couleur)
    kStationary, // ne bouge pas ; couleur et intensité peuvent changer
    kDynamic,    // tout peut changer
};

enum class ShadowMode : std::uint8_t
{
    kNone,    // pas d'ombre
    kBaked,   // éclairage précalculé (REN-16, M10 L7) : direct et indirect cuits dans la grille de sondes ; voir resolveShadowBehavior
    kDynamic, // toutes les casters redessinées à chaque mise à jour de la vue
    kCached,  // géométrie fixe gardée en cache ; seules les casters mobiles sont redessinées par-dessus
};

enum class CasterMobility : std::uint8_t
{
    kStatic,  // géométrie fixe : gardée dans le cache des lumières en mode Cached (la déplacer invalide ce cache)
    kMovable, // redessinée par-dessus le cache quand elle bouge
};

enum class ShadowStatus : std::uint8_t
{
    kNone,               // pas d'ombre demandée (mode None, lumière ambiante)
    kRealtime,           // ombre temps réel (Dynamic ou Cached)
    kBakedFallback,      // Baked sur une lumière Static ou Stationary sans données cuites chargées : repli temps réel en Cached
    kInvalidCombination, // Baked sur une lumière Dynamic (une lumière mobile ne se cuit pas) : repli Dynamic, avertissement
    kUnsupportedType,    // directionnelle au-delà de la première ombrée (ambiante : sans ombre)
    kFaded,              // projecteur au-delà de sa distance de fondu : aucune vue allouée
    kAtlasFull,          // aucune place dans l'atlas, même à la résolution minimale
    kBaked,              // M10 L7 : Baked avec données cuites chargées : ni éclairage ni ombre en temps réel (tout est dans la grille)
};

// M10 L7 (REN-16) : état de l'éclairage précalculé de la scène, lu par `LightManager` (ce qu'il envoie au GPU) et `ShadowFeature`.
enum class BakedLightingState : std::uint8_t
{
    kNone,   // pas de données cuites : une lumière Baked éclaire en temps réel (repli kBakedFallback, avertissement)
    kBaking, // cuisson en cours (`GiBake`) : seules les lumières cuites (Static, Stationary) éclairent les captures
    kLoaded, // données cuites chargées : les lumières Baked n'éclairent plus en temps réel, leur apport est dans la grille
};

// Part d'une lumière dans la cuisson, d'après sa mobilité et son mode d'ombre. Noms des logiciels 3D : « Realtime », « Mixed »,
// « Baked » d'Unity (`Light.lightmapBakeType`) ; « Movable », « Stationary », « Static » d'Unreal (mobilité de la lumière).
enum class LightBakeRole : std::uint8_t
{
    kNone,     // Dynamic : pas cuite (Realtime d'Unity, Movable d'Unreal) ; absente des captures de la cuisson
    kIndirect, // Static ou Stationary, mode d'ombre autre que Baked : rebonds cuits, direct et ombre en temps réel (Mixed)
    kFull,     // Static ou Stationary en mode Baked : direct et rebonds cuits, rien en temps réel une fois chargée (Baked)
};
LightBakeRole lightBakeRole(LightMobility mobility, ShadowMode mode) noexcept;

// Comportement résolu d'une combinaison (mobilité, mode). Tableau complet dans src/renderer/README.md (« Ombres »).
struct ShadowBehavior
{
    bool realtime = false;    // des vues d'ombre sont dessinées
    bool cacheStatic = false; // la géométrie fixe est gardée en cache (ne se redessine que si elle ou la vue change)
    bool mayMove = true;      // position, direction, cône peuvent changer (sinon : violation comptée, cache invalidé)
    bool mayRecolor = true;   // couleur, intensité peuvent changer (Static : non ; sans effet sur l'ombre, seulement compté)
    bool lights = true;       // M10 L7 : éclaire en temps réel (faux : envoyée au GPU comme une lumière vide, aucun coût par pixel)
    ShadowStatus status = ShadowStatus::kNone;
};
// `baked` (M10 L7) : sans données cuites (kNone), comportement d'avant ; données chargées (kLoaded), une lumière Baked (kFull)
// n'éclaire plus et n'a plus d'ombre (statut kBaked) ; pendant la cuisson (kBaking), une lumière Dynamic (kNone) n'éclaire pas.
ShadowBehavior resolveShadowBehavior(LightMobility mobility, ShadowMode mode,
                                     BakedLightingState baked = BakedLightingState::kNone) noexcept;

// ── Cascades (REN-07) ──────────────────────────────────────────────────────────────────────────────────────────────
// Distances de fin des `count` cascades entre `nearPlane` et `farPlane` : schéma « pratique » (mélange `lambda` du découpage
// logarithmique et du découpage uniforme ; 0 : uniforme, 1 : logarithmique). Croissantes, la dernière vaut `farPlane`.
std::vector<float> cascadeSplits(float nearPlane, float farPlane, std::uint32_t count, float lambda);

// Forme de la caméra dans le monde, sans jitter : de quoi calculer les tranches de sa pyramide.
struct CameraShape
{
    glm::vec3 position{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    bool orthographic = false;
    float halfX = 1.0f; // perspective : tan(fov x / 2) ; orthographique : demi-largeur (m)
    float halfY = 1.0f; // perspective : tan(fov y / 2) ; orthographique : demi-hauteur (m)
    float nearPlane = 0.1f;
};
// Depuis les matrices d'une image (FrameData : view, proj reverse-Z, jitter ignoré) et l'origine du repère des shaders (monde =
// repère des shaders + origin ; 0 hors rendu relatif à la caméra).
CameraShape cameraShapeFrom(const glm::mat4 &view, const glm::mat4 &projection, const glm::vec3 &origin) noexcept;
// Les 8 coins de la tranche [nearDistance, farDistance] (distances le long de `forward`) : proches puis lointains.
std::array<glm::vec3, 8> sliceCorners(const CameraShape &camera, float nearDistance, float farDistance) noexcept;

// Vue d'ombre : matrices monde -> clip (profondeur classique [0, 1] : 0 près de la lumière), taille d'un texel dans le monde.
struct ShadowViewFit
{
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::mat4 viewProjection{1.0f};
    glm::vec3 center{0.0f}; // centre de la sphère englobante (monde)
    float radius = 0.0f;
    float texelWorld = 0.0f; // côté d'un texel (m)
    float depthRange = 1.0f; // distance couverte par la profondeur [0, 1] (m)
    float nearPlane = 0.0f;  // projecteur : plans proche et lointain réellement utilisés par la projection (après bornage) ;
    float farPlane = 0.0f;   // cascade (M10 bis L11) : plans de la projection orthographique dans le repère de la lumière (m)
    bool valid = true; // faux : la vue ne peut pas couvrir la zone demandée (projecteur plus large que ce que la perspective représente)
    // Cascade (M10 bis L11, G156) : centre de la projection dans le repère de la lumière (ancré : multiples de `texelWorld`) et
    // demi-côté de la projection (m). Le cache des cascades compare deux vues par eux (cascadeCacheOffset).
    glm::vec3 lightCenter{0.0f};
    float lightHalf = 0.0f;
};
// Cascade de la tranche [nearDistance, farDistance] pour une lumière directionnelle (`toLight` : vers la lumière, comme
// `Light::direction`). Stabilité : le rayon ne dépend que de la tranche et du champ (pas de l'orientation), le centre et la
// profondeur sont ancrés sur la grille de texels dans le repère de la lumière : un déplacement de la caméra décale la projection
// d'un nombre ENTIER de texels (les bords des ombres ne scintillent pas). `depthExtension` : distance ajoutée vers la lumière
// (casters hors de la sphère qui projettent une ombre dedans).
ShadowViewFit fitCascade(const CameraShape &camera, float nearDistance, float farDistance, const glm::vec3 &toLight,
                         std::uint32_t resolution, float depthExtension) noexcept;
// ── Cache des cascades (G156, M10 bis L11) ────────────────────────────────────────────────────────────────────────
// La géométrie fixe d'une cascade (lumière en mode Cached) est dessinée dans le cache pour une vue « ancre » ; tant que la vue de
// l'image reste à moins de `margin` texels de l'ancre (dans les trois axes du repère de la lumière), le cache est recopié dans l'atlas
// avec le décalage entier qui les sépare (shadow_tile.frag), et seules les bandes qui entrent dans la vue (pixels sans source dans le
// cache) sont dessinées depuis la géométrie fixe. Au-delà de la cellule, ou si la géométrie fixe change, le cache est redessiné pour
// la vue de l'image (nouvelle ancre).
// Rectangle de pixels d'une tuile (origine en haut à gauche, comme l'atlas).
struct TileRect
{
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool operator==(const TileRect &) const = default;
};
// Décalage entier de la vue `fine` par rapport à la vue `cached` (deux cascades de la même lumière, même texel, même côté, même
// profondeur couverte) : x en colonnes de la tuile (vers la droite), y en rangées (vers le bas), z en texels de profondeur (vers le
// lointain). Le pixel (colonne, rangée) de `fine` est le texel (colonne + x, rangée + y) de `cached`. nullopt si les vues ne sont pas
// comparables (autre rotation, autre texel, autre taille).
std::optional<glm::ivec3> cascadeCacheOffset(const ShadowViewFit &cached, const ShadowViewFit &fine) noexcept;
// Vue orthographique de même rotation que `fit` sur le rectangle [x0, x1] × [y0, y1] du repère de la lumière et la profondeur
// [nearPlane, farPlane] (m) : pour le rejet des casters (cellule, bandes), jamais pour dessiner.
ShadowViewFit lightRegionView(const ShadowViewFit &fit, float x0, float x1, float y0, float y1, float nearPlane, float farPlane) noexcept;
// Cellule du cache : la vue `cached` élargie de `margin` texels de tous côtés (profondeur comprise). Ses casters (rejet) et sa matrice
// font l'empreinte du cache : elle ne change pas tant que l'ancre ne change pas.
ShadowViewFit cascadeCacheCell(const ShadowViewFit &cached, std::uint32_t margin) noexcept;
// Bandes de la tuile (côté `size` pixels) sans source dans le cache pour le décalage `offset` : 0 à 2 rectangles (colonnes puis
// rangées, sans recouvrement), écrits dans `strips`.
std::uint32_t cascadeCacheStrips(const glm::ivec3 &offset, std::uint32_t size, std::array<TileRect, 2> &strips) noexcept;
// Région du repère de la lumière que couvrent les pixels `rect` de la vue `fine`, élargie d'un texel : rejet des casters d'une bande.
ShadowViewFit cascadeStripView(const ShadowViewFit &fine, const TileRect &rect) noexcept;
// Profondeur à ajouter à celle du cache pour la vue décalée de `offsetZ` texels de profondeur (même profondeur couverte).
float cascadeCacheDepthBias(const ShadowViewFit &cached, int offsetZ) noexcept;
// Copie CPU de shadow_tile.frag : profondeur écrite dans l'atlas pour la valeur `stored` du cache (1 : vide, reste vide ; sinon
// décalée de `bias` et bornée à [0, 1] : un caster passé devant le plan proche est plaqué sur lui).
float cascadeCacheCopyDepth(float stored, float bias) noexcept;

// Projecteur : perspective depuis `position` le long de `direction`, demi-angle `halfAngle` (radians), profondeur classique [0, 1].
// `texelWorld` est la taille d'un texel à 1 m (à multiplier par la distance). Un cône de demi-angle au-delà de `kMaxSpotShadowHalfAngle`
// ne se projette pas sans être tronqué : la vue est alors refusée (`valid == false`) au lieu de réduire le cône.
inline constexpr float kMaxSpotShadowHalfAngle = 1.4835299f; // 85 degrés
ShadowViewFit fitSpot(const glm::vec3 &position, const glm::vec3 &direction, float halfAngle, float nearPlane, float farPlane,
                      std::uint32_t resolution) noexcept;

// ── Ombres omnidirectionnelles (REN-09) ───────────────────────────────────────────────────────────────────────────
// Lumière ponctuelle, ou projecteur de demi-angle au-delà de `kMaxSpotShadowHalfAngle` : six vues perspectives (faces d'un cube)
// dessinées chacune dans une tuile de l'atlas, comme un projecteur. Faces dans l'ordre +X, -X, +Y, -Y, +Z, -Z ; base de la face f :
// `forward` (axe), `up`, `right = cross(forward, up)`. Le récepteur (shadow_receiver.glsl) choisit la face par l'axe dominant de
// (point - lumière) et projette avec la même base : `pointFaceNdc` en est la copie testée sur le CPU.
inline constexpr std::uint32_t kPointShadowFaces = 6;
inline constexpr std::uint32_t kAllPointShadowFaces = 0x3Fu; // masque des six faces
struct PointFaceBasis
{
    glm::vec3 forward{0.0f};
    glm::vec3 up{0.0f};
    glm::vec3 right{0.0f};
};
PointFaceBasis pointFaceBasis(std::uint32_t face) noexcept;
// Face qui contient la direction `fromLight` (lumière -> point) : axe dominant, à égalité x puis y puis z (même règle que le shader).
std::uint32_t pointShadowFace(const glm::vec3 &fromLight) noexcept;
// Tangente du demi-angle d'une face de `resolution` texels : un peu plus de 90 degrés pour qu'une bande de `guardTexels` texels
// entoure la région où la face est dominante (le PCF et la marge du récepteur ne sortent pas de la tuile près des arêtes du cube).
float pointShadowTanHalf(std::uint32_t resolution, std::uint32_t guardTexels) noexcept;
// Vue de la face `face` depuis `position` ; profondeur classique [0, 1] entre `nearPlane` et `farPlane` (bornés comme fitSpot),
// `texelWorld` à 1 m. Translation en double précision (loin de l'origine, comme fitSpot).
ShadowViewFit fitPointFace(const glm::vec3 &position, std::uint32_t face, float nearPlane, float farPlane, std::uint32_t resolution,
                           std::uint32_t guardTexels) noexcept;
// Coordonnées NDC (x, y dans [-1, 1], y = +1 en haut) de `fromLight` dans la face `face` de demi-angle de tangente `tanHalf` ; z :
// profondeur le long de l'axe de la face (m). Copie CPU du calcul de shadow_receiver.glsl.
glm::vec3 pointFaceNdc(const glm::vec3 &fromLight, std::uint32_t face, float tanHalf) noexcept;
// Faces utiles à un cône d'axe `direction` (sens du faisceau) et de demi-angle `halfAngle` (radians) : celles dont la région dominante
// (pyramide de 90 degrés) touche le cône. Une ponctuelle (ou un demi-angle d'au moins 180 degrés) : les six (kAllPointShadowFaces).
std::uint32_t pointShadowFacesForCone(const glm::vec3 &direction, float halfAngle) noexcept;

// ── Pénombre variable (PCSS, REN-09, M10 L4) ──────────────────────────────────────────────────────────────────────
// Copies CPU (testées) des calculs de shaders/rhi/shadow_receiver.glsl. La pénombre est mesurée en texels de l'atlas au récepteur
// (demi-largeur : rayon du noyau du filtre). PCSS classique (M10 L4b) : la recherche lit la profondeur des bloqueurs (l'atlas est
// aussi lié sans comparaison, liaison 8 du groupe 1) et la pénombre vient de leur profondeur moyenne.
// Projecteur ou face de cube, source de rayon `radius` (m), récepteur et bloqueur à `receiver` et `blocker` m de la lumière le long de
// l'axe de la vue, `texelAt1m` : côté d'un texel à 1 m. 0 si le bloqueur n'est pas entre la lumière et le récepteur.
float pcssPerspectivePenumbra(float radius, float receiver, float blocker, float texelAt1m) noexcept;
// Inverse : distance du bloqueur qui donne une pénombre de `texels` au récepteur (receiver pour 0). Pour les outils et les tests : le
// shader n'en a plus besoin depuis M10 L4b.
float pcssPerspectiveBlocker(float radius, float receiver, float texels, float texelAt1m) noexcept;
// Soleil (cascades, ombres dédiées) : `tanAngle`, tangente du rayon apparent de la source ; `height` : distance du récepteur au
// bloqueur vers la lumière (m) ; `texelWorld` : côté d'un texel (m).
float pcssOrthoPenumbra(float tanAngle, float height, float texelWorld) noexcept;
// Inverse : hauteur du bloqueur au-dessus du récepteur qui donne `texels`.
float pcssOrthoHeight(float tanAngle, float texels, float texelWorld) noexcept;
// Projecteur ou face de cube : profondeur lue dans l'atlas (far (d − near) / (d (far − near)), celle que compare le récepteur) ->
// distance `d` le long de l'axe de la vue (m). Orthographique (soleil) : la profondeur de l'atlas est déjà linéaire.
float pcssPerspectiveLinearDepth(float atlasDepth, float nearPlane, float farPlane) noexcept;
// Recherche des bloqueurs : `samples` = (profondeur lue dans l'atlas, profondeur du récepteur sous l'échantillon), toutes deux
// dans la même unité. Profondeur moyenne des échantillons plus proches de la lumière que le récepteur ; aucun : nullopt (point éclairé,
// sans filtre). Même suite d'opérations que le shader, qui la fait depuis G1316 sur les profondeurs de l'atlas : la pénombre leur est
// proportionnelle, leur moyenne donne la moyenne des pénombres.
std::optional<float> pcssAverageBlockerDepth(std::span<const glm::vec2> samples) noexcept;
// Rayon du noyau du filtre (texels) : la pénombre bornée à [minTexels, maxTexels] (minTexels : rayon du PCF ordinaire).
float pcssFilterRadius(float penumbra, float minTexels, float maxTexels) noexcept;
// Échantillon `index` de `count` d'un disque de Vogel (spirale d'angle d'or, répartition proche d'un disque de Poisson) de rayon 1,
// tourné de `rotation` radians (le shader tourne le disque par pixel : bruit au lieu de motifs).
glm::vec2 vogelDiskSample(std::uint32_t index, std::uint32_t count, float rotation) noexcept;
// Faces de cube : bande de garde (texels) autour de la région dominante. PCF : rayon + 2 ; PCSS : le rayon maximal du noyau (arrondi
// au-dessus) + 2, pour que le noyau reste dans la face.
std::uint32_t pointShadowGuardTexels(int pcfRadius, bool soft, float softMaxRadius) noexcept;
// Bande de garde réelle d'une face de `resolution` texels de demi-angle de tangente `tanHalf` (pointShadowTanHalf la réduit sur une
// petite tuile) et rayon de noyau qui n'en sort pas (empreinte bilinéaire comprise : garde − 1,5 texel, au moins 0).
float pointShadowGuardOf(float resolution, float tanHalf) noexcept;
float pointShadowKernelBound(float guardTexels) noexcept;

// Ombre dédiée à un objet : projection orthographique cadrée sur sa sphère englobante (monde), vue depuis la lumière
// directionnelle (`toLight`). Bord de 5 texels autour de la sphère (PCF et ancrage), centre ancré sur la grille de texels.
ShadowViewFit fitSphere(const glm::vec3 &center, float radius, const glm::vec3 &toLight, std::uint32_t resolution) noexcept;
// M10 L8 (G620) : ombre dédiée sous une lumière locale (projecteur, ponctuelle) : perspective depuis `position` (la lumière), axe vers
// le centre de la sphère, demi-angle juste assez large pour elle (bord de 5 texels), proche à la surface de la sphère (borné par
// `nearPlane`), lointain `farPlane` (portée de la lumière, au moins l'arrière de la sphère). Refusée (`valid == false`) si la lumière
// est dans la sphère ou trop près d'elle (demi-angle au-delà de 60 degrés), ou si `nearPlane` coupe la sphère (plus loin que sa
// surface) : l'objet garde alors l'ombre ordinaire de la lumière.
ShadowViewFit fitSphereFromPoint(const glm::vec3 &position, const glm::vec3 &center, float radius, float nearPlane, float farPlane,
                                 std::uint32_t resolution) noexcept;

// ── Atlas (REN-08) ─────────────────────────────────────────────────────────────────────────────────────────────────
struct AtlasTile
{
    std::uint32_t x = 0; // texels, origine en haut à gauche (repère du RHI)
    std::uint32_t y = 0;
    std::uint32_t size = 0;
    bool operator==(const AtlasTile &) const = default;
};

// Matrice qui envoie le clip d'une vue (NDC x, y dans [-1, 1], y = +1 en haut, A26) vers les coordonnées de l'atlas (u, v dans
// [0, 1], v = 0 en haut) de la tuile ; z inchangé.
glm::mat4 atlasTileMatrix(const AtlasTile &tile, std::uint32_t atlasSize) noexcept;

// Allocateur « buddy » : tuiles carrées de côté puissance de deux, de `minTile` à `atlasSize`. Déterministe (la tuile libre la plus
// haute puis la plus à gauche) ; une tuile libérée fusionne avec sa voisine libre.
class ShadowAtlasAllocator
{
  public:
    explicit ShadowAtlasAllocator(std::uint32_t atlasSize = 4096, std::uint32_t minTile = 64);
    void reset(std::uint32_t atlasSize, std::uint32_t minTile);
    // `size` arrondi à la puissance de deux supérieure (au moins minTile) ; nullopt si plus grand que l'atlas ou sans place.
    std::optional<AtlasTile> allocate(std::uint32_t size);
    void release(const AtlasTile &tile);
    std::uint32_t atlasSize() const noexcept { return atlasSize_; }
    std::uint32_t minTile() const noexcept { return minTile_; }
    std::uint64_t freeArea() const noexcept; // texels libres

  private:
    std::uint32_t levelOf(std::uint32_t size) const noexcept;
    std::uint32_t atlasSize_ = 0;
    std::uint32_t minTile_ = 0;
    std::vector<std::vector<AtlasTile>> free_; // par niveau (0 : l'atlas entier), triés (y, x)
};

// Puissance de deux supérieure ou égale ; saturée à 2^31 (le plus grand arrondi représentable) au lieu de déborder.
std::uint32_t nextPowerOfTwo(std::uint32_t value) noexcept;

// Ordre de service des vues à mettre à jour sous budget : jamais dessinée d'abord ; puis une vue en retard (âgée d'au moins
// `deadlineFrames` images) passe devant, la plus ancienne d'abord ; sinon priorité de la lumière, puis la plus ancienne. L'ancienneté
// ne supplante donc la priorité qu'après l'échéance : une vue dynamique de basse priorité ne reste pas indéfiniment sans mise à jour.
// Limite : l'échéance ne départage que des vues déjà dessinées. Une vue effacée (sortie de portée, `allocateTiles`) qui revient compte
// comme jamais dessinée et passe devant ; des projecteurs qui entrent et sortent tour à tour de leur fondu peuvent donc, avec un budget
// d'une vue, prendre toutes les mises à jour (G196).
struct ShadowServiceKey
{
    bool rendered = false;
    int priority = 0;
    std::uint64_t age = 0; // images depuis la dernière mise à jour
};
inline constexpr std::uint64_t kShadowServiceDeadlineFrames = 32;
bool shadowServiceBefore(const ShadowServiceKey &a, const ShadowServiceKey &b,
                         std::uint64_t deadlineFrames = kShadowServiceDeadlineFrames) noexcept;

// Hachage 64 bits par mots de 8 octets (listes de casters et matrices : le cache compare les hachages d'une image à l'autre).
class ShadowHash
{
  public:
    void bytes(std::span<const std::byte> data) noexcept
    {
        std::uint64_t word = 0;
        for (; data.size() >= sizeof word; data = data.subspan(sizeof word))
        {
            std::memcpy(&word, data.data(), sizeof word);
            mix(word);
        }
        if (!data.empty())
        {
            word = 0;
            std::memcpy(&word, data.data(), data.size());
            mix(word);
        }
    }
    template <typename T> void value(const T &v) noexcept { bytes(std::as_bytes(std::span<const T>(&v, 1))); }
    std::uint64_t digest() const noexcept { return state_; }

  private:
    void mix(std::uint64_t word) noexcept
    {
        state_ = (state_ ^ word) * 0x9E3779B97F4A7C15ull;
        state_ ^= state_ >> 32;
    }
    std::uint64_t state_ = 14695981039346656037ull;
};

} // namespace orosmo::renderer
