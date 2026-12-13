// REN-42 (M10 L2) : lumières de surface, rectangle et disque, dans le forward et le forward+ clusterisé.
//
// Éclairage : Linearly Transformed Cosines (Heitz, Dupuy, Hill, Neubelt, SIGGRAPH 2016). Le diffus est l'intégrale exacte du
// cosinus sur le polygone de la lumière (facteur de forme lambertien) ; le spéculaire GGX intègre le même polygone transformé par
// l'inverse d'une matrice lue dans `kLtcTable` (rugosité × angle de vue), multiplié par la norme et le terme de Fresnel de la table.
// Le polygone est coupé à l'horizon du point éclairé (Sutherland-Hodgman) avant l'intégration des arêtes. Un disque est intégré
// comme un polygone régulier à kDiskLightSides côtés de même aire.
//
// Unités : `intensity` est l'éclairement qu'une surface blanche mate recevrait d'une lumière de cette intensité qui remplirait tout son
// ciel ; une surface blanche mate éclairée reçoit donc intensité × facteur de forme (dans [0, 1]), et une lumière infinie éclaire
// comme un soleil (`directionalLight`) de même intensité au zénith. La portée (`range`) est mesurée depuis la surface de la lumière
// (sphère englobante) : au-delà, elle n'éclaire plus rien (fenêtre (1 - (d / portée)⁴)², comme les ponctuelles) et le forward+
// l'écarte des clusters.
//
// Ombres : approchées par l'ombre d'un projecteur placé au centre, dans l'axe de la normale, demi-angle kAreaShadowHalfAngle
// (ShadowFeature) ; ni pénombre selon la taille, ni ombre hors de ce cône, ni ombre derrière une lumière double face (GAPS).
//
// Références CPU (tests) de shaders/rhi/area_lights.glsl : mêmes formules, même table, même ordre des sommets.
#pragma once

#include "orosmo/renderer/light.hpp"

#include <glm/glm.hpp>

#include <array>
#include <span>
#include <vector>

namespace orosmo::renderer
{

struct RectLightDesc
{
    glm::vec3 position{0.0f};               // centre
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; // sens de propagation : normale de la face qui éclaire
    glm::vec3 widthAxis{1.0f, 0.0f, 0.0f};  // sens de la largeur ; rendu perpendiculaire à `direction` (ou choisi s'il lui est parallèle)
    float width = 1.0f;                     // m
    float height = 1.0f;                    // m
    glm::vec3 color{1.0f};
    float intensity = 1.0f; // voir l'en-tête : une lumière infinie éclaire comme un soleil de même intensité
    float range =
        10.0f; // m depuis la surface ; infinie (ou NaN) : jamais coupée. Comme PointLightDesc::range, liée à la couleur et à l'intensité
    bool twoSided = false; // éclaire aussi du côté opposé à `direction`
};

struct DiskLightDesc
{
    glm::vec3 position{0.0f};
    glm::vec3 direction{0.0f, -1.0f, 0.0f};
    float radius = 0.5f; // m
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 10.0f;
    bool twoSided = false;
};

// Tailles négatives ou non finies ramenées à 0 (la lumière n'éclaire alors rien) ; `direction` nulle : (0, -1, 0).
Light rectLight(const RectLightDesc &desc);
Light diskLight(const DiskLightDesc &desc);

constexpr bool isAreaLight(LightType type) noexcept { return type == LightType::kRect || type == LightType::kDisk; }

// Un disque est intégré comme ce polygone régulier, de même aire : rayon circonscrit = rayon × kDiskPolygonScale.
inline constexpr int kDiskLightSides = 16;
inline constexpr float kDiskPolygonScale = 1.0130015f; // sqrt(π / (8 sin(π / 8)))
inline constexpr int kAreaLightMaxVertices = kDiskLightSides;
// Ombre approchée : demi-angle du projecteur placé au centre (degrés : 75).
inline constexpr float kAreaShadowHalfAngle = 1.3089969f;

// Sommets (monde) de la surface : 4 pour un rectangle, kDiskLightSides pour un disque ; vide pour un autre type. Ordre : l'intégrale
// est positive vue depuis la face éclairée (devant `direction`), négative derrière.
std::vector<glm::vec3> areaLightPolygon(const Light &light);
// Rayon de la sphère englobante (centre `position`) : demi-diagonale.
float areaLightBoundingRadius(const Light &light) noexcept;
// Portée depuis la surface (m) : `lightRange` de la lumière (codée dans `a`, comme une ponctuelle).
float areaLightRange(const Light &light) noexcept;
// Fenêtre de portée au point (1 au contact, 0 à partir de la portée) : distance au centre moins le rayon englobant.
float areaLightWindow(const Light &light, const glm::vec3 &point) noexcept;
// Borne de culling du forward+ (light_clusters.comp) contre une boîte [lo, hi] du même repère : sphère (centre, portée + rayon
// englobant), et pour une lumière à une face, demi-espace devant la surface.
bool areaLightTouchesBox(const Light &light, const glm::vec3 &lo, const glm::vec3 &hi) noexcept;

// ── LTC ──
struct LtcCoefficients
{
    glm::mat3 inverse{1.0f}; // repère local (x vers la vue, z normale) -> cosinus
    float norm = 0.0f;       // ∫ BRDF GGX cos, Fresnel = 1
    float fresnel = 0.0f;    // ∫ BRDF GGX cos (1 - v·h)⁵
};
// Table lue bilinéairement comme dans le shader : rugosité perceptuelle dans [0, 1], cosinus de la vue dans [0, 1].
LtcCoefficients ltcCoefficients(float roughness, float cosTheta) noexcept;
// Intégrale normalisée (dans [0, 1]) du cosinus sur le polygone `points` (relatifs au point éclairé, déjà transformés dans
// l'espace du cosinus), coupé à l'horizon z = 0. Négative si le polygone est vu de dos ; `twoSided` : valeur absolue, sinon max(·, 0).
float ltcIntegrate(std::span<const glm::vec3> points, bool twoSided) noexcept;
// Facteur de forme lambertien de la lumière au point (normale unitaire) : diffus = albedo × intensité × facteur de forme.
float areaLightFormFactor(const Light &light, const glm::vec3 &point, const glm::vec3 &normal) noexcept;
// Intégrale LTC du lobe GGX (sans norme ni Fresnel) : spéculaire = intégrale × (F0 (norme - fresnel) + fresnel) × intensité.
float areaLightSpecularIntegral(const Light &light, const glm::vec3 &point, const glm::vec3 &normal, const glm::vec3 &toEye,
                                float roughness) noexcept;

// Données de la table : kLtcTableSize² cases (vue t, rugosité a) à l'indice t × kLtcTableSize + a, de huit flottants : inverse
// normalisée (m00, m20, m02, m22), norme, Fresnel, 0, 0. Générée par tools/ltc_fit.py (src/renderer/ltc_table.cpp).
extern const std::array<float, kLtcTableFloats> kLtcTable;

} // namespace orosmo::renderer
