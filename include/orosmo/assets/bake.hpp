// Cuisson de maillages (ASSET-04) : une primitive glTF devient un format binaire du moteur, plus compact et plus rapide à
// dessiner. Étapes (meshoptimizer) : dédoublonnage des sommets identiques, ordre des triangles pour le cache de sommets, réduction
// du surdessin, ordre des sommets pour la lecture mémoire, quantification des attributs, niveaux de détail (LOD) par
// simplification. Les textures se cuisent avec `encodeKtx2` (ktx2.hpp). Résultat déterministe : mêmes entrées et options, mêmes octets.
//
// Disposition quantifiée d'un sommet (une archive par attribut, tableaux parallèles, vides si l'attribut est absent) :
//   positions  3 x float32 (exactes)          normales / tangentes  4 x snorm16 (w des normales = 0 ; w des tangentes = signe)
//   uv0        2 x half (binary16)            couleurs  4 x unorm8        articulations  4 x u16        poids  4 x unorm16
//   uv1        2 x unorm16 si toutes ses valeurs sont dans [0, 1] (UV2 des lightmaps, M10 L7c-1), sinon 2 x half
// Avec `quantize = false`, normales, tangentes et UV restent en flottants 32 bits (tableaux `*F`).
//
// Conteneur `.omesh` (petit-boutiste) : « OMSH », version u32 (= 2 ; la version 1 reste lisible), nombre de primitives u32, puis
// par primitive le matériau (i32), les bornes (6 float32), le nombre de sommets, un masque d'attributs (bit 8, version 2 : uv1 en
// unorm16), la liste des LOD (nombre d'indices chacun), les flux de sommets dans l'ordre ci-dessus, puis les indices u32 de chaque
// LOD. Lecture : bornes vérifiées partout, aucun accès hors tampon. Version 1 : uv1 toujours en half, bit 8 refusé.
//
// UV2 (M10 L7c-1) : avec `generateLightmapUvs`, une primitive SANS `uv1` reçoit des UV2 générées par xatlas (lightmap_uv.hpp)
// avant l'optimisation : générées une fois à la cuisson, stockées dans `.omesh`. Un `uv1` présent (TEXCOORD_1 du glTF) est gardé.
//
// Limites : les LOD ignorent les attributs (seule la position guide la simplification) ; ils partagent les sommets du LOD 0 (les
// sommets inutilisés par un LOD ne sont pas retirés) ; les cibles de forme ne sont pas gérées (pas importées, ASSET-01).
#pragma once

#include "orosmo/assets/lightmap_uv.hpp"
#include "orosmo/assets/model.hpp"
#include "orosmo/core/error.hpp"
#include "orosmo/core/math.hpp"

#include <glm/gtc/type_precision.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace orosmo::assets
{

struct BakeOptions
{
    bool optimize = true;                      // dédoublonnage, cache de sommets, surdessin, lecture mémoire
    bool quantize = true;                      // normales, tangentes et UV compressés (voir la disposition ci-dessus)
    std::vector<float> lodRatios{0.5f, 0.25f}; // part des indices du LOD 0 visée par LOD supplémentaire (décroissante)
    float lodError = 0.01f;                    // erreur maximale d'un LOD, relative à l'étendue du maillage
    bool generateLightmapUvs = false;          // M10 L7c-1 : UV2 générées si la primitive n'a pas de `uv1`
    LightmapUvOptions lightmapUv;
};

// Codage de `BakedPrimitive::uv1` quantifiées.
enum class UvEncoding : std::uint8_t
{
    kHalf,    // binary16 (.omesh version 1, ou valeurs hors de [0, 1])
    kUnorm16, // [0, 1] sur 16 bits (.omesh version 2) : pas de 1/65535 partout, ce qu'il faut à une lightmap
};

struct BakedPrimitive
{
    bool quantized = true;
    std::vector<core::Vec3> positions;
    std::vector<glm::i16vec4> normals;          // snorm16 (quantized)
    std::vector<glm::i16vec4> tangents;         // snorm16 (quantized)
    std::vector<glm::u16vec2> uv0;              // half (quantized)
    std::vector<glm::u16vec2> uv1;              // unorm16 ou half selon `uv1Encoding` (quantized)
    UvEncoding uv1Encoding = UvEncoding::kHalf; // comme uv0 et la version 1 ; bakePrimitive et readBakedMesh le règlent
    std::vector<core::Vec3> normalsF;           // flottants (non quantized)
    std::vector<core::Vec4> tangentsF;
    std::vector<core::Vec2> uv0F;
    std::vector<core::Vec2> uv1F;
    std::vector<glm::u8vec4> colors; // unorm8
    std::vector<glm::u16vec4> joints;
    std::vector<glm::u16vec4> weights;            // unorm16
    std::vector<std::vector<std::uint32_t>> lods; // lods[0] = maillage complet (optimisé), puis de plus en plus grossiers
    int material = -1;
    core::Vec3 boundsMin{0.0f};
    core::Vec3 boundsMax{0.0f};

    std::size_t vertexCount() const noexcept { return positions.size(); }
};

// kInvalidArgument : primitive vide, indices non multiples de 3 ou hors bornes, attribut de mauvaise longueur, ratio de LOD non fini, UV
// hors de la plage binary16 avec `quantize` ; à l'écriture, tout compteur qui ne tient pas dans un u32. Avec `generateLightmapUvs` :
// les erreurs de `generateLightmapUvs`.
core::Result<BakedPrimitive> bakePrimitive(const MeshPrimitive &primitive, const BakeOptions &options = {});

// Retour vers une primitive de travail (indices du LOD demandé, tous les sommets conservés). kOutOfRange si le LOD n'existe pas.
core::Result<MeshPrimitive> unbake(const BakedPrimitive &baked, std::size_t lod = 0);

// Conteneur `.omesh`. Écriture (version 2) : kInvalidArgument si une primitive est incohérente. Lecture (versions 1 et 2) : kParse
// (tronqué, magie, indices hors bornes), kVersionMismatch (version inconnue).
core::Result<std::vector<std::byte>> writeBakedMesh(std::span<const BakedPrimitive> primitives);
core::Result<std::vector<BakedPrimitive>> readBakedMesh(std::span<const std::byte> bytes);

} // namespace orosmo::assets
