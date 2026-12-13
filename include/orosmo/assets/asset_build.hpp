// API-21 : compilation d'un dossier d'assets en `.asset` (la logique de l'outil `orosmo-assets`, testable sans lancer de processus).
// Parcourt `root` (ordre alphabétique des chemins, jamais celui du système de fichiers), compile chaque `*.object.json` et chaque
// `*.group.json`, écrit le résultat sous `out` en miroir de l'arborescence source (`root/props/tree.object.json` ->
// `out/props/tree.asset`). Un fichier ne change pas sur disque si ses octets sont déjà ceux-là (date conservée). Le mode
// développement ne l'appelle pas : le jeu lit directement les JSON (`loadObjectSource`). API-42 : les sources GLSL (`*.comp`, `*.glsl`,
// `*.vert`, `*.frag`) sont copiées telles quelles au même chemin (`root/shaders/erosion.comp` -> `out/shaders/erosion.comp`) : le jeu
// final les compile à leur premier chargement (`Scene::compute`, `addEffect`), puis les lit du cache SPIR-V. M10 L7b : l'éclairage
// précalculé (`*.oglight`, `orosmo bake`) est copié de même. Pas avec `preloadOnly`.
#pragma once

#include "orosmo/assets/object_asset.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace orosmo::assets
{

// API-36 : le préchargement de chaque scène (`root/preload/<scène>.preload.json`, preload_asset.hpp) est compilé en
// `out/preload/<scène>.preload.asset` ; un `.preload.asset` de `out/preload/` sans source est retiré (scène renommée ou supprimée).
// API-38 : le fichier porte le nom de la scène ; un nom refusé (`checkSceneName`) ou deux fichiers dont les noms ne diffèrent que
// par la casse sont des erreurs ; un ancien nom `%XX` (API-36) est compilé sous le nouveau nom avec un avertissement (ignoré, avec
// un avertissement, si le fichier au nouveau nom est là aussi). L'ancien fichier unique
// (`root/preload.learned.json`, API-33) n'est plus copié : un avertissement (le programme de debug le convertit).
struct BuildOptions
{
    std::filesystem::path root;
    std::filesystem::path out;
    CompileOptions compile;
    bool preloadOnly = false; // seulement `preload/` (`orosmo-assets --preload-only`, `make release` après le test des scènes)
};

struct BuildFailure
{
    std::string file; // fichier source, à partir de `root`
    core::Error error;
};

struct BuildReport
{
    std::vector<std::string> written;   // `.asset` créés ou modifiés (chemins relatifs à `out`)
    std::vector<std::string> unchanged; // déjà à jour
    std::vector<BuildFailure> failures; // les autres fichiers sont tout de même compilés
    std::vector<std::string> warnings;  // champs inconnus des JSON ; API-36 : ancien fichier de préchargement
    std::vector<std::string> removed;   // API-36 : `.preload.asset` sans source, retirés de `out`
    bool ok() const noexcept { return failures.empty(); }
};

// kNotFound si `root` n'existe pas ; sinon toujours un rapport (les erreurs de fichier y sont, pas dans le `Result`).
core::Result<BuildReport> buildAssets(const BuildOptions &options);

} // namespace orosmo::assets
