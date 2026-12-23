// Modèle importé (ASSET-01) : données CPU d'un fichier glTF 2.0, sans GPU. Maillages, matériaux métal/rugosité, textures et
// images, nœuds, caméras, lumières KHR_lights_punctual, peaux et animations, scènes. Les indices (`int`) renvoient aux tableaux
// du `Model` ; -1 = absent. Repère et unités de glTF : Y en haut, mètres, quaternions (x, y, z, w), matrices en colonnes.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/core/math.hpp"

#include <glm/gtc/type_precision.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace orosmo::assets
{

// M10 bis (G1090) : empreinte de la géométrie d'une primitive telle que les sources la donnent (positions, normales, UV2, index :
// hachage FNV-1a des motifs de bits, -0 haché comme +0 ; mêmes valeurs, même empreinte sur toutes les plateformes, règle 9).
struct GeometryFingerprint
{
    std::uint64_t hash = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    bool operator==(const GeometryFingerprint &) const = default;
};

// Un ensemble de triangles d'un seul matériau. Attributs absents = tableaux vides ; sinon même longueur que `positions`.
struct MeshPrimitive
{
    std::vector<core::Vec3> positions;
    std::vector<core::Vec3> normals;
    std::vector<core::Vec4> tangents; // w = signe de la bitangente
    std::vector<core::Vec2> uv0;
    std::vector<core::Vec2> uv1;
    std::vector<core::Vec4> colors;
    std::vector<glm::u16vec4> joints;   // indices dans `SkinData::joints`
    std::vector<core::Vec4> weights;    // somme 1
    std::vector<std::uint32_t> indices; // triangles ; les primitives non indexées reçoivent 0, 1, 2…
    int material = -1;
    core::Vec3 boundsMin{0.0f};
    core::Vec3 boundsMax{0.0f};
    // M10 bis (G1090) : empreinte de la géométrie des sources, posée par la lecture d'un fichier d'objet (`loadObjectSource`) et
    // gardée par sa compilation (META du `.asset`) : la géométrie compilée (sommets réordonnés, quantifiés) garde ainsi celle des
    // sources. L'empreinte des lightmaps (« SCNH ») la lit à la place de la géométrie : un éclairage cuit avec les sources est lu
    // par la version finale qui lit les `.asset`, et inversement. Absente (glTF lu directement, `.asset` d'avant) : la géométrie
    // elle-même est hachée. Ni lue ni écrite dans un glTF ; un niveau de détail simplifié ne l'a pas.
    std::optional<GeometryFingerprint> sourceFingerprint;
};

// Empreinte de la géométrie de `primitive` (voir `GeometryFingerprint`).
GeometryFingerprint geometryFingerprint(const MeshPrimitive &primitive) noexcept;

struct MeshData
{
    std::string name;
    std::vector<MeshPrimitive> primitives;
};

enum class WrapMode : std::uint8_t
{
    kRepeat,
    kClampToEdge,
    kMirroredRepeat,
};

struct SamplerData
{
    WrapMode wrapS = WrapMode::kRepeat;
    WrapMode wrapT = WrapMode::kRepeat;
    bool nearest = false; // filtre « plus proche voisin » demandé par le fichier
};

// Image d'un fichier : soit externe (`path` : absolu après `loadGltf`/`parseGltf` ; relatif, il est relatif au dossier du fichier écrit par
// `saveGltf`), soit incluse (`encoded`, PNG ou JPG).
struct ImageData
{
    std::string name;
    std::filesystem::path path;
    std::vector<std::byte> encoded;
    std::string mimeType;
};

struct TextureData
{
    int image = -1;
    int sampler = -1;
};

struct TextureRef
{
    int texture = -1;
    int texCoord = 0;
    float scale = 1.0f; // échelle de la normale ou force de l'occlusion
    bool valid() const noexcept { return texture >= 0; }
    bool operator==(const TextureRef &) const = default;
};

enum class AlphaMode : std::uint8_t
{
    kOpaque,
    kMask,
    kBlend,
};

// M10 bis L3 (REN-12a) : extensions de matériau glTF, noms et défauts de la spec Khronos. Données seulement : le rendu les ignore
// encore (M10 bis L8 : clearcoat, sheen, parallaxe ; L9 : transmission, volume ; G1020). Extension absente du fichier : `std::nullopt`.
// Les texture transforms (`KHR_texture_transform`) ne sont lus pour aucune carte (G1021).
struct ClearcoatData // KHR_materials_clearcoat
{
    float factor = 0.0f;          // clearcoatFactor
    TextureRef texture;           // clearcoatTexture (R)
    float roughnessFactor = 0.0f; // clearcoatRoughnessFactor
    TextureRef roughnessTexture;  // clearcoatRoughnessTexture (G)
    TextureRef normalTexture;     // clearcoatNormalTexture (`scale` : échelle de la normale)
    bool operator==(const ClearcoatData &) const = default;
};

struct SheenData // KHR_materials_sheen
{
    core::Vec3 colorFactor{0.0f}; // sheenColorFactor (linéaire)
    TextureRef colorTexture;      // sheenColorTexture (RGB, sRGB)
    float roughnessFactor = 0.0f; // sheenRoughnessFactor
    TextureRef roughnessTexture;  // sheenRoughnessTexture (A)
    bool operator==(const SheenData &) const = default;
};

struct TransmissionData // KHR_materials_transmission
{
    float factor = 0.0f; // transmissionFactor
    TextureRef texture;  // transmissionTexture (R)
    bool operator==(const TransmissionData &) const = default;
};

struct VolumeData // KHR_materials_volume
{
    float thicknessFactor = 0.0f;      // thicknessFactor (espace du maillage)
    TextureRef thicknessTexture;       // thicknessTexture (G)
    float attenuationDistance = 0.0f;  // attenuationDistance ; 0 = infinie (défaut Khronos : +inf ; la spec exige > 0)
    core::Vec3 attenuationColor{1.0f}; // attenuationColor (linéaire)
    bool operator==(const VolumeData &) const = default;
};

// Parallax occlusion mapping (M10 bis, Q3) : aucune extension glTF ne porte de carte de hauteur ; ces champs viennent seulement de
// `material.parallax` des fichiers d'objet, jamais lus ni écrits dans un glTF. Valeurs par défaut proposées (A139, Q3).
struct ParallaxData
{
    TextureRef heightMap;      // hauteur dans R (1 = haut)
    float heightScale = 0.02f; // profondeur en unités d'UV (Unity : 0,02)
    int minSteps = 8;          // parallaxMinSteps (vue de face)
    int maxSteps = 32;         // parallaxMaxSteps (vue rasante)
    bool operator==(const ParallaxData &) const = default;
};

inline constexpr float kDefaultIor = 1.5f; // KHR_materials_ior

struct MaterialData
{
    std::string name;
    core::Vec4 baseColorFactor{1.0f};
    TextureRef baseColor;
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    TextureRef metallicRoughness; // B = métal, G = rugosité
    TextureRef normal;
    TextureRef occlusion; // R
    TextureRef emissive;
    core::Vec3 emissiveFactor{0.0f};
    float emissiveStrength = 1.0f; // KHR_materials_emissive_strength
    AlphaMode alphaMode = AlphaMode::kOpaque;
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
    bool unlit = false; // KHR_materials_unlit
    // M10 bis L3 : extensions de matériau (données seulement, voir plus haut).
    std::optional<ClearcoatData> clearcoat;
    std::optional<SheenData> sheen;
    std::optional<TransmissionData> transmission;
    std::optional<VolumeData> volume;
    float ior = kDefaultIor;              // KHR_materials_ior (écrit dans un glTF seulement s'il diffère de 1,5)
    std::optional<ParallaxData> parallax; // fichiers d'objet seulement (jamais dans un glTF)
};

struct CameraData
{
    std::string name;
    bool perspective = true;
    float yfov = 0.8f;
    float aspectRatio = 0.0f; // 0 = celui de la fenêtre
    float znear = 0.1f;
    float zfar = 0.0f; // 0 = infini
    float xmag = 1.0f;
    float ymag = 1.0f;
};

enum class LightKind : std::uint8_t
{
    kDirectional,
    kPoint,
    kSpot,
};

// KHR_lights_punctual : la lumière éclaire vers -Z de son nœud. Intensité en candelas (ponctuelle, spot) ou lux (directionnelle).
struct LightData
{
    std::string name;
    LightKind kind = LightKind::kPoint;
    core::Vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 0.0f; // 0 = infinie
    float innerConeAngle = 0.0f;
    float outerConeAngle = 0.7853982f;
};

struct NodeData
{
    std::string name;
    int parent = -1;
    std::vector<int> children;
    core::Vec3 translation{0.0f};
    core::Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    core::Vec3 scale{1.0f};
    int mesh = -1;
    int skin = -1;
    int camera = -1;
    int light = -1;

    core::Mat4 localMatrix() const;
};

struct SkinData
{
    std::string name;
    std::vector<int> joints;                     // nœuds
    std::vector<core::Mat4> inverseBindMatrices; // un par articulation (identité si le fichier n'en donne pas)
    int skeleton = -1;
};

enum class AnimationPath : std::uint8_t
{
    kTranslation,
    kRotation,
    kScale,
    kWeights,
};

enum class Interpolation : std::uint8_t
{
    kLinear,
    kStep,
    kCubicSpline,
};

// Une piste : `times` croissants (secondes) ; `values` à plat, `componentCount` flottants par clé (3 pour translation et échelle,
// 4 pour la rotation) ; en kCubicSpline, trois groupes par clé (tangente d'entrée, valeur, tangente de sortie).
struct AnimationChannel
{
    int node = -1;
    AnimationPath path = AnimationPath::kTranslation;
    Interpolation interpolation = Interpolation::kLinear;
    std::uint32_t componentCount = 3;
    std::vector<float> times;
    std::vector<float> values;
};

struct AnimationData
{
    std::string name;
    std::vector<AnimationChannel> channels;
    float duration = 0.0f; // dernière clé de toutes les pistes
};

struct SceneData
{
    std::string name;
    std::vector<int> roots;
};

struct ModelStats
{
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    std::size_t primitives = 0;
};

struct Model
{
    std::vector<MeshData> meshes;
    std::vector<MaterialData> materials;
    std::vector<TextureData> textures;
    std::vector<ImageData> images;
    std::vector<SamplerData> samplers;
    std::vector<CameraData> cameras;
    std::vector<LightData> lights;
    std::vector<NodeData> nodes;
    std::vector<SkinData> skins;
    std::vector<AnimationData> animations;
    std::vector<SceneData> scenes;
    int defaultScene = -1;

    // Matrices monde de tous les nœuds (parent avant enfant), à partir de leurs TRS.
    std::vector<core::Mat4> worldMatrices() const;
    ModelStats stats() const;
    // Vérifie que tous les indices sont dans les bornes et que les attributs ont la bonne longueur. kParse sinon.
    core::Result<> validate() const;
};

// M10 bis (G1090) : pose `sourceFingerprint` sur chaque primitive de `model` (empreinte de sa géométrie actuelle).
void stampSourceFingerprints(Model &model) noexcept;

// `.gltf` (JSON, tampons et images externes ou en data URI) ou `.glb` (binaire). Les images externes ne sont pas lues : leur chemin
// est rendu absolu. Erreurs : kIo (fichier), kParse (contenu invalide), kUnsupported (extension requise inconnue, Draco…).
core::Result<Model> loadGltf(const std::filesystem::path &path);
// Même lecture ; `beforeRead` reçoit le fichier, puis chaque fichier de tampons (`.bin`) qu'il cite, juste avant qu'il soit lu : daté à
// ce moment, un fichier remplacé pendant sa lecture se voit au contrôle suivant (`ModelLoader::loadShared`).
core::Result<Model> loadGltf(const std::filesystem::path &path, const std::function<void(const std::filesystem::path &)> &beforeRead);
// Contenu en mémoire ; `baseDir` résout les URI relatives ; `name` sert aux messages.
core::Result<Model> parseGltf(std::span<const std::byte> bytes, const std::filesystem::path &baseDir, std::string_view name);
// Écrit le modèle en `.glb` (un seul fichier, images incluses) ou en `.gltf` (JSON + `<nom>.bin` à côté ; les images incluses
// sont mises dans le .bin). Le format suit l'extension de `path`. Sert à l'aller-retour des tests et aux modèles générés.
core::Result<> saveGltf(const Model &model, const std::filesystem::path &path);

} // namespace orosmo::assets
