// API-22 : un objet ou un groupe par son NOM LOGIQUE (chemin dans le dossier d'assets, sans extension : `props/arbre`), lu soit
// depuis les sources JSON (`props/arbre.object.json`, développement), soit depuis le fichier compilé (`props/arbre.asset`, version
// finale, même arborescence). Les deux donnent les mêmes structures (`LoadedObject`), prêtes pour la façade (`oro::Scene::object`,
// `oro::Scene::loadGroup`). Aucun GPU. Erreurs : `std::expected` (kNotFound, kParse, kVersionMismatch, kInvalidArgument), le
// message nomme le fichier cherché et le dossier.
#pragma once

#include "orosmo/assets/object_asset.hpp"
#include "orosmo/assets/object_desc.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace orosmo::assets
{

// Ce qui est lu : les JSON du dossier `assets/` (développement) ou les `.asset` compilés (version finale).
enum class AssetFiles : std::uint8_t
{
    kSources,
    kCompiled,
};

// Nom logique : `props/arbre`, `props/arbre.object.json`, `props/arbre.group.json` et `props/arbre.asset` donnent `props/arbre`
// (`\` devient `/`). kInvalidArgument : nom vide, chemin absolu, lettre de lecteur, `..` qui sort du dossier.
core::Result<std::string> assetStem(std::string_view name);

// Un objet : `<root>/<nom>.object.json` (sources) ou `<root>/<nom>.asset` (compilé).
core::Result<LoadedObject> openObject(const std::filesystem::path &root, std::string_view name, AssetFiles files);

struct OpenedEntry
{
    std::string path;                           // fichier de l'objet (source ou `.asset`), à partir de `root`
    std::shared_ptr<const LoadedObject> object; // valeurs fusionnées (objet > `defaults` des groupes > moteur)
    ShadowParams own;                           // ce que le fichier de l'objet définit lui-même
    Transform local;                            // repère dans le groupe (groupes imbriqués composés)
};

struct OpenedGroup
{
    std::string name;      // celui du fichier, sinon le dernier élément du nom logique
    Placement placement;   // emplacement écrit dans le fichier (le code du jeu l'emporte : `placeEntry`)
    ShadowParams defaults; // réglages d'ombre communs du groupe racine
    std::vector<OpenedEntry> entries;
};

// Un groupe : `<root>/<nom>.group.json` et ses objets (sources) ou `<root>/<nom>.asset` et les `.asset` de son index (compilé).
core::Result<OpenedGroup> openGroup(const std::filesystem::path &root, std::string_view name, AssetFiles files);

} // namespace orosmo::assets
