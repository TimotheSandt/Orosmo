// REN-40 (M10 bis L5) : transparence indépendante de l'ordre, version pondérée (weighted blended order-independent transparency,
// McGuire et Bavoil, « Weighted Blended Order-Independent Transparency », JCGT 2(2), 2013). Désactivée par défaut : le tri des
// objets (`TransparencyMode::kSorted`, REN-32) reste le chemin par défaut. Activée par `SceneRenderer::setTransparencyMode`, elle
// remplace, pour les objets mélangés de `TransparentFeature` (kBlend, kPremultiplied, kTransmission), le dessin trié par :
//   1. une passe d'accumulation : chaque fragment ajoute (couleur prémultipliée × poids, alpha × poids) dans une cible RGBA16F
//      (mélange ONE, ONE) et multiplie la révélation (part du fond encore visible) par (1 − alpha) dans une cible R16F (mélange
//      ZERO, ONE_MINUS_SRC_COLOR) ; test de profondeur de la scène, sans écriture ;
//   2. une composition plein écran sur la couleur opaque : moyenne pondérée (accum.rgb / accum.a) posée avec l'opacité
//      1 − révélation (mélange SRC_ALPHA, ONE_MINUS_SRC_ALPHA).
// Le résultat ne dépend pas de l'ordre de dessin (sommes et produits commutatifs), au prix d'une approximation : plusieurs couches
// se mélangent en moyenne pondérée par la profondeur au lieu d'être exactement superposées. Une couche seule donne exactement le
// mélange `src × a + dst × (1 − a)` (le poids se simplifie). Les objets kAdditive restent dessinés après la composition (déjà
// indépendants de l'ordre) ; les autres modes écrivent la profondeur, avant l'accumulation, comme dans le chemin trié.
// Sans `Capabilities::independentBlend` (deux cibles au mélange différent dans un même pipeline), l'accumulation se fait en deux
// passes d'une cible chacune (`OitPasses::kTwoPasses`) : même image, géométrie dessinée deux fois.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/rhi/capabilities.hpp"
#include "orosmo/rhi/types.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <string_view>

namespace orosmo::renderer
{

// Rendu des objets mélangés (noms proches de Unreal « Translucency Sort Policy » / « OIT » et de Unity « Transparency Sort Mode »).
enum class TransparencyMode : std::uint8_t
{
    kSorted,          // défaut : tri de l'arrière vers l'avant par objet (REN-32), image inchangée
    kWeightedBlended, // OIT pondéré (REN-40) : indépendant de l'ordre, approché
};

// Organisation de l'accumulation de l'OIT.
enum class OitPasses : std::uint8_t
{
    kAuto,       // une passe si `Capabilities::independentBlend`, sinon deux
    kSinglePass, // accumulation et révélation dans la même passe (deux cibles au mélange différent : independentBlend)
    kTwoPasses,  // repli : une passe par cible, la géométrie est dessinée deux fois
};

inline constexpr rhi::Format kOitAccumulationFormat = rhi::Format::kRGBA16Float;
inline constexpr rhi::Format kOitRevealageFormat = rhi::Format::kR16Float;

// Organisation retenue pour `requested` sur ce périphérique : kSinglePass ou kTwoPasses (jamais kAuto). kSinglePass demandé sans
// `independentBlend` devient kTwoPasses (le pipeline serait refusé).
OitPasses oitPassesFor(const rhi::Capabilities &capabilities, OitPasses requested) noexcept;

// Poids d'un fragment, équation (7) de l'article : alpha × clamp(10 / (1e-5 + (|z| / 5)² + (|z| / 200)⁶), 1e-2, 3e3), `viewDepth`
// = |z| en espace vue (mètres). Décroît avec la distance : le plus proche compte davantage dans la moyenne. Même formule dans
// shaders/rhi/oit.glsl (toute modification se reporte dans les deux ; tests/renderer/oit_tests.cpp les compare).
float oitWeight(float viewDepth, float alpha) noexcept;

// Référence CPU de l'accumulation puis de la composition pour un pixel. Une couche : couleur droite (non prémultipliée), opacité,
// profondeur en espace vue. Ordre des couches indifférent.
struct OitLayer
{
    glm::vec3 color{0.0f};
    float alpha = 1.0f;
    float viewDepth = 1.0f;
};
glm::vec3 oitComposite(std::span<const OitLayer> layers, const glm::vec3 &background) noexcept;

// Noms stables (journal, réglages) : "sorted", "weighted_blended".
std::string_view transparencyModeName(TransparencyMode mode) noexcept;
core::Result<TransparencyMode> transparencyModeFromName(std::string_view name);

} // namespace orosmo::renderer
