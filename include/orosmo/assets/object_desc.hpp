// API-19 : fichiers d'objet (`*.object.json`) et de groupe (`*.group.json`) : structures de données, analyse du JSON (version de
// schéma, erreurs avec le chemin du champ), fusion groupe -> objet. Aucun GPU, aucune dépendance au rendu : l'application simple
// (Scene::model, Scene::group, lot 22) et l'outil de compilation `orosmo-assets` lisent les mêmes structures.
//
// Priorité, PAR CHAMP FEUILLE : valeur de l'objet > `defaults` du groupe le plus proche > `defaults` du groupe qui le contient >
// défaut du moteur. Un tableau (`lod`, `ratios`...) est une feuille : celui de l'objet REMPLACE celui du groupe en entier.
// Un champ absent est « non défini » (hérite) ; `null` est refusé. Champ inconnu : ignoré avec un avertissement (compatibilité
// ascendante). Chemins : relatifs au dossier du fichier, séparateur `/`, ramenés ici à la racine du dossier d'assets ; `..` qui
// en sort, chemin absolu et lettre de lecteur refusés (kInvalidArgument).
//
// Schéma 1 d'un objet (docs : site/ « Objets et groupes en fichiers ») :
//   { "version": 1, "name": "hero", "mesh": "hero.glb" | "shape": "cube|sphere|plane",
//     "material": { "texture": "albedo.png", "textureMode": "override|fallback", "tint": [r,g,b,a],
//                   "glow": { "color": [r,g,b], "strength": 4 } }, "scale": [x,y,z],          (`glow` : API-40, facultatif)
//     "lod": [ { "mesh": "hero_lod1.glb", "distance": 20 } ], "autoLod": { "ratios": [0.5, 0.25], "distances": [20, 60], "error": 0.01 },
//     "shadow": { "cast": true, "mode": "ordinary|dedicated", "importance": "hero|normal|minor", "maxDistance": 80, "static": false,
//                 "receive": true, "lod": [ ... ], "autoLod": { ... } },   (`receive` : API-24, facultatif, défaut true)
//     "defaultAnimation": "respire", "defaultAnimationFade": 0.3, "animationEndPose": "hold|rest",
//     "generateLightmapUvs": true }
//     (API-41, facultatifs, objet seulement : l'animation par défaut d'un modèle animé, son fondu d'entrée en secondes, et ce
//     que montre la fin d'un clip joué une fois sans animation par défaut ; `Scene::setDefaultAnimation`, `setAnimationEndPose`)
//     (`generateLightmapUvs` : M10 L7c-8, facultatif, objet ou `defaults` d'un groupe, défaut false ; nom du réglage d'import
//     d'Unity : les primitives du maillage sans TEXCOORD_1 reçoivent des UV2 de lightmap, voir lightmap_uv.hpp ; sans effet sur
//     une forme, qui a ses UV2 analytiques, et sur un modèle animé)
// Schéma 1 d'un groupe :
//   { "version": 1, "name": "decor", "position": [..], "rotation": [degrés], "scale": [..], "defaults": { champs d'objet sans
//     name/mesh/shape }, "objects": [ "a.object.json", { "ref": "b.object.json", "position": [..], "rotation": [..], "scale": [..] } ],
//     "groups": [ même forme, vers d'autres groupes ] }
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/core/math.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace orosmo::assets
{

inline constexpr int kObjectSchemaVersion = 1;
inline constexpr int kMaxGroupDepth = 8; // groupes imbriqués

enum class ShapeKind : std::uint8_t
{
    kCube,
    kSphere,
    kPlane,
};
// `override` : la texture de l'objet remplace la couleur de base de chaque matériau du glTF. `fallback` : elle ne sert qu'aux
// matériaux qui n'ont pas la leur (défaut : `override`).
enum class TextureMode : std::uint8_t
{
    kOverride,
    kFallback,
};
enum class ShadowMode : std::uint8_t
{
    kOrdinary,
    kDedicated,
};
enum class ShadowImportance : std::uint8_t
{
    kHero,
    kNormal,
    kMinor,
};
// API-41 : fin d'un clip joué une fois sans animation par défaut (`oro::AnimationEndPose`).
enum class EndPose : std::uint8_t
{
    kHold, // la dernière pose reste
    kRest, // retour à la pose de repos
};

// Un autre maillage choisi à partir de `distance` mètres de la caméra (comme `DetailLevel` de l'API simple).
struct LodEntry
{
    std::string mesh; // chemin ramené à la racine des assets
    float distance = 0.0f;
    bool operator==(const LodEntry &) const = default;
};

// Niveaux de détail fabriqués par simplification (bake.hpp) à partir du maillage de base : `ratios[i]` = part des indices visée,
// `distances[i]` = distance où le niveau i commence. Les trois champs sont des feuilles (un par un, hérités ou non).
struct AutoLodDesc
{
    std::optional<std::vector<float>> ratios;
    std::optional<std::vector<float>> distances;
    std::optional<float> error;
    bool operator==(const AutoLodDesc &) const = default;
};

// API-40 : lueur de l'objet (`material.glow` : `{"color": [r, g, b], "strength": 4}`), comme `oro::Entity::setGlow`. Deux feuilles.
struct GlowDesc
{
    std::optional<core::Vec3> color;  // composantes >= 0 ; absente : blanc
    std::optional<float> strength;    // >= 0 ; absente : 1
    bool operator==(const GlowDesc &) const = default;
};

struct MaterialDesc
{
    std::optional<std::string> texture; // texture de couleur de base, voir `textureMode`
    std::optional<TextureMode> textureMode;
    std::optional<core::Vec4> tint;     // multiplie la couleur de base
    GlowDesc glow;                      // API-40
    bool operator==(const MaterialDesc &) const = default;
};

struct ShadowDesc
{
    std::optional<bool> cast;
    std::optional<ShadowMode> mode;
    std::optional<ShadowImportance> importance;
    std::optional<float> maxDistance; // mètres ; 0 : pas de limite
    std::optional<bool> isStatic;
    std::optional<bool> receive; // reçoit les ombres (API-24) ; absent : oui
    std::optional<std::vector<LodEntry>> lod;
    AutoLodDesc autoLod;
    bool operator==(const ShadowDesc &) const = default;
};

// Un objet tel qu'écrit : chaque champ peut manquer.
struct ObjectDesc
{
    std::optional<std::string> name;
    std::optional<std::string> mesh;
    std::optional<ShapeKind> shape;
    MaterialDesc material;
    std::optional<core::Vec3> scale;
    std::optional<std::vector<LodEntry>> lod;
    AutoLodDesc autoLod;
    ShadowDesc shadow;
    std::optional<std::string> defaultAnimation; // API-41 : nom du clip
    std::optional<float> defaultAnimationFade;   // secondes, >= 0
    std::optional<EndPose> endPose;              // `animationEndPose`
    std::optional<bool> generateLightmapUvs;     // M10 L7c-8 : UV2 des lightmaps générées (feuille héritée des `defaults`)
    bool operator==(const ObjectDesc &) const = default;
};

// Position, rotation (degrés, comme `Scene::setRotation`) et échelle ; un champ absent n'est pas défini.
struct Placement
{
    std::optional<core::Vec3> position;
    std::optional<core::Vec3> rotation;
    std::optional<core::Vec3> scale;
    bool operator==(const Placement &) const = default;
};

struct GroupRef
{
    std::string ref; // chemin ramené à la racine des assets
    Placement placement;
    bool operator==(const GroupRef &) const = default;
};

struct GroupDesc
{
    std::optional<std::string> name;
    Placement placement;  // emplacement du groupe lui-même (facultatif ; le code du jeu l'emporte s'il en donne un)
    ObjectDesc defaults;  // valeurs communes (ni name, ni mesh, ni shape)
    std::vector<GroupRef> objects;
    std::vector<GroupRef> groups;
    bool operator==(const GroupDesc &) const = default;
};

// ── Analyse ───────────────────────────────────────────────────────────────────
// `file` : chemin du fichier à partir de la racine des assets (`props/tree.object.json`), il sert aux chemins relatifs et aux
// messages. kParse : JSON invalide, type faux, valeur hors plage, champ requis absent (message `file: chemin.du.champ: ...`,
// ex. `shadow.lod[1].distance`). kVersionMismatch : `version` plus récente que `kObjectSchemaVersion`. kInvalidArgument : chemin
// interdit. `warnings` reçoit (et le journal aussi) les champs inconnus.
core::Result<ObjectDesc> parseObject(std::string_view text, std::string_view file, std::vector<std::string> *warnings = nullptr);
core::Result<GroupDesc> parseGroup(std::string_view text, std::string_view file, std::vector<std::string> *warnings = nullptr);

// Chemin `rel` écrit dans le fichier `file`, ramené à la racine des assets (`props/tree.object.json` + `../a.png` -> `a.png`).
core::Result<std::string> joinAssetPath(std::string_view file, std::string_view rel);

// ── Fusion ────────────────────────────────────────────────────────────────────
// `high` l'emporte sur `low`, champ feuille par champ feuille.
ObjectDesc mergeObjectDesc(const ObjectDesc &high, const ObjectDesc &low);

// L'objet une fois les défauts du moteur posés : plus rien d'optionnel sauf ce que le moteur décide lui-même.
struct ResolvedAutoLod
{
    std::vector<float> ratios;
    std::vector<float> distances;
    float error = 0.01f;
    bool operator==(const ResolvedAutoLod &) const = default;
};

struct ResolvedObject
{
    std::string name;
    std::string mesh;                 // vide si `shape`
    std::optional<ShapeKind> shape;
    std::string texture;              // vide : celle du maillage
    TextureMode textureMode = TextureMode::kOverride;
    core::Vec4 tint{1.0f};
    std::optional<core::Vec4> glow; // API-40 : couleur (x, y, z) et force (w) ; absente : aucune lueur à soi
    core::Vec3 scale{1.0f};
    std::vector<LodEntry> lod;
    std::optional<ResolvedAutoLod> autoLod;
    // Absent = le moteur décide (un plan ne projette pas d'ombre, etc.). `importance` s'applique d'abord, `mode` et `maxDistance`
    // explicites l'emportent (même règle que `Scene::setShadowImportance`).
    std::optional<bool> cast;
    std::optional<ShadowMode> mode;
    std::optional<ShadowImportance> importance;
    std::optional<float> maxDistance;
    std::optional<bool> isStatic;
    std::optional<bool> receive; // absent : reçoit (défaut du moteur)
    std::vector<LodEntry> shadowLod;
    std::optional<ResolvedAutoLod> shadowAutoLod;
    std::string defaultAnimation; // API-41 ; vide : aucune
    float defaultAnimationFade = 0.0f;
    std::optional<EndPose> endPose; // absent : le moteur décide (la dernière pose)
    bool generateLightmapUvs = false; // M10 L7c-8 : UV2 générées pour les primitives sans TEXCOORD_1 (compilation et sources)
    bool operator==(const ResolvedObject &) const = default;
};

// Vrai si les deux objets ont la même géométrie et les mêmes textures (le reste : échelle, ombres, ne compte pas). Les UV2
// générées (`generateLightmapUvs`) font partie de la géométrie.
bool sameGeometry(const ResolvedObject &a, const ResolvedObject &b);

// Fusionne l'objet avec `defaults` (du plus proche au plus lointain) puis pose les défauts du moteur. kParse si ni `mesh` ni
// `shape` après fusion, ou les deux ; kInvalidArgument si `autoLod` est incomplet (ratios et distances de même longueur, ratios
// décroissants dans ]0,1[, distances croissantes > 0, le tout partagé avec `lod`) ou si deux niveaux ont la même distance.
// Ordre des niveaux : `lod` explicites et `autoLod` sont réunis puis triés par distance (voir site/ « Objets et groupes en fichiers »).
core::Result<ResolvedObject> resolveObject(const ObjectDesc &object, std::span<const ObjectDesc *const> defaults = {},
                                           std::string_view what = "object");

// ── Groupes ───────────────────────────────────────────────────────────────────
struct Transform
{
    core::Vec3 position{0.0f};
    core::Vec3 rotation{0.0f}; // degrés
    core::Vec3 scale{1.0f};
    bool operator==(const Transform &) const = default;
};

// `outer` appliqué à `inner` : position = outer.position + R(outer) * (outer.scale * inner.position) ; rotations composées ;
// échelles multipliées (une échelle non uniforme sous une rotation ne donne pas de cisaillement : approximation documentée).
Transform compose(const Transform &outer, const Transform &inner);
Transform toTransform(const Placement &p);

struct ResolvedEntry
{
    std::string path; // fichier de l'objet
    ResolvedObject object;
    Transform local; // dans le repère du groupe, avec les emplacements des groupes imbriqués déjà composés
    // Faux si les `defaults` des groupes ont changé ce qui touche la géométrie ou les textures (maillage, niveaux de détail,
    // texture, teinte) : l'objet ne se confond plus avec son fichier seul. Les réglages d'ombre et l'échelle ne comptent pas.
    bool shared = true;
    ResolvedObject standalone; // l'objet de son fichier, sans les `defaults` : ce que compile l'outil pour un objet partagé
    bool operator==(const ResolvedEntry &) const = default;
};

struct ResolvedGroup
{
    std::string name;
    std::string path;
    Placement placement; // celui du JSON du groupe (rien : (0,0,0), échelle 1)
    ObjectDesc defaults;  // API-22 : `defaults` du groupe racine, tels qu'écrits (réglages communs du `oro::Group` chargé)
    std::vector<ResolvedEntry> entries; // dans l'ordre : objets puis groupes imbriqués, chacun dans l'ordre du fichier
    bool operator==(const ResolvedGroup &) const = default;
};

// Lecteur de fichier texte : `path` est un chemin à partir de la racine des assets.
using ReadText = std::function<core::Result<std::string>(const std::string &path)>;

// Lit `path`, ses objets et ses groupes imbriqués (cycle : kInvalidArgument, profondeur > kMaxGroupDepth : kInvalidArgument).
// Erreurs de lecture : celles de `read` ; chaque message nomme le fichier fautif.
core::Result<ResolvedGroup> resolveGroup(const std::string &path, const ReadText &read, std::vector<std::string> *warnings = nullptr);
core::Result<ResolvedObject> resolveObjectFile(const std::string &path, const ReadText &read, std::vector<std::string> *warnings = nullptr);

// Placement final d'une entrée : `fromCode` (donné par le jeu) l'emporte, champ par champ, sur le JSON du groupe ; ce qui manque
// aux deux vaut (0,0,0), (0,0,0) et 1.
Transform entryWorldTransform(const ResolvedGroup &group, const ResolvedEntry &entry, const Placement &fromCode = {});
// La même règle à partir de l'emplacement écrit dans le fichier du groupe et du repère local d'une entrée (groupe compilé, API-22).
Transform placeEntry(const Placement &fromFile, const Transform &local, const Placement &fromCode = {});

// Lecteur sur disque : `root` + chemin ; kNotFound si le fichier n'existe pas, kIo sinon.
ReadText fileReader(std::string root);

} // namespace orosmo::assets
