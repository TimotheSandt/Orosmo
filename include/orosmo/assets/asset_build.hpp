// API-21 : compilation d'un dossier d'assets en `.asset` (la logique de l'outil `orosmo-assets`, testable sans lancer de processus).
// Parcourt `root` (ordre alphabétique des chemins, jamais celui du système de fichiers), compile chaque `*.object.json` et chaque
// `*.group.json`, écrit le résultat sous `out` en miroir de l'arborescence source (`root/props/tree.object.json` ->
// `out/props/tree.asset`). Un fichier ne change pas sur disque si ses octets sont déjà ceux-là (date conservée). Le mode
// développement ne l'appelle pas : le jeu lit directement les JSON (`loadObjectSource`).
#pragma once

#include "orosmo/assets/object_asset.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace orosmo::assets
{

// API-33 : copiés tels quels de `root` vers `out` quand ils existent (le jeu les lit à côté des `.asset`) : ce qu'apprend la couche
// simple en jouant (`assets/preload.learned.json`).
inline constexpr const char *kCopiedAssetFiles[] = {"preload.learned.json"};

struct BuildOptions
{
    std::filesystem::path root;
    std::filesystem::path out;
    CompileOptions compile;
};

struct BuildFailure
{
    std::string file; // fichier source, à partir de `root`
    core::Error error;
};

struct BuildReport
{
    std::vector<std::string> written;   // `.asset` créés ou modifiés (chemins relatifs à `out`) ; API-33 : et les copiés
    std::vector<std::string> unchanged; // déjà à jour
    std::vector<BuildFailure> failures; // les autres fichiers sont tout de même compilés
    std::vector<std::string> warnings;  // champs inconnus des JSON
    bool ok() const noexcept { return failures.empty(); }
};

// kNotFound si `root` n'existe pas ; sinon toujours un rapport (les erreurs de fichier y sont, pas dans le `Result`).
core::Result<BuildReport> buildAssets(const BuildOptions &options);

} // namespace orosmo::assets
