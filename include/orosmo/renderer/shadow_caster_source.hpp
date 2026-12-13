// M10 L8c (G199, G940) : source de casters d'ombre dessinés par leur propriétaire, avec ses propres données sur le GPU (ex. une foule
// skinnée, `anim::CrowdRenderer`, qui lit ses palettes d'os). Le plugin d'ombres (`ShadowFeature::addSourceCaster`) ne connaît que des
// ÉLÉMENTS : une boîte monde (rejet par vue), une révision (cache des vues) et un éventuel groupe d'ombre dédiée ; il choisit, pour
// chaque vue, les éléments à dessiner, puis la source les dessine en un appel (instancié) par vue. Le renderer ne dépend ainsi de
// rien au-dessus de lui (couches de docs/03) : c'est `anim` qui remplit cette interface.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/culling.hpp"
#include "orosmo/renderer/pipeline_cache.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>

namespace orosmo::renderer
{

// Un élément d'une source (ex. un membre d'une foule).
struct ShadowSourceItem
{
    std::uint32_t index = 0;    // numéro de l'élément chez la source (rendu tel quel à `prepareShadowDraws`)
    Aabb worldBounds;           // boîte monde (rejet par vue d'ombre) ; invalide : jamais rejeté
    std::uint64_t revision = 0; // contenu (place, pose) : une autre valeur redessine les vues qui le contiennent (cache compris)
    // Ombre dédiée (comme `ShadowFeature::setCasterDedicated`) : groupe non nul et sphère monde qui la cadre ; 0 : ombre ordinaire.
    std::uint64_t group = 0;
    glm::vec3 center{0.0f};
    float radius = 0.0f;
};

class ShadowCasterSource
{
  public:
    virtual ~ShadowCasterSource() = default;

    // Une fois par image (`ShadowFeature::prepare`, avant toute passe), seulement s'il y a quelque chose à dessiner : les éléments de
    // TOUS les dessins de l'image, bout à bout (un dessin = une tranche). La source y envoie ses données d'instance au GPU.
    virtual core::Result<> prepareShadowDraws(std::span<const std::uint32_t> items) = 0;
    // Dans une passe d'ombre ouverte (fenêtre = la tuile de la vue) : dessine les éléments [first, first + count) de la liste donnée
    // à `prepareShadowDraws`, avec `viewProjection` (monde -> clip de la vue, profondeur [0, 1]). Lie son propre pipeline (base :
    // `shadowCasterState()`). Rend le nombre d'appels de dessin enregistrés.
    virtual core::Result<std::uint32_t> recordShadowDraws(rhi::CommandEncoder &encoder, const glm::mat4 &viewProjection, std::uint32_t first,
                                                          std::uint32_t count) = 0;
};

// État graphique des casters dans une vue d'ombre (profondeur seule D32, test « moins », écrite, aucune cible de couleur, pas de
// culling) : base du pipeline d'une source, qui ajoute ses sommets et son nom.
GraphicsState shadowCasterState();

} // namespace orosmo::renderer
