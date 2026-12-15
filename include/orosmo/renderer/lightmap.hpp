// M10 L7c-6 (REN-16, A138) : données des lightmaps cuites (`LightmapData`), empreinte de la scène et cuisson de bout en bout
// (`bakeLightmaps`). Aucun appel au GPU : le rendu est dans lightmap_feature.hpp, le fichier dans baked_lighting.hpp (OGBL v2).
//
// Chaîne de `bakeLightmaps` : atlas (`buildLightmapAtlas`, L7c-2) → texel G-buffer (`rasterizeLightmapGBuffer`) → traceur
// (`LightmapTracer::bake`, L7c-3 et L7c-4) → débruitage et dilatation (`finishLightmap`, L7c-5) → pages RGBA16F.
//
// Contenu d'un texel : irradiance / π (RGB linéaire, comme les sondes de L6 et L7 : diffus = albédo × valeur), selon le mode de
// chaque lumière (noms d'Unity, `LightBakeRole` de shadows.hpp) :
//   - Baked (`kFull`) : lumière directe et rebonds ;
//   - Mixed (`kIndirect`) : rebonds seulement (le direct et l'ombre restent en temps réel) ;
//   - Realtime (`kNone`) : rien ;
//   - ciel (`LightmapSky`, ambiante comprise), occulté, et émission des matériaux vue par les rebonds : toujours.
// Avec au moins une lumière Mixed, le traceur passe deux fois : toutes les lumières cuites (on garde les rebonds), puis les Baked
// seules sans rebond (on garde le direct) ; texel = direct des Baked et du ciel + rebonds de toutes.
//
// Pages : RGBA16F (décision A138, pas de RGB9E5), toutes de `pageSize` texels de côté, au plus `kMaxLightmapPages` (l'index de
// page d'un dessin tient sur 8 bits du bloc du modèle, 0 = pas de lightmap). Texel (page, x, y) aux 4 demi-flottants d'indice
// ((page × pageSize + y) × pageSize + x) × 4 ; ligne 0 = v nul, envoyée telle quelle au GPU (aucun retournement) ; alpha : 1 pour
// un texel d'une chart, 0 hors des charts (bords dilatés compris ; le shader ne lit pas l'alpha).
//
// Empreinte de la scène (section « SCNH » du fichier, couvre une partie de G976) : par objet, un hachage FNV-1a de sa géométrie en
// espace objet (positions, normales, UV2, index : valeurs lues des assets, exactes sur toutes les plateformes), ses compteurs, sa
// transformation, son échelle et sa résolution de lightmap. La comparaison (`lightmapFingerprintMismatch`) est exacte pour la
// géométrie et tolérante pour la transformation (une rotation passe par sin et cos de la libm, qui diffèrent d'un ulp entre
// plateformes : un hachage de la matrice refuserait à tort une cuisson faite sur une autre machine). Une scène qui ne correspond
// pas ne lit pas les lightmaps (`applyLightmaps`, lightmap_feature.hpp) : avertissement et retour aux sondes de L7.
//
// Déterminisme (règle 9) : mêmes entrées, mêmes octets, avec 1 ou N threads et sur toutes les plateformes (conversion en
// demi-flottant écrite ici, arrondi au plus proche pair ; aucune fonction de la libm).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/lightmap_atlas.hpp"
#include "orosmo/renderer/lightmap_denoise.hpp"
#include "orosmo/renderer/lightmap_settings.hpp"
#include "orosmo/renderer/lightmap_tracer.hpp"
#include "orosmo/renderer/shadows.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace orosmo::core
{
class TaskSystem;
}

namespace orosmo::renderer
{

inline constexpr std::uint32_t kMaxLightmapPages = 255; // pages d'un jeu de lightmaps (index de page sur 8 bits, 0 réservé)

// Demi-flottant (IEEE binary16) de `value`, arrondi au plus proche pair ; négatif, NaN : 0 ; au-delà de 65504 : 65504.
std::uint16_t lightmapHalf(float value) noexcept;
// Valeur d'un demi-flottant (exacte).
float lightmapHalfValue(std::uint16_t half) noexcept;

// Empreinte d'un objet cuit (voir l'en-tête).
struct LightmapObjectFingerprint
{
    std::uint64_t geometry = 0; // FNV-1a des positions, normales, UV2 et index (espace objet ; -0 haché comme +0)
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    glm::mat4 transform{1.0f};
    float lightmapScale = 1.0f;
    std::uint32_t resolution = 0;
};

struct LightmapSceneFingerprint
{
    std::vector<LightmapObjectFingerprint> objects; // dans l'ordre des instances de la cuisson
};

// Empreinte des instances statiques d'une scène (les mêmes, dans le même ordre, à la cuisson et au chargement).
LightmapSceneFingerprint lightmapSceneFingerprint(std::span<const LightmapAtlasInstance> instances);

// Vide si `scene` est la scène de `baked` ; sinon la première différence, en anglais (pour le journal) : nombre d'objets,
// géométrie, compteurs, résolution d'un objet (exacts), échelle ou transformation (écart relatif au plus `tolerance` par valeur).
std::string lightmapFingerprintMismatch(const LightmapSceneFingerprint &baked, const LightmapSceneFingerprint &scene,
                                        float tolerance = 1e-4f);

// Place d'un objet dans les pages : UV de la page = UV2 × scaleOffset.xy + scaleOffset.zw (`unity_LightmapST`).
struct LightmapObject
{
    std::uint32_t page = 0;
    glm::vec4 scaleOffset{1.0f, 1.0f, 0.0f, 0.0f};
};

// Lightmaps cuites d'une scène (voir l'en-tête).
struct LightmapData
{
    std::uint32_t pageSize = 0;
    std::uint32_t pageCount = 0;
    std::vector<std::uint16_t> texels;   // RGBA16F : pageCount × pageSize² × 4 demi-flottants
    std::vector<LightmapObject> objects; // un par instance, dans l'ordre de la cuisson
    LightmapSceneFingerprint fingerprint;

    // Tailles dans les bornes (pageSize de 1 à 16384, pageCount de 1 à kMaxLightmapPages), `texels` de la bonne longueur, pages et
    // `scaleOffset` des objets valides (finis), une empreinte par objet.
    bool consistent() const noexcept;
    // Demi-flottants de la page `page` (vide hors bornes).
    std::span<const std::uint16_t> page(std::uint32_t page) const noexcept;
};

// Valeur lue comme le GPU (filtre bilinéaire, bord répété « clamp to edge ») à l'UV2 `lightmapUv` de l'objet `object` : référence
// CPU du shader (shaders/rhi/lightmap.glsl). 0 pour un objet hors bornes ou des données incohérentes.
glm::vec3 sampleLightmap(const LightmapData &data, std::uint32_t object, const glm::vec2 &lightmapUv) noexcept;

// Ajoute à `scene` les triangles monde de `instance` (objet `object`, matériau `material`), dans l'ordre de ses index ; `uvs` :
// TEXCOORD_0 par sommet pour la texture d'albédo (vide : 0). Géométrie supposée valide (`measureLightmapInstance`).
void appendLightmapTriangles(LightmapScene &scene, const LightmapAtlasInstance &instance, std::uint32_t object, std::uint32_t material = 0,
                             std::span<const glm::vec2> uvs = {});

// Entrées de `bakeLightmaps`. Les tableaux des instances ne sont pas copiés : ils vivent pendant l'appel.
struct LightmapBakeInput
{
    // Objets qui reçoivent une lightmap (statiques, avec UV2) : `LightmapData::objects[i]` est celui de `instances[i]`.
    std::span<const LightmapAtlasInstance> instances;
    // Tout ce qui occulte ou renvoie la lumière (les instances ci-dessus et les autres objets fixes), matériaux, lumières, ciel.
    LightmapScene scene;
    // Mode de chaque lumière de `scene.lights` (même longueur, ou vide : toutes Baked). kNone (Realtime) : lumière ignorée.
    std::vector<LightBakeRole> lightRoles;
    LightmapSettings settings;
    LightmapGBufferOptions gbuffer;
};

// Bilan d'une cuisson (journal, tests).
struct LightmapBakeReport
{
    std::uint32_t pageSize = 0;
    std::uint32_t pageCount = 0;
    std::size_t texels = 0;         // texels des charts (points donnés au traceur)
    std::size_t invalidTexels = 0;  // dont invalides (« Backface Tolerance »), remplis par la dilatation
    std::size_t sharedTexels = 0;   // touchés par deux charts d'un même objet (marge des UV2 trop faible, G1036)
    std::uint32_t tracerPasses = 0; // 1, ou 2 avec au moins une lumière Mixed
    LightmapDilation dilation;
};

// Cuit les lightmaps (chaîne de l'en-tête) avec `tracer` ; `tasks` répartit l'atlas, le débruitage et la dilatation (nul : thread
// appelant ; le traceur a ses propres threads). kInvalidArgument : aucune instance, `lightRoles` d'une autre longueur que
// `scene.lights`, réglages hors bornes, erreurs de l'atlas et du traceur ; kOutOfRange : plus de `kMaxLightmapPages` pages
// (baisser `texelsPerUnit` ou monter `maxAtlasSize`).
core::Result<LightmapData> bakeLightmaps(LightmapBakeInput input, LightmapTracer &tracer, core::TaskSystem *tasks = nullptr,
                                         LightmapBakeReport *report = nullptr);

} // namespace orosmo::renderer
