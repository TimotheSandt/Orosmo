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
// Nom de fichier d'une scène (`preloadFileStem`) : les octets `a`-`z`, `0`-`9`, `-` et `_` gardés, tout autre octet (majuscule,
// espace, point, `/`, non ASCII) écrit `%XX` (deux chiffres hexadécimaux majuscules) ; un nom réservé de Windows (con, prn, aux,
// nul, com1 à com9, lpt1 à lpt9) a sa première lettre écrite `%XX`. Réversible (`sceneOfPreloadStem`) et sûr sous Windows, Linux et
// macOS, casse comprise (deux scènes qui ne diffèrent que par la casse ont deux fichiers). `level` -> `level`, `Boss 2` -> `%42oss%202`.
#pragma once

#include "orosmo/core/error.hpp"

#include <cstddef>
#include <cstdint>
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

// Nom de scène -> nom de fichier sans suffixe, et retour. `sceneOfPreloadStem` refuse (vide) une forme qui n'est pas celle que
// `preloadFileStem` écrit (`%4d`, `A`, `.`, nom réservé en clair) : un fichier renommé à la main ne correspond à aucune scène.
// Une scène sans nom n'a pas de fichier (`preloadFileStem("")` est vide).
std::string preloadFileStem(std::string_view scene);
std::optional<std::string> sceneOfPreloadStem(std::string_view stem);

// Source JSON : écrite dans un ordre fixe (mêmes données, mêmes octets), relue identique. `scene` : la scène du fichier (depuis son
// nom) ; une clé `scene` différente est une erreur.
std::string writePreloadSource(const ScenePreload &preload);
core::Result<ScenePreload> parsePreloadSource(std::string_view text, std::string_view scene);

// `.asset` : compilé (déterministe), relu identique. kParse (pas un `.asset`, CRC, troncature), kVersionMismatch (plus récent),
// kInvalidArgument (un objet ou un groupe, pas un préchargement).
core::Result<std::vector<std::byte>> compilePreload(const ScenePreload &preload);
core::Result<ScenePreload> loadPreload(std::span<const std::byte> bytes, std::string_view name = "preload");

} // namespace orosmo::assets
