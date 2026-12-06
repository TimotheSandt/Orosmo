// API-36 : le préchargement d'une scène, un fichier par scène (sans GPU). Écrit par la couche simple en jouant (préchargement appris,
// `oro::Game`) ou par un outil (un éditeur qui place les objets d'une scène) ; lu par le jeu pour préparer la scène.
//
// Source, lue par le développement (debug, dev) : `assets/preload/<scène>.preload.json`, JSON lisible et stable :
//
//     {
//       "version": 1,
//       "about": "...",                                    facultatif, ignoré à la lecture
//       "scene": "level",                                  facultatif ; s'il est là, le même nom que celui du fichier
//       "start": [                                         attendu avant `start` de la scène, dans cet ordre
//         {"kind": "model", "name": "models/player.glb", "copies": 2},
//         {"kind": "texture", "name": "textures/ground.png", "copies": 1}
//       ],
//       "desyncStart": [                                   lu en arrière-plan, dans cet ordre, sans être attendu
//         {"kind": "group", "name": "rocks", "copies": 1}
//       ]
//     }
//
// `kind` : model, object, group, texture, sound ; `name` : comme le code de la scène l'écrit ; `copies` (facultatif, 1 par défaut) :
// combien d'exemplaires la scène en fait. `start` et `desyncStart` facultatifs (vides). Une clé inconnue est une erreur (faute de
// frappe). Un élément listé deux fois : une fois, à sa première place, avec le plus grand `copies`.
//
// Version finale : `<scène>.preload.asset` (conteneur `.asset` de core/container.hpp, `kind` 3, section PREL binaire), compilé par
// `orosmo-assets` (`buildAssets`) en miroir sous le dossier de sortie ; lu sans analyser de JSON.
//
// Nom de fichier d'une scène (API-38, décision de l'auteur du 2026-12-05, A124) : le **nom lisible de la scène**, tel quel
// (`Niveau été` -> `Niveau été.preload.json`). Il doit donc être un nom de fichier sûr sous Windows, Linux et macOS
// (`checkSceneName`) : UTF-8 valide, 1 à 200 octets, aucun de `/ \ : * ? " < > | %` ni caractère de contrôle, ni point ni espace
// au début, ni point ni espace à la fin, pas un nom réservé de Windows (CON, PRN, AUX, NUL, COM1 à COM9, LPT1 à LPT9, COM¹ à COM³,
// LPT¹ à LPT³, CONIN$, CONOUT$, en toute casse, avant le premier point). Deux scènes dont les noms ne diffèrent que par la casse sont
// refusées (`checkSceneNames`) : un disque sans casse n'en ferait qu'un fichier. `%` est refusé pour que l'ancienne forme (API-36 :
// `%XX` pour tout octet hors `a-z 0-9 - _`, `Boss 2` -> `%42oss%202`) se reconnaisse sans doute : `sceneOfLegacyPreloadStem` la
// relit, le programme de debug renomme ces fichiers une fois, `orosmo-assets` les compile sous le nouveau nom (avertissement).
#pragma once

#include "orosmo/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace orosmo::assets
{

inline constexpr int kPreloadSourceVersion = 1;
inline constexpr std::uint32_t kPreloadAssetVersion = 1; // disposition de la section PREL
inline constexpr std::uint8_t kAssetKindPreload = 3;     // octet `kind` de l'en-tête (1 objet, 2 groupe)
inline constexpr std::string_view kPreloadFolder = "preload";
inline constexpr std::string_view kPreloadSourceSuffix = ".preload.json";
inline constexpr std::string_view kPreloadAssetSuffix = ".preload.asset";
// API-33 : l'ancien fichier unique (avant API-36), converti par le programme de debug, refusé par `buildAssets`.
inline constexpr std::string_view kLegacyPreloadFile = "preload.learned.json";

// Même ordre que `oro::Preload::Kind`.
enum class PreloadKind : std::uint8_t
{
    Model,
    Object,
    Group,
    Texture,
    Sound,
};

struct PreloadEntry
{
    PreloadKind kind = PreloadKind::Model;
    std::string name;
    int copies = 1; // au moins 1
    bool operator==(const PreloadEntry &) const = default;
};

struct ScenePreload
{
    std::string scene;
    std::vector<PreloadEntry> start;  // attendu avant `start`
    std::vector<PreloadEntry> desync; // `desyncStart` : en arrière-plan
    bool operator==(const ScenePreload &) const = default;
};

const char *preloadKindName(PreloadKind kind) noexcept;
std::optional<PreloadKind> preloadKindFrom(std::string_view name) noexcept;

// API-38 : le nom d'une scène est le nom de son fichier. `checkSceneName` : refusé (kInvalidArgument) avec ce qui ne va pas et quoi
// changer ; `checkSceneNames` : chaque nom, et deux noms égaux à la casse près (une ligne par problème dans le message).
// `sceneNameKey` : le nom vu par un disque sans casse (lettres ASCII, latines, grecques et cyrilliques en minuscules).
inline constexpr std::size_t kMaxSceneNameBytes = 200;
inline constexpr std::string_view kRefusedInSceneNames = "/\\:*?\"<>|%";
core::Result<> checkSceneName(std::string_view scene);
core::Result<> checkSceneNames(std::span<const std::string> scenes);
std::string sceneNameKey(std::string_view scene);

// Nom de scène -> nom de fichier sans suffixe (le nom lui-même ; vide si `checkSceneName` le refuse), et retour (le nom s'il est
// accepté). Une scène sans nom n'a pas de fichier.
std::string preloadFileStem(std::string_view scene);
std::optional<std::string> sceneOfPreloadStem(std::string_view stem);
// API-36 : l'ancienne forme `%XX`. `sceneOfLegacyPreloadStem` : la scène d'un ancien nom (seulement la forme exacte qu'écrivait
// `legacyPreloadFileStem`, et seulement avec au moins un `%` : sans, les deux formes sont le même nom).
std::string legacyPreloadFileStem(std::string_view scene);
std::optional<std::string> sceneOfLegacyPreloadStem(std::string_view stem);

// Un nom UTF-8 en chemin, et le nom (dernier élément) d'un chemin en UTF-8 : le même octet pour octet sous Linux et macOS ; sous
// Windows, sans passer par la page de code (un nom accentué reste juste).
std::filesystem::path utf8Path(std::string_view name);
std::string utf8Name(const std::filesystem::path &path);

// Source JSON : écrite dans un ordre fixe (mêmes données, mêmes octets), relue identique. `scene` : la scène du fichier (depuis son
// nom) ; une clé `scene` différente est une erreur.
std::string writePreloadSource(const ScenePreload &preload);
core::Result<ScenePreload> parsePreloadSource(std::string_view text, std::string_view scene);

// `.asset` : compilé (déterministe), relu identique. kParse (pas un `.asset`, CRC, troncature), kVersionMismatch (plus récent),
// kInvalidArgument (un objet ou un groupe, pas un préchargement).
core::Result<std::vector<std::byte>> compilePreload(const ScenePreload &preload);
core::Result<ScenePreload> loadPreload(std::span<const std::byte> bytes, std::string_view name = "preload");

} // namespace orosmo::assets
