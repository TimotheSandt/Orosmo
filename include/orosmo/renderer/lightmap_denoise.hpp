// M10 L7c-5 (REN-16, A138) : finition des lightmaps sur CPU, après le traceur (lightmap_tracer.hpp) : débruitage à-trous de la
// lumière indirecte, puis dilatation (« dilation » d'Unity) des texels invalides et des bords des charts. Aucun appel au GPU.
//
// Chaîne : atlas et texel G-buffer (lightmap_atlas.hpp, L7c-2) → `LightmapTracer::bake` (L7c-3, L7c-4 ; sorties `radiance`,
// `validity`, `indirect`, `indirectVariance`) → `lightmapTexels` (points rangés dans les pages) → `denoiseLightmap` →
// `dilateLightmap` (`finishLightmap` fait les deux). Le débruitage passe AVANT la dilatation : il ne lit que des texels sûrs, et
// la dilatation recopie ensuite des valeurs déjà débruitées dans les bords (sinon le bord, non filtré, ne raccorderait pas).
//
// Frontière : un texel appartient au couple (objet, chart) de `LightmapGBuffer::objects` et `charts`. Ni le filtre ni la
// dilatation ne lisent un texel d'un autre couple : la lumière ne traverse jamais une couture entre deux charts ni entre deux
// objets (même si elles se touchent dans la page). Un texel partagé par deux charts (`kLightmapTexelShared`, point peut-être pris
// sur l'autre chart) n'est jamais une source.
//
// Débruitage (décision A138 : filtre maison, pas d'OIDN) : transformée en ondelettes à trous (Dammertz et al. 2010), avec les
// poids d'arêtes de SVGF (Schied et al. 2017). `denoiseIterations` passes ; la passe i lit les 5 × 5 texels distants de
// 2^i texels (1, 2, 4, 8…), noyau B3-spline (1/16, 1/4, 3/8, 1/4, 1/16) en x et en y, multiplié par :
//   - normale : max(0, n·n')^denoiseNormalPower ;
//   - position (écart au plan du texel) : exp(-|n·(x' - x)| / (denoisePositionSigma |x' - x|)) : un voisin dans le plan du texel
//     compte, un voisin au-dessus ou en dessous (pli d'une chart) non ; ce rapport ne dépend pas de l'échelle de la scène ;
//   - luminance, si la variance est connue : exp(-|l - l'| / (denoiseLuminanceSigma √g + 1e-6)), g = variance filtrée par un
//     noyau gaussien 3 × 3 de la même chart ; la variance suit le filtre : V' = Σ w² V / (Σ w)² (SVGF) ;
//   - 0 pour un texel d'un autre couple (objet, chart), invalide, partagé ou hors de la page.
// Poids normalisés (Σ w v / Σ w) : la moyenne d'une surface uniforme est gardée ; un texel sans voisin utilisable garde sa valeur.
// Réglages par défaut (Medium : 2 passes, σl = 2 ; Preview 3, High 1) : les plus petites erreurs contre une référence à 1024
// chemins sur la boîte de Cornell (sans le poids de luminance, l'erreur triple : les vrais dégradés sont aplatis).
//
// Pourquoi l'indirect seul : le direct (L7c-3) est un « ratio estimator » exact et sans bruit hors de la pénombre ; seule la
// pénombre est un peu bruitée. Le filtrer flouterait les ombres nettes (le noyau atteint 2 (2^n - 1) texels : 6 en Medium, 14 en
// Preview) sans rien gagner ailleurs, et la luminance n'arrêterait pas le flou d'une ombre nette sans variance du direct.
// L'indirect, lui, est basse fréquence et porte presque tout le bruit (chemins, roulette russe, émission vue par les rebonds,
// G1025). Valeur finale d'un texel : (radiance - indirect) + indirect débruité.
//
// Dilatation : passes de Jacobi (chaque passe lit l'état de la précédente) sur les 8 voisins ; poids 2 pour un voisin par une
// arête, 1 par un coin. Un texel invalide d'une chart (point dans un objet, `validity` = 0 : « Backface Tolerance ») prend la
// moyenne de ses voisins déjà remplis de la même chart, passe après passe jusqu'à ce qu'il n'y ait plus rien à remplir ; un
// texel vide (hors des charts : marge des UV2 et `padding` entre deux rectangles) prend celle d'UNE chart voisine (la plus
// présente autour de lui ; égalité : le plus petit couple (objet, chart)), pendant `gutterPasses` passes au plus (`padding` dans
// `finishLightmap`). Une valeur sûre n'est jamais réécrite ; un texel vide rempli appartient ensuite à la chart choisie.
//
// Déterminisme (règle 9) : chaque texel est calculé seul, à partir de l'état de la passe précédente, dans un ordre fixe des
// voisins ; sommes en double ; + - × ÷ et sqrt seulement (exp en polynôme et carrés successifs, écrit ici) : mêmes octets avec 1
// ou N threads et sur toutes les plateformes (somme figée dans tests/renderer/lightmap_denoise_tests.cpp).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/lightmap_atlas.hpp"
#include "orosmo/renderer/lightmap_settings.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::core
{
class TaskSystem;
}

namespace orosmo::renderer
{

// Valeurs des texels, rangées comme les pages du G-buffer (`LightmapGBuffer::texelIndex`).
struct LightmapTexels
{
    std::uint32_t pageSize = 0;
    std::uint32_t pageCount = 0;
    std::vector<glm::vec3> radiance;     // irradiance / π totale (direct + indirect) ; 0 hors des charts
    std::vector<glm::vec3> indirect;     // part indirecte ; vide : non fournie (pas de débruitage possible)
    std::vector<float> indirectVariance; // variance de la luminance de `indirect` ; vide : pas de poids de luminance
    std::vector<std::uint8_t> valid;     // 1 : valeur sûre (texel du G-buffer et point valide) ; 0 : invalide ou vide
};

// Range les sorties du traceur (une case par point, `gbuffer.points[i]` au texel `gbuffer.texels[i]`) dans les pages.
// `validity`, `indirect`, `indirectVariance` facultatifs (vides). kInvalidArgument : `radiance` (ou un tableau non vide) d'une
// autre taille que `gbuffer.points`, G-buffer incohérent (tableaux de tailles différentes de pageCount × pageSize²).
core::Result<LightmapTexels> lightmapTexels(const LightmapGBuffer &gbuffer, std::span<const glm::vec3> radiance,
                                            std::span<const std::uint8_t> validity = {}, std::span<const glm::vec3> indirect = {},
                                            std::span<const float> indirectVariance = {});

// Débruite `texels.indirect` (filtre à-trous de l'en-tête, `denoiseIterations` passes) et met à jour `radiance` des texels sûrs ;
// `indirectVariance` devient la variance filtrée. Ne fait rien si `settings.denoise` est faux. Texels répartis par lignes sur
// `tasks` (nul : thread appelant). kInvalidArgument : réglages hors bornes, `texels` d'une autre taille que `gbuffer`, `indirect`
// vide alors que `denoise` est vrai.
core::Result<> denoiseLightmap(const LightmapGBuffer &gbuffer, LightmapTexels &texels, const LightmapSettings &settings,
                               core::TaskSystem *tasks = nullptr);

// Bilan de la dilatation.
struct LightmapDilation
{
    std::uint32_t passes = 0;         // passes qui ont rempli au moins un texel
    std::size_t invalidFilled = 0;    // texels invalides des charts remplis par leurs voisins
    std::size_t invalidLeft = 0;      // texels invalides sans voisin sûr dans leur chart (gardent la valeur du traceur)
    std::size_t gutterFilled = 0;     // texels vides (bords des charts, padding) remplis
};

// Dilate `texels.radiance` (règles de l'en-tête) : texels invalides des charts jusqu'au bout, texels vides pendant `gutterPasses`
// passes au plus (0 : aucun). `valid` n'est pas modifié. kInvalidArgument : `texels` d'une autre taille que `gbuffer`.
core::Result<LightmapDilation> dilateLightmap(const LightmapGBuffer &gbuffer, LightmapTexels &texels, std::uint32_t gutterPasses,
                                              core::TaskSystem *tasks = nullptr);

// `denoiseLightmap` (si `settings.denoise`) puis `dilateLightmap` avec `settings.padding` passes pour les bords.
core::Result<LightmapDilation> finishLightmap(const LightmapGBuffer &gbuffer, LightmapTexels &texels, const LightmapSettings &settings,
                                              core::TaskSystem *tasks = nullptr);

} // namespace orosmo::renderer
