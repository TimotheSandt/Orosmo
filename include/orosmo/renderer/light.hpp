// Lumières et leur tampon de stockage (SSBO std430) lu par `shaders/rhi/mesh.frag`. Mêmes types et même disposition mémoire que
// l'ancien `LightManager` (REN-05) ; la disposition est vérifiée par des `static_assert`. Lumières de surface (REN-42) :
// area_light.hpp.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/shadows.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace orosmo::renderer
{

enum class LightType : std::int32_t
{
    kNone = 0,
    kAmbient = 1,
    kDirectional = 2,
    kPoint = 3, // atténuation 1 / (a d² + b d + 1), coupée à la portée `lightRange` (forward_plus.hpp, REN-05)
    kSpot = 4,  // comme la ponctuelle, dans le cône (outerCone, innerCone : cosinus) autour de `direction` (sens du faisceau)
    // REN-42 : lumières de surface (area_light.hpp) ; `position` : centre, `direction` : normale de la face qui éclaire (sens de
    // propagation), `axis` : sens de la largeur, `halfWidth` × `halfHeight` (disque : rayon dans les deux) ; `a` code la portée.
    kRect = 5,
    kDisk = 6,
};

struct Light
{
    LightType type = LightType::kNone;
    glm::vec3 position{0.0f};
    glm::vec3 direction{0.0f};
    glm::vec3 color{0.0f};
    float strength = 0.0f;
    float outerCone = 0.0f;
    float innerCone = 0.0f;
    float a = 0.0f;
    float b = 0.0f;
    // REN-06 : mobilité et mode d'ombre (lus par ShadowFeature, sans effet sur le tampon GPU ni sur l'égalité ci-dessous).
    LightMobility mobility = LightMobility::kDynamic;
    ShadowMode shadowMode = ShadowMode::kNone;
    // REN-42 : forme d'une lumière de surface (kRect, kDisk ; ignorée par les autres types). Voir area_light.hpp.
    glm::vec3 axis{0.0f}; // sens de la largeur (unitaire, perpendiculaire à `direction`)
    float halfWidth = 0.0f;
    float halfHeight = 0.0f;
    bool twoSided = false; // éclaire aussi derrière (sinon seulement du côté de `direction`)
    // M10 L7d : la lumière suit un chemin cuit (keyframed bake, baked_lighting.hpp) : Static ou Stationary, elle peut bouger sans
    // violation de mobilité (`ShadowFeature`) ; ses vues d'ombre sont redessinées quand elle bouge. Hors tampon GPU et égalité.
    bool bakedPath = false;

    bool operator==(const Light &other) const;
};

// Fabriques d'origine (gardées, A79 choix 10). Attention : `direction` est le sens VERS la lumière pour une directionnelle et le
// sens du faisceau pour un projecteur (c'est ce que lit `mesh.frag`) ; `a`, `b` : atténuation 1 / (a d² + b d + 1) ; cônes en
// cosinus. Préférer les fabriques à descripteur ci-dessous.
Light directionalLight(const glm::vec3 &direction, const glm::vec3 &color, float strength);
Light pointLight(const glm::vec3 &position, const glm::vec3 &color, float strength, float a, float b);
Light spotLight(const glm::vec3 &position, const glm::vec3 &direction, const glm::vec3 &color, float strength, float outerCone,
                float innerCone, float a, float b);
Light ambientLight(const glm::vec3 &color, float strength);

// A75.10 : une seule convention et des unités lisibles. `direction` est toujours le sens de PROPAGATION de la lumière (du soleil
// vers le sol, du projecteur vers ce qu'il éclaire) ; la portée (m) remplace les coefficients d'atténuation ; les angles sont en
// degrés. Elles rendent une `Light` ordinaire (même tampon GPU, même image que l'ancienne fabrique aux valeurs équivalentes).
// Usage : `directionalLight({.direction = {0, -1, 0.3f}, .intensity = 2})`, `pointLight({.position = p, .range = 8})`.
struct DirectionalLightDesc
{
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; // sens de propagation (défaut : soleil au zénith)
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
};

struct PointLightDesc
{
    glm::vec3 position{0.0f};
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    // Distance (m) où la lumière s'éteint (`lightRange`) : atténuation en carré inverse, ramenée à 0 à la portée. Infinie : sans
    // atténuation (NaN aussi). Une portée finie est bornée à [1 mm, kLightMaxRange]. Elle dépend de la couleur et de l'intensité : changer
    // l'une ensuite change la portée.
    float range = 10.0f;
};

struct SpotLightDesc
{
    glm::vec3 position{0.0f};
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; // sens de propagation (axe du faisceau)
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 10.0f; // comme PointLightDesc::range
    // Demi-angles depuis l'axe, en degrés, dans [0, 180] : pleine lumière jusqu'à `innerAngleDegrees`, rien au-delà de
    // `outerAngleDegrees`, fondu entre les deux. Un angle intérieur plus grand que l'extérieur est ramené à l'extérieur (bord net).
    float outerAngleDegrees = 30.0f;
    float innerAngleDegrees = 25.0f;
};

Light directionalLight(const DirectionalLightDesc &desc);
Light pointLight(const PointLightDesc &desc);
Light spotLight(const SpotLightDesc &desc);

// Sens de propagation de la lumière, quelle que soit la fabrique : -direction pour une directionnelle, direction pour un
// projecteur ou une lumière de surface (sa normale), (0, 0, 0) pour une ambiante ou une ponctuelle.
glm::vec3 lightDirection(const Light &light) noexcept;

// Disposition GPU (std430) : écrite champ par champ, sans `glm::vec3` (qui n'a pas la même taille qu'un vec3 GLSL).
struct GpuLight
{
    std::int32_t type;
    std::int32_t next; // G1361 : rang de la prochaine lumière qui éclaire (le nombre de lumières : aucune)
    float range;       // G1361 : lightRange
    float halfDepth;   // G1361 : pavé (kGpuBoxLight), demi-taille le long de `direction`
    float position[3];
    float reach; // G1421 : distance à `position` au-delà de laquelle elle n'éclaire pas : portée + demi-diagonale (kGpuEndlessReach :
                 // partout)
    float direction[3];
    float pad2;
    float color[3];
    float strength;
    float outerCone;
    float innerCone;
    float a;
    float b;
    float axis[3]; // REN-42 : lumières de surface (vec3 aligné sur 16 octets)
    float halfWidth;
    float halfHeight;
    float twoSided;       // 1 : double face
    float parts;          // G1363 : rectangle, morceaux le long de la largeur (area_lights.glsl)
    float boundingRadius; // G1361 : lumière de surface, demi-diagonale
};
static_assert(sizeof(GpuLight) == 112, "LightStruct std430 : 112 octets");
static_assert(offsetof(GpuLight, axis) == 80 && offsetof(GpuLight, halfWidth) == 92 && offsetof(GpuLight, halfHeight) == 96 &&
                  offsetof(GpuLight, twoSided) == 100,
              "LightStruct std430 : axis (80), halfWidth (92), halfHeight (96), twoSided (100)");
static_assert(offsetof(GpuLight, next) == 4 && offsetof(GpuLight, range) == 8 && offsetof(GpuLight, halfDepth) == 12,
              "LightStruct std430 : next (4), range (8), halfDepth (12), avant position");
static_assert(offsetof(GpuLight, reach) == 28,
              "LightStruct std430 : reach (28), juste après position : les 32 premiers octets rejettent une lumière");
static_assert(offsetof(GpuLight, parts) == 104 && offsetof(GpuLight, boundingRadius) == 108,
              "LightStruct std430 : parts (104), boundingRadius (108), après twoSided");
static_assert(offsetof(GpuLight, position) == 16 && offsetof(GpuLight, direction) == 32 && offsetof(GpuLight, color) == 48,
              "les vec3 de LightStruct sont alignés sur 16 octets");
static_assert(offsetof(GpuLight, strength) == 60 && offsetof(GpuLight, outerCone) == 64 && offsetof(GpuLight, b) == 76,
              "strength suit color à l'offset 60 (std430), puis les quatre flottants des cônes");

// G1420 : définition des programmes de maillage sans le calcul des lumières de surface (area_lights.glsl), donnée par
// `SceneRenderer::shaderDefines()` tant qu'aucune n'a été ajoutée à la scène (`LightManager::hadAreaLight`).
inline constexpr const char *kNoAreaLightsDefine = "OROSMO_NO_AREA_LIGHTS";

// G1421 : `GpuLight::reach` d'une ambiante ou d'une directionnelle : son carré tient dans un float.
inline constexpr float kGpuEndlessReach = 1.0e18f;

struct GpuLightHeader
{
    std::int32_t size;
    std::int32_t first;     // G1361 : rang de la première lumière qui éclaire (`size` : aucune) ; la suite par GpuLight::next
    std::int32_t firstArea; // G1361 : rang de la première lumière de surface de cette suite, qui finit par elles (`size` : aucune)
    std::int32_t firstUnshadowedArea; // G1400 : première lumière de surface sans ombre : elles ferment la suite (`size` : aucune)
    float ambientColor[4];
    float ambientStrength;
    std::int32_t firstLocal;  // G1470 : première ponctuelle ou projecteur sans ombre de la suite, juste avant `firstArea` (égal : aucune)
    std::int32_t localGroups; // G1473 : groupes de quatre de ces lumières (GpuLightGroup), rangés après la dernière lumière
    float pad1;
};
static_assert(sizeof(GpuLightHeader) == 48, "la table LTC (REN-42), puis le tableau de lumières, commencent à l'offset 48");
static_assert(offsetof(GpuLightHeader, first) == 4 && offsetof(GpuLightHeader, firstArea) == 8 &&
                  offsetof(GpuLightHeader, firstUnshadowedArea) == 12 && offsetof(GpuLightHeader, ambientColor) == 16 &&
                  offsetof(GpuLightHeader, ambientStrength) == 32 && offsetof(GpuLightHeader, firstLocal) == 36 &&
                  offsetof(GpuLightHeader, localGroups) == 40,
              "LightBlock std430 : int size (0), first (4), firstArea (8), firstUnshadowedArea (12), vec4 AmbientLightColor (16), float "
              "AmbientLightStrength (32), int firstLocal (36), int localGroups (40)");
static_assert(sizeof(GpuLightHeader) % 16 == 0 && sizeof(GpuLight) % 16 == 0,
              "std430 : le tableau de LightStruct (alignement 16, celui de ses vec3) commence et avance par multiples de 16");
static_assert(offsetof(GpuLight, type) == 0 && offsetof(GpuLight, innerCone) == 68 && offsetof(GpuLight, a) == 72,
              "LightStruct std430 : type (0), cônes (64, 68), atténuation a (72), b (76)");

// G1473 : quatre lumières locales à tester d'un coup : leur position et le carré de leur `reach`, sans lire les lumières. Mêmes octets
// qu'une case du tableau des lumières (LightStruct), où les shaders la lisent, aux rangs `size` et suivants.
struct GpuLightGroup
{
    float pad0[4];
    float bounds0[4]; // position, reach² (0 : place vide) ; LightStruct : position, reach
    float bounds1[4]; // direction, pad2
    float bounds2[4]; // color, strength
    float ranks[4];   // rang de chaque lumière, exact en flottant sous 2^24 ; outerCone, innerCone, a, b
    float bounds3[4]; // axis, halfWidth
    float pad1[4];
};
static_assert(sizeof(GpuLightGroup) == sizeof(GpuLight) && offsetof(GpuLightGroup, bounds0) == offsetof(GpuLight, position) &&
                  offsetof(GpuLightGroup, bounds1) == offsetof(GpuLight, direction) &&
                  offsetof(GpuLightGroup, bounds2) == offsetof(GpuLight, color) &&
                  offsetof(GpuLightGroup, ranks) == offsetof(GpuLight, outerCone) &&
                  offsetof(GpuLightGroup, bounds3) == offsetof(GpuLight, axis),
              "un groupe de quatre lumières se lit avec les champs d'une LightStruct");

// REN-42 : table LTC des lumières de surface (area_light.hpp), entre l'en-tête et le tableau des lumières : `ltcTable` de
// light_block.glsl, kLtcTableSize² cases de deux vec4. Le tableau des lumières commence à kLightArrayOffset.
inline constexpr std::uint32_t kLtcTableSize = 32;
inline constexpr std::size_t kLtcTableFloats = std::size_t{kLtcTableSize} * kLtcTableSize * 8;
inline constexpr std::size_t kLightTableOffset = sizeof(GpuLightHeader);
inline constexpr std::size_t kLightArrayOffset = kLightTableOffset + kLtcTableFloats * sizeof(float);
static_assert(kLightArrayOffset % 16 == 0, "std430 : le tableau de LightStruct commence sur un multiple de 16");

// G1361 : type d'un pavé dans le tampon GPU seulement (light_block.glsl) : les six rectangles à une face d'un objet lumineux
// (glow_light.hpp), réunis à l'envoi. Un point n'en voit que trois au plus, et chaque lumière parcourue coûte même si elle n'apporte rien.
inline constexpr std::int32_t kGpuBoxLight = 7;
// Les six lumières qui commencent à `faces[0]` sont-elles les faces d'un même pavé (par paires opposées, mêmes couleur et intensité, sans
// ombre) ? Si oui, `out` reçoit sa disposition GPU (hors `next`).
bool boxLightFromFaces(std::span<const Light> faces, GpuLight &out) noexcept;
// Disposition GPU des lumières. Une lumière qui n'éclaire pas en temps réel (`resolveShadowBehavior`) est vide (type 0) ; les rangs ne
// changent pas (les ombres et les clusters désignent une lumière par son rang). `next` chaîne celles qui éclairent (une portée nulle
// n'éclaire rien) : ambiantes, directionnelles et lumières locales ombrées en temps réel, puis les ponctuelles et projecteurs sans ombre
// (G1470), puis les lumières de surface ombrées, puis celles sans ombre (G1400) ; `header` : seulement `size` et les rangs `first*`.
// `shadows` : des ombres en temps réel sont dessinées (LightManager::setRealtimeShadows) ; sinon aucune lumière n'en a.
void packLights(std::span<const Light> lights, BakedLightingState baked, bool shadows, GpuLightHeader &header, std::vector<GpuLight> &out);
// G1473 : ajoute à la suite de `lights` (packLights) des groupes de quatre (GpuLightGroup) des ponctuelles et projecteurs sans ombre, dans
// l'ordre de la chaîne, et écrit leur nombre dans `header.localGroups`.
void appendLightGroups(GpuLightHeader &header, std::vector<GpuLight> &lights);

class LightManager
{
  public:
    LightManager() = default;
    ~LightManager() = default;
    LightManager(const LightManager &) = delete;
    LightManager &operator=(const LightManager &) = delete;
    LightManager(LightManager &&) noexcept = default;
    LightManager &operator=(LightManager &&) noexcept = default;

    static core::Result<LightManager> create(rhi::Device &device, std::uint32_t initialCapacity = 16);

    void setAmbientLight(const glm::vec3 &color, float strength);
    void resetAmbientLight();
    void addLight(const Light &light);
    void addLights(const std::vector<Light> &lights);
    // Seule façon de modifier une lumière existante (marque le tampon à renvoyer) ; kOutOfRange pour un index périmé.
    core::Result<> setLight(std::size_t index, const Light &light);
    void removeLight(std::size_t index);
    void removeLight(const Light &light); // premier élément égal
    // Lecture seule : une modification par référence contournerait `dirty_` (le GPU garderait l'ancienne valeur). Nul si hors limites.
    const Light *light(std::size_t index) const noexcept { return index < lights_.size() ? &lights_[index] : nullptr; }
    const std::vector<Light> &lights() const noexcept { return lights_; }
    const Light &ambient() const noexcept { return ambient_; }

    // Envoie les changements au GPU (agrandit le tampon au besoin ; le handle change alors : relire `buffer()`).
    core::Result<> upload();

    // G1420 : une lumière de surface a été ajoutée au moins une fois (même retirée, éteinte ou cuite depuis) : les programmes de maillage
    // contiennent leur calcul (SceneRenderer::shaderDefines). Ne redevient jamais faux : pas de recompilation à chaque aller-retour.
    bool hadAreaLight() const noexcept { return hadAreaLight_; }
    // G1364 : une lumière de surface au moins a une ombre en temps réel (ShadowFeature::shaderDefines) ; une lumière cuite chargée : non.
    bool areaLightShadows() const noexcept;
    // G1380 : lumières de surface qui éclairent en temps réel et n'ont pas d'ombre (SceneRenderer::setHalfAreaLights), comptées comme le
    // GPU les parcourt : un pavé lumineux (six rectangles) compte pour une.
    std::uint32_t unshadowedAreaLightCount() const noexcept;
    // G1470 : ponctuelles et projecteurs qui éclairent en temps réel et n'ont pas d'ombre (même usage).
    std::uint32_t unshadowedLocalLightCount() const noexcept;
    // G1400 : faux si aucun plugin d'ombres (ShadowFeature) ne lit ces lumières : une lumière qui demande une ombre est alors rangée avec
    // celles qui n'en ont pas. Vrai par défaut (prudent). Marque le tampon à renvoyer.
    void setRealtimeShadows(bool drawn) noexcept;
    bool realtimeShadows() const noexcept { return realtimeShadows_; }

    const GpuBuffer &buffer() const noexcept { return buffer_; }
    bool dirty() const noexcept { return dirty_; }

    // M10 L7 (REN-16) : état de l'éclairage précalculé (défaut kNone : comme avant). kLoaded : les lumières Baked (Static ou
    // Stationary en `ShadowMode::kBaked`) partent comme des lumières vides (aucun apport ni coût en temps réel) ; kBaking : les
    // lumières Dynamic aussi (elles ne sont pas cuites). Lu aussi par `ShadowFeature`. Marque le tampon à renvoyer.
    void setBakedLighting(BakedLightingState state) noexcept;
    BakedLightingState bakedLighting() const noexcept { return baked_; }

  private:
    void changed() noexcept; // tampon à renvoyer, comptes à refaire

    std::vector<Light> lights_;
    Light ambient_ = ambientLight(glm::vec3(1.0f), 0.0f);
    GpuBuffer buffer_;
    std::uint32_t capacity_ = 0;
    bool dirty_ = true;
    bool tableWritten_ = false; // REN-42 : table LTC écrite dans ce tampon (une fois par tampon)
    BakedLightingState baked_ = BakedLightingState::kNone;
    bool realtimeShadows_ = true;                           // G1400
    bool hadAreaLight_ = false;                             // G1420
    mutable std::optional<std::uint32_t> unshadowedAreas_;  // unshadowedAreaLightCount, tant que rien ne change
    mutable std::optional<std::uint32_t> unshadowedLocals_; // unshadowedLocalLightCount
};

} // namespace orosmo::renderer
