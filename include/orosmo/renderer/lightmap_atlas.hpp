// M10 L7c-2 (REN-16, A138) : atlas des lightmaps (place de chaque instance statique dans des pages) et texel G-buffer sur CPU
// (position, normale, objet et couverture de chaque texel), entrée du traceur (`LightmapTracer::bake`, L7c-3). Aucun appel au GPU.
//
// Atlas :
//   - chaque instance reçoit un carré de `size` texels dans une page d'au plus `maxAtlasSize` texels de côté. Taille choisie pour
//     que la densité réelle soit `texelsPerUnit` × `lightmapScale` texels par mètre : size = ⌈texelsPerUnit × lightmapScale ×
//     √(aire monde / aire UV2)⌉ (l'aire UV2 est la part de [0, 1]² couverte par les charts : sans elle, les marges des UV2 feraient
//     baisser la densité), bornée à [1, maxAtlasSize] ; `resolution` > 0 impose la taille (Unreal : « Overridden Light Map Res ») ;
//   - packing **skyline** maison, bottom-left (sommet le plus bas, puis le plus à gauche) : instances triées par taille décroissante
//     (tri stable : à taille égale, l'ordre des indices), chaque page essayée dans l'ordre (first fit), une nouvelle page si aucune
//     ne convient ; `padding` texels libres entre deux rectangles (pas au bord de la page : les UV2 ont déjà leur demi-marge) ;
//   - toutes les pages ont la même taille (un tableau de textures, A138 point 8) : la plus petite puissance de deux qui contient
//     tous les rectangles, au plus `maxAtlasSize` ;
//   - sortie par instance : page et `scaleOffset` (comme `unity_LightmapST`) : UV de la page = UV2 × scaleOffset.xy +
//     scaleOffset.zw. Ligne 0 de la page = v nul (aucun retournement ; le sens d'envoi au GPU est choisi en L7c-6).
//
// Texel G-buffer : rastérisation **conservative et sur-échantillonnée** des triangles en espace UV2, une fois placés dans l'atlas.
//   - un triangle marque tout texel qu'il touche vraiment (séparation des axes entre le triangle et le carré du texel ; un contact de
//     moins de 1/1000 de texel ne compte pas) ; un triangle qui ne toucherait ainsi aucun texel (plus petit que la tolérance, sur
//     une arête) marque le texel de son centre : aucun triangle n'est perdu ;
//   - le point du texel est le point du triangle le plus proche du centre du texel (le centre lui-même s'il est couvert) ; s'il y a
//     plusieurs triangles, le plus proche gagne (égalité : le premier) ; position et normale sont interpolées en ce point, en
//     double, puis rendues en float (normale : celle des sommets, transformée par l'inverse transposée, normalisée ; sans normales
//     ou si elle est nulle : celle de la face, sens anti-horaire) ;
//   - `subsamples` × `subsamples` sous-échantillons par texel donnent la couverture (part du texel dans les triangles de
//     l'instance) ; un texel touché par un triangle minuscule est valide même avec une couverture nulle ;
//   - un texel touché par deux charts d'une même instance est marqué `kLightmapTexelShared` (les UV2 n'ont pas assez de marge à
//     cette taille, G1008) et compté dans `sharedTexels`.
//
// Déterminisme (règle 9) : entiers et opérations IEEE (+ − × ÷ √) seulement, `-ffp-contract=off`, tri stable, aucune somme
// partagée entre threads (chaque instance écrit son rectangle) : mêmes octets avec 1 ou N threads et sur toutes les plateformes.
//
// Écart de fusion : `LightmapAtlasSettings` reprend les trois champs de `LightmapSettings` (lightmap_settings.hpp, L7c-3, pas
// encore dans cette branche : mêmes noms, mêmes défauts, mêmes bornes) ; `LightmapTexelPoint` a la disposition de
// `LightmapSurfacePoint` (lightmap_tracer.hpp). À la fusion avec L7c-3 : `LightmapAtlasSettings::from(LightmapSettings)` et
// `LightmapGBuffer::points` en `LightmapSurfacePoint` (G1035).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/image.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::core
{
class TaskSystem;
}

namespace orosmo::renderer
{

inline constexpr std::uint32_t kLightmapNoObject = 0xFFFFFFFFu; // texel vide de `LightmapGBuffer::objects`
inline constexpr std::uint32_t kLightmapMaxSubsamples = 8;      // sous-échantillons par axe et par texel, au plus

// Bits de `LightmapGBuffer::flags`.
inline constexpr std::uint8_t kLightmapTexelValid = 1;  // touché par au moins un triangle (point, normale, objet remplis)
inline constexpr std::uint8_t kLightmapTexelShared = 2; // touché par deux charts d'une même instance (marge des UV2 trop faible)

// Réglages de l'atlas : noms d'Unity (`lightmapResolution` = texels par unité, `lightmapMaxSize`, `lightmapPadding`).
struct LightmapAtlasSettings
{
    float texelsPerUnit = 10.0f;       // texels par mètre de surface
    std::uint32_t maxAtlasSize = 1024; // côté maximal d'une page, en texels
    std::uint32_t padding = 2;         // texels libres entre deux rectangles

    // kInvalidArgument hors des bornes de `LightmapSettings::validate` : `texelsPerUnit` fini dans (0, 1000], `maxAtlasSize` dans
    // [16, 16384], `padding` au plus 64.
    core::Result<> validate() const;
};

// Instance statique à placer. Les tableaux ne sont pas copiés : ils doivent vivre pendant les appels. Espace objet ; `transform`
// mène au monde. Une UV2 par sommet, dans [0, 1]² (`MeshData::lightmapUvs`, `MeshPrimitive::uv1`).
struct LightmapAtlasInstance
{
    std::span<const glm::vec3> positions;
    std::span<const glm::vec3> normals; // vide : normale de chaque face (sens anti-horaire)
    std::span<const glm::vec2> lightmapUvs;
    std::span<const std::uint32_t> indices; // triangles
    glm::mat4 transform{1.0f};
    float lightmapScale = 1.0f;   // multiplie la densité (Unity : Scale In Lightmap), fini et > 0
    std::uint32_t resolution = 0; // > 0 : côté imposé en texels (borné à maxAtlasSize) ; 0 : d'après l'aire
};

// Aires d'une instance : `worldArea` en m² (après `transform`), `uvArea` part de [0, 1]² couverte par les UV2 (somme des aires des
// triangles en UV2 : un recouvrement compte deux fois).
struct LightmapInstanceArea
{
    double worldArea = 0.0;
    double uvArea = 0.0;
};

// kInvalidArgument : aucun triangle, indices non multiples de 3 ou hors bornes, `lightmapUvs` (ou `normals` non vide) d'une autre
// longueur que `positions`, valeur non finie, UV2 hors de [0, 1]², `lightmapScale` non fini ou ≤ 0, `transform` non finie.
core::Result<LightmapInstanceArea> measureLightmapInstance(const LightmapAtlasInstance &instance);

// Côté du carré d'une instance (formule de l'en-tête) ; une aire UV2 nulle compte comme 1. Réglages supposés valides.
std::uint32_t lightmapRectSize(const LightmapInstanceArea &area, float lightmapScale, std::uint32_t resolution,
                               const LightmapAtlasSettings &settings) noexcept;

struct LightmapAtlasRect
{
    std::uint32_t page = 0;
    std::uint32_t x = 0; // coin du carré dans la page, en texels (colonne)
    std::uint32_t y = 0; // ligne (v croissant)
    std::uint32_t size = 0;
    glm::vec4 scaleOffset{1.0f, 1.0f, 0.0f, 0.0f}; // UV de la page = UV2 × xy + zw
    float texelDensity = 0.0f;                     // texels par mètre obtenus (`buildLightmapAtlas` ; 0 sans aire connue)
};

struct LightmapAtlas
{
    std::uint32_t pageSize = 0;  // côté commun des pages
    std::uint32_t pageCount = 0;
    std::vector<LightmapAtlasRect> rects; // une par instance, dans l'ordre donné
};

// Packing de carrés de côtés `sizes` (texels). kInvalidArgument : réglages invalides, côté nul ou > maxAtlasSize. Vide : aucune page.
core::Result<LightmapAtlas> packLightmapAtlas(std::span<const std::uint32_t> sizes, const LightmapAtlasSettings &settings);

// Mesure chaque instance (erreurs de `measureLightmapInstance`, préfixées de son indice), choisit sa taille, puis `packLightmapAtlas`.
core::Result<LightmapAtlas> buildLightmapAtlas(std::span<const LightmapAtlasInstance> instances, const LightmapAtlasSettings &settings);

struct LightmapGBufferOptions
{
    std::uint32_t subsamples = 4; // par axe, 1 à kLightmapMaxSubsamples
};

// Point d'un texel valide : même disposition que `LightmapSurfacePoint` (lightmap_tracer.hpp, L7c-3).
struct LightmapTexelPoint
{
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

// Texel G-buffer de toutes les pages. Texel (page, x, y) à l'indice (page × pageSize + y) × pageSize + x.
struct LightmapGBuffer
{
    std::uint32_t pageSize = 0;
    std::uint32_t pageCount = 0;
    std::uint32_t subsamples = 0;
    std::vector<glm::vec3> positions;   // monde ; 0 hors des texels valides
    std::vector<glm::vec3> normals;     // monde, unitaires ; 0 hors des texels valides
    std::vector<std::uint32_t> objects; // indice de l'instance, ou kLightmapNoObject
    std::vector<float> coverage;        // part couverte, multiple de 1 / subsamples², dans [0, 1]
    std::vector<std::uint8_t> flags;    // kLightmapTexelValid, kLightmapTexelShared
    // Texels valides dans l'ordre (page, y, x) et leurs points : l'entrée de `LightmapTracer::bake`, radiance[i] pour texels[i].
    std::vector<std::uint32_t> texels;
    std::vector<LightmapTexelPoint> points;
    std::vector<std::uint32_t> sharedTexels; // par instance : texels touchés par deux de ses charts

    std::size_t texelIndex(std::uint32_t page, std::uint32_t x, std::uint32_t y) const noexcept
    {
        return (static_cast<std::size_t>(page) * pageSize + y) * pageSize + x;
    }
};

// Rastérise chaque instance dans son rectangle de `atlas` (instances réparties sur `tasks` ; nul : thread appelant).
// kInvalidArgument : `atlas.rects` d'une autre longueur que `instances`, rectangle hors de sa page, `subsamples` hors de [1, 8],
// erreurs de `measureLightmapInstance`.
core::Result<LightmapGBuffer> rasterizeLightmapGBuffer(std::span<const LightmapAtlasInstance> instances, const LightmapAtlas &atlas,
                                                       const LightmapGBufferOptions &options = {}, core::TaskSystem *tasks = nullptr);

// Vue de debug « texel density » d'une page (image RGBA8 de pageSize², ligne 0 = v nul) : damier d'un texel (1 ou 0,7) teinté par
// le rapport r = densité de l'instance / `texelsPerUnit` : bleu (r ≤ 0,5), vert (r = 1), rouge (r ≥ 2), linéaire entre ; texel
// partagé entre deux charts : magenta ; texel vide : gris sombre (0,1). Page hors de l'atlas : image vide.
Image lightmapTexelDensityImage(const LightmapAtlas &atlas, const LightmapGBuffer &gbuffer, float texelsPerUnit, std::uint32_t page);

} // namespace orosmo::renderer
