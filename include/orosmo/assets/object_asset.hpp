// API-20 : objets et groupes compilés (`.asset`) et leur lecture, sans GPU. Un seul suffixe `.asset` pour les deux : l'octet `kind`
// de l'en-tête du conteneur (core/container.hpp) les distingue (1 = objet, 2 = groupe).
//
// Objet (`kind` 1), sections : META (JSON canonique, clés triées, sans chemin de source) ; MESH (un `.omesh` par niveau source :
// maillage de base, fichiers de `lod`, de `shadow.lod`, copies simplifiées pour `autoLod`) ; TEXT (une texture KTX2 par image et
// par usage) ; GLTF (objet animé : le glTF d'origine, un par niveau source, voir G-ASSET).
// Groupe (`kind` 2), section META seule : un INDEX (nom, emplacement, et par objet : chemin du `.asset`, empreinte FNV-1a 64 bits et
// taille de ce fichier, repère local). Les objets restent des fichiers séparés ; un objet que les `defaults` du groupe changent est
// compilé en variante `<objet>.<empreinte>.asset`.
//
// Niveaux de détail : `lod` explicites et `autoLod` sont réunis et triés par distance (distances toutes différentes, refusé sinon à
// la résolution). Un `autoLod` fabrique ses niveaux par simplification du maillage de base (`bakePrimitive`) ; un niveau que la
// simplification ne peut pas atteindre est abandonné avec les suivants (avertissement), comme dans bake.hpp.
//
// Matériau : `material.tint` multiplie la couleur de base de chaque matériau ; `material.texture` (mode `override`) la remplace pour
// chaque matériau, ou (mode `fallback`) ne l'ajoute qu'aux matériaux qui n'en ont pas. Appliqué sur les DONNÉES (`Model`) : le rendu
// (`RenderModel`) ne change pas. Une forme primitive garde texture et teinte à part (`shapeTexture`, `tint`).
#pragma once

#include "orosmo/assets/bake.hpp"
#include "orosmo/assets/ktx2.hpp"
#include "orosmo/assets/model.hpp"
#include "orosmo/assets/object_desc.hpp"
#include "orosmo/core/container.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace orosmo::assets
{

// Disposition des sections ; à incrémenter à tout changement. 2 (M10 L7c-1) : les sections MESH sont des `.omesh` version 2 (uv1 en
// unorm16) et un objet statique (`static`) a des UV2 générées ; un fichier de version 1 reste lisible.
inline constexpr std::uint32_t kAssetFormatVersion = 2;
inline constexpr std::uint8_t kAssetKindObject = 1;
inline constexpr std::uint8_t kAssetKindGroup = 2;

// Un niveau de détail prêt pour `setLod` / `setShadowLod`.
struct LoadedLevel
{
    std::shared_ptr<const Model> model;
    float distance = 0.0f;
};

// Un objet prêt pour la façade : mêmes champs que l'objet vienne d'un JSON (développement) ou d'un `.asset` (production).
struct LoadedObject
{
    std::string name;
    std::optional<ShapeKind> shape;      // forme primitive : pas de `model`
    std::vector<std::byte> shapeTexture; // image encodée (KTX2 compilé, ou fichier source en développement) ; vide : aucune
    core::Vec4 tint{1.0f};               // formes seulement (pour un maillage, déjà dans les matériaux)
    core::Vec3 scale{1.0f};
    std::shared_ptr<const Model> model; // maillage de base
    std::vector<LoadedLevel> lod;       // triés par distance croissante
    std::vector<LoadedLevel> shadowLod;
    bool animated = false; // peaux ou animations : le glTF d'origine
    std::optional<bool> cast;
    std::optional<ShadowMode> mode;
    std::optional<ShadowImportance> importance;
    std::optional<float> maxDistance;
    std::optional<bool> isStatic;
    std::optional<bool> receive;  // API-24 : reçoit les ombres ; absent : oui (anciens fichiers)
    std::string defaultAnimation; // API-41 : animation par défaut (vide : aucune ; absent des fichiers plus anciens)
    float defaultAnimationFade = 0.0f;
    std::optional<EndPose> endPose;
    std::optional<core::Vec4> glow; // API-40 : lueur, couleur (x, y, z) et force (w) ; absente : aucune à soi (anciens fichiers)
    bool emissiveLighting = false;  // A133 (M10 bis L3) : `material.glow.emissiveLighting` ; absent des anciens fichiers : non
    // M10 bis L3 : réglages d'extensions de matériau et parallaxe. Formes seulement (pour un maillage, déjà dans les matériaux du
    // modèle, comme `tint`) ; `heightMap` : image encodée (KTX2 compilé, ou fichier source en développement), vide : aucune.
    MaterialExtras materialExtras;
    std::vector<std::byte> heightMap;
};

// Chemin du `.asset` d'un fichier source : `props/tree.object.json` -> `props/tree.asset` (même dossier, sortie en miroir).
std::string assetPathFor(const std::string &sourcePath);

// Matériaux d'un modèle : applique `tint` et la texture de couleur de base (`image` : une image ajoutée au modèle). `mode` :
// override remplace la couleur de base de tous les matériaux, fallback seulement de ceux qui n'en ont pas.
void applyMaterialOverride(Model &model, const ImageData *image, TextureMode mode, const core::Vec4 &tint);

// M10 bis L3 : applique à chaque matériau les champs donnés de `extras` (une extension absente du matériau est ajoutée avec les
// défauts de Khronos) et, si `heightMap` est donnée avec `extras.parallax`, la parallaxe (image ajoutée au modèle). Données seulement.
void applyMaterialExtras(Model &model, const MaterialExtras &extras, const ImageData *heightMap);

struct CompileOptions
{
    Ktx2EncodeOptions texture;
    bool optimizeMesh = true;
    bool quantizeMesh = true;
};

// Compile un objet : sources lues sous `root` (dossier d'assets). kNotFound / kIo / kParse selon la source ; kInvalidArgument si un
// maillage est inutilisable ; kUnsupported : `autoLod` sur un objet animé.
core::Result<std::vector<std::byte>> compileObject(const ResolvedObject &object, const std::filesystem::path &root,
                                                   const CompileOptions &options = {});

// Lit un objet compilé. kParse (magie, CRC, troncature, JSON, indices hors bornes), kVersionMismatch (fichier plus récent),
// kInvalidArgument si c'est un groupe. `name` sert aux messages.
core::Result<LoadedObject> loadObject(std::span<const std::byte> bytes, std::string_view name = "asset");

// Développement : le même résultat sans compiler (glTF et images lus tels quels sous `root`, seul `autoLod` simplifie).
core::Result<LoadedObject> loadObjectSource(const ResolvedObject &object, const std::filesystem::path &root);

struct CompiledFile
{
    std::string path; // à partir de la racine de sortie
    std::vector<std::byte> bytes;
};

struct CompiledGroup
{
    std::vector<std::byte> group;
    std::vector<CompiledFile> objects; // tous les objets que l'index cite, sans doublon (variantes comprises)
};

core::Result<CompiledGroup> compileGroup(const ResolvedGroup &group, const std::filesystem::path &root, const CompileOptions &options = {});

// API-22 : réglages d'ombre facultatifs tels qu'un fichier les définit (absent : non défini). Sert à distinguer ce qu'un objet
// définit lui-même (il l'emporte sur son groupe) de ce qu'il reçoit des `defaults` d'un groupe.
struct ShadowParams
{
    std::optional<bool> cast;
    std::optional<ShadowMode> mode;
    std::optional<ShadowImportance> importance;
    std::optional<float> maxDistance;
    std::optional<bool> isStatic;
    std::optional<bool> receive; // API-24 : reçoit les ombres ; absent : oui (anciens fichiers)
    bool operator==(const ShadowParams &) const = default;
};
ShadowParams shadowParamsOf(const ResolvedObject &object);
ShadowParams shadowParamsOf(const LoadedObject &object);
ShadowParams shadowParamsOf(const ShadowDesc &shadow);

// Réglages d'un objet que le groupe fixe pour chaque entrée (valeurs fusionnées) : ils s'appliquent par-dessus l'objet compilé.
struct EntryParams
{
    core::Vec3 scale{1.0f};
    std::optional<bool> cast;
    std::optional<ShadowMode> mode;
    std::optional<ShadowImportance> importance;
    std::optional<float> maxDistance;
    std::optional<bool> isStatic;
    std::optional<bool> receive; // API-24 : reçoit les ombres ; absent : oui (anciens fichiers)
};

struct GroupIndexEntry
{
    std::string asset;      // chemin du `.asset` de l'objet
    std::uint64_t hash = 0; // FNV-1a 64 bits de ce fichier
    std::uint64_t size = 0;
    std::string name;
    Transform local;
    EntryParams params;
    // API-22 : ce que le fichier de l'objet définit lui-même (sans les `defaults` des groupes). Clé `own` de l'index ; absente
    // (index plus ancien) : les valeurs de `params`, comme si l'objet les avait toutes définies.
    ShadowParams own;
};

struct GroupIndex
{
    std::string name;
    Placement placement;   // celui du JSON du groupe (le code du jeu l'emporte, `entryWorldTransform` côté desc)
    ShadowParams defaults; // API-22 : réglages d'ombre des `defaults` du groupe racine (clé `defaults`, facultative)
    std::vector<GroupIndexEntry> entries;
};

core::Result<GroupIndex> readGroupIndex(std::span<const std::byte> bytes, std::string_view name = "group");

using ReadBytes = std::function<core::Result<std::vector<std::byte>>(const std::string &path)>;
ReadBytes fileBytesReader(std::filesystem::path root);

struct LoadedGroup
{
    GroupIndex index;
    std::vector<std::shared_ptr<const LoadedObject>> objects; // un par entrée ; un même `.asset` est partagé
};

// Charge l'index puis chaque objet (empreinte et taille vérifiées : un objet recompilé sans le groupe est kParse) ; `params` de
// chaque entrée est appliqué à sa copie de l'objet (un objet est donc par entrée, ses modèles restent partagés).
core::Result<LoadedGroup> loadGroup(std::span<const std::byte> bytes, const ReadBytes &read, std::string_view name = "group");

struct LoadedSourceGroup
{
    ResolvedGroup group;
    std::vector<std::shared_ptr<const LoadedObject>> objects; // un par entrée
};
// Développement : un `*.group.json` et ses objets, sans compiler.
core::Result<LoadedSourceGroup> loadGroupSource(const std::string &path, const std::filesystem::path &root);

// 1 (objet), 2 (groupe), ou kParse si ce n'est pas un `.asset`.
core::Result<std::uint8_t> assetKind(std::span<const std::byte> bytes);

} // namespace orosmo::assets
