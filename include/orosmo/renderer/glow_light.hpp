// REN-43 (M10 L5) : objets lumineux qui éclairent. Un objet qui luit (émission de son matériau, lueur `Mesh::setGlow`) peut
// éclairer les autres : sa forme est approchée par des lumières ordinaires (lumières de surface de REN-42, ponctuelles), calculées
// ici sur le CPU à partir de la forme, de sa place dans le monde et de son émission. Choix et suivi par objet : `app::MeshRenderer`
// et `app::AnimatedModelComponent` (`glowLights`), dans `app::SceneRenderSystem`.
//
// Unités : `emission` est la radiance linéaire affichée par l'objet (couleur × force de la lueur, ce que `mesh.frag` ajoute à sa
// couleur). Une surface blanche mate qui verrait cette émission remplir tout son ciel recevrait `emission` : c'est exactement
// l'intensité d'une lumière de surface (area_light.hpp), qui donne donc couleur × force × facteur de forme (l'aire et la distance
// sont dans le facteur de forme). Une sphère lambertienne de rayon r éclaire comme une ponctuelle en son centre, en r² / d²
// (résultat classique, exact tant que la sphère est entière au-dessus de l'horizon du point éclairé) : une ponctuelle de même aire
// (r = √(aire / 4π)) remplace donc une sphère sans erreur sur le diffus, et un objet quelconque de façon approchée.
//
// Formes (repère local de `transform`, `bounds` : boîte de la forme, taille propre comprise) :
//   kPlane  : rectangle de la boîte en X et Z, normale locale +Y (MeshBuilder::addPlane) ; deux faces si `twoSided`.
//   kDisk   : disque inscrit dans la boîte en X et Z (rayon de même aire), normale +Y ; deux faces si `twoSided`.
//   kBox    : pavé de la boîte, un rectangle par face non vide, tourné vers l'extérieur (au plus six lumières).
//   kSphere : ellipsoïde inscrit dans la boîte : une ponctuelle en son centre, de même aire.
//   kAuto   : boîte plate (une épaisseur sous 1/1000 de la plus grande) : rectangle à deux faces ; sinon ponctuelle au centre de la
//             boîte, de l'aire `area` (aire du maillage, `Mesh::localArea`) ou, sans elle, de l'aire de la boîte.
//   kPoint  : ponctuelle à l'origine de `transform`, de l'aire `area` (m², déjà dans le monde) : modèles à plusieurs maillages.
//
// L'objet ne s'éclaire pas lui-même : chaque lumière de surface est une face simple posée kGlowLightOffset devant la surface,
// tournée vers l'extérieur (une forme à deux faces en a deux, dos à dos) ; un point de l'objet est donc derrière elle (apport
// nul). Une ponctuelle au centre d'une forme convexe (sphère) n'éclaire que l'intérieur de sa surface (N · L < 0). Les lumières
// faites ici ne projettent pas d'ombre (`ShadowMode::kNone`) : ni l'objet ni les autres n'arrêtent leur lumière (GAPS).
//
// Budget : `glowLights` donne au plus `budget` lumières à un ensemble de sources, par puissance (max(émission) × aire)
// décroissante, à égalité dans l'ordre donné : chaque source reçoit d'abord une lumière, puis la forme complète si le reste du
// budget le permet ; sinon une ponctuelle de même aire (repli) ; au-delà du budget, plus rien (sources « écartées »).
#pragma once

#include "orosmo/renderer/culling.hpp"
#include "orosmo/renderer/light.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::renderer
{

enum class GlowShape : std::uint8_t
{
    kAuto,
    kPlane,
    kDisk,
    kBox,
    kSphere,
    kPoint,
};

struct GlowSource
{
    GlowShape shape = GlowShape::kAuto;
    glm::mat4 transform{1.0f}; // repère local -> monde
    Aabb bounds{};             // boîte locale de la forme (ignorée par kPoint)
    float area = 0.0f;         // aire émissive : locale (kAuto), monde (kPoint) ; ≤ 0 : celle de la boîte (kAuto)
    glm::vec3 emission{0.0f};  // radiance linéaire ; composantes négatives ou non finies : 0
    bool twoSided = false;     // kPlane, kDisk : les deux faces émettent
};

// Budget par défaut du système de rendu de la scène (lumières faites pour tous les objets lumineux d'une image).
inline constexpr std::uint32_t kDefaultGlowLightBudget = 32;
// Distance (m) entre une surface lumineuse et la lumière qui la remplace : kGlowLightOffset × (1 + demi-taille la plus grande).
inline constexpr float kGlowLightOffset = 1.0e-3f;
// Ponctuelle de rayon r : atténuation 1 / (1 + (d / (kGlowPointSoftening r))²), à 1 % près de r² / d² dès la surface (d ≥ r).
inline constexpr float kGlowPointSoftening = 0.1f;

// Aire émissive dans le monde (m²) : deux fois celle d'une face pour une forme à deux faces ; 0 si la forme est vide.
float glowArea(const GlowSource &source) noexcept;
// Puissance de tri du budget : max(émission) × glowArea.
float glowPower(const GlowSource &source) noexcept;
// Nombre de lumières de la forme complète (0 : rien n'émet ou forme vide ; 1 à 6).
std::uint32_t glowLightCount(const GlowSource &source) noexcept;
// Ajoute à `out` la forme complète (`full`) ou une ponctuelle de même aire au centre ; rend le nombre de lumières ajoutées.
std::uint32_t appendGlowLights(const GlowSource &source, bool full, std::vector<Light> &out);
// Ponctuelle au centre de la forme, de même aire (repli du budget, kSphere, kPoint, kAuto épais).
Light glowPointLight(const glm::vec3 &center, float area, const glm::vec3 &emission);

struct GlowLightStats
{
    std::uint32_t sources = 0; // sources qui émettent
    std::uint32_t lights = 0;  // lumières ajoutées
    std::uint32_t reduced = 0; // sources ramenées à une ponctuelle faute de budget
    std::uint32_t dropped = 0; // sources sans lumière (budget épuisé)
};
// Toutes les sources, dans la limite de `budget` lumières (voir l'en-tête) ; ajoutées à la fin de `out`.
GlowLightStats glowLights(std::span<const GlowSource> sources, std::uint32_t budget, std::vector<Light> &out);

} // namespace orosmo::renderer
