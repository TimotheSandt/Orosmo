// M10 L7c-1 : UV2 des lightmaps (`TEXCOORD_1`, `MeshPrimitive::uv1`) générées par xatlas (overlay port vcpkg, A138). Une
// primitive est découpée en charts (îlots d'UV), dépliés (unwrap) puis rangés dans un carré [0, 1]² avec une marge (padding)
// entre les charts. Les sommets sont dédoublés sur les coutures : la primitive en sortie a plus de sommets, mêmes triangles.
//
// Réglages : noms des réglages d'import d'Unity (Generate Lightmap UVs). `hardAngle` : au-delà de cet angle entre deux faces
// voisines, leur arête est une couture (calculée ici par groupes de lissage, puis respectée par xatlas). `packMargin` : marge en
// texels d'un atlas de `resolution` texels de côté (Unity suppose 1024). `angleError`, `areaError` : distorsion moyenne acceptée
// (pondérée par l'aire) ; au-delà, le découpage recommence avec des charts plus petits (au plus `kLightmapUvAttempts` essais),
// et le dernier essai est gardé. Mesures : `measureUvDistortion`.
//
// Déterminisme : mêmes entrées, mêmes octets (xatlas construit sur un seul thread, sans contraction FMA ; aucun appel de la libm
// ici). Entre plateformes : non garanti, xatlas appelle acosf, sinf, cosf et atan2f (G1006).
#pragma once

#include "orosmo/assets/model.hpp"
#include "orosmo/core/error.hpp"
#include "orosmo/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace orosmo::assets
{

inline constexpr std::uint32_t kLightmapUvAttempts = 4;

struct LightmapUvOptions
{
    float hardAngle = 88.0f;         // degrés, dans ]0, 180] (Unity : Hard Angle)
    std::uint32_t packMargin = 4;    // texels entre deux charts, à `resolution` (Unity : Pack Margin)
    float angleError = 0.08f;        // distorsion d'angle moyenne acceptée, >= 0 (Unity : Angle Error, 8 %)
    float areaError = 0.15f;         // distorsion d'aire moyenne acceptée, >= 0 (Unity : Area Error, 15 %)
    std::uint32_t resolution = 1024; // côté de l'atlas de référence, 16 à 16384
};

// Distorsion d'une paramétrisation, moyennes pondérées par l'aire 3D des triangles (chaque triangle compte au plus 1) :
// `angleError` = s1 / s2 - 1 (valeurs singulières de la jacobienne 3D -> UV : 0 pour un dépliage conforme) ; `areaError` =
// |rapport d'aire du triangle / rapport d'aire global - 1|. Un triangle sans aire en UV compte 1 pour les deux.
struct UvDistortion
{
    float angleError = 0.0f;
    float areaError = 0.0f;
};

struct LightmapUvReport
{
    std::uint32_t chartCount = 0;
    std::uint32_t atlasSize = 0; // côté de l'atlas de xatlas en texels ; UV2 = position dans l'atlas / atlasSize
    UvDistortion distortion;     // mesurée sur le résultat gardé
    std::uint32_t attempts = 0;  // essais faits (1 à kLightmapUvAttempts)
};

// Remplace `primitive.uv1` (UV2 dans [0, 1]²) et dédouble les sommets sur les coutures (tous les attributs suivent ; bornes
// inchangées). kInvalidArgument : primitive vide, indices non multiples de 3 ou hors bornes, attribut de mauvaise longueur,
// position non finie, réglage hors plage, aucun triangle dépliable (tous dégénérés) ; kUnknown : refus de xatlas.
core::Result<LightmapUvReport> generateLightmapUvs(MeshPrimitive &primitive, const LightmapUvOptions &options = {});

// M10 L7c-8 : tout un modèle (Unity « Generate Lightmap UVs » de l'import d'un modèle). Chaque primitive qui a des triangles et
// PAS de `uv1` reçoit des UV2 (`generateLightmapUvs`) ; un `uv1` présent (TEXCOORD_1 du fichier) est gardé tel quel.
//
// Une primitive que le dépliage refuse (tous ses triangles dégénérés, fréquent dans les exports glTF, ou refus de xatlas) reste
// sans `uv1` et la boucle continue : les suivantes sont dépliées. Elle est listée dans `refused` (maillage, primitive, raison) et un
// seul avertissement (LOG_WARNING) les nomme toutes, préfixé de `who` (fichier ou nom du modèle). Comme une primitive sans
// TEXCOORD_1, elle contribue à la cuisson sans y recevoir de place (G1094).
//
// Erreur (kInvalidArgument) seulement si l'entrée est invalide en soi : réglage hors plage, ou primitive mal formée (indices non
// multiples de 3 ou hors bornes, attribut de mauvaise longueur, position non finie) ; tout est vérifié avant de déplier : le
// modèle est alors inchangé. Mêmes entrées, mêmes octets.
struct RefusedLightmapUvPrimitive
{
    std::size_t mesh = 0;      // index dans `Model::meshes`
    std::size_t primitive = 0; // index dans `MeshData::primitives`
    std::string reason;        // message de `generateLightmapUvs`
};

struct ModelLightmapUvReport
{
    std::size_t generated = 0;                       // primitives dépliées (0 : rien à faire, ou toutes refusées)
    std::vector<RefusedLightmapUvPrimitive> refused; // dans l'ordre des maillages puis des primitives
};

core::Result<ModelLightmapUvReport> generateModelLightmapUvs(Model &model, const LightmapUvOptions &options = {},
                                                             std::string_view who = {});

UvDistortion measureUvDistortion(std::span<const core::Vec3> positions, std::span<const core::Vec2> uvs,
                                 std::span<const std::uint32_t> indices);

} // namespace orosmo::assets
