// Matériaux PBR métal/rugosité (REN-10) et leurs variantes et instances (REN-11). Un `PbrMaterial` possède son bloc de paramètres
// (tampon uniforme) et son groupe 1 ; il garde ses textures vivantes (partagées). Ses variantes de shader (cartes présentes, alpha,
// double face, sans éclairage) sont des définitions de préprocesseur (A48 ; le RHI n'a pas de constantes de spécialisation, A71),
// compilées une fois par combinaison par `PbrShaderCache`. Une instance (`instantiate`) partage textures et variante et surcharge
// les paramètres.
//
// Disposition du groupe 1 (shaders/rhi/mesh_pbr.frag) : 0 couleur de base (sRGB), 1 métal/rugosité (B = métal, G = rugosité),
// 2 normale (espace tangent), 3 occlusion (R), 4 émission (sRGB), 5 bloc `MaterialBlock` (std140), 6 à 8 ombres (ShadowFeature).
// La couleur de base est à la liaison 0 comme dans la variante texturée de mesh.frag : les modes de debug (REN-35) la lisent.
//
// M10 bis L8 (REN-12b) : vernis (`clearcoat`, KHR_materials_clearcoat), tissu (`sheen`, KHR_materials_sheen) et parallax occlusion
// mapping (carte de hauteur). Leurs cartes sont aux liaisons 9 à 14 (`pbrMapBinding`), liées seulement si elles sont données, et
// déclarées seulement par les variantes qui les lisent : un matériau sans ces extensions a la même variante, les mêmes liaisons et
// la même image qu'avant. Canaux partagés comme glTF : rugosité du vernis dans G de sa carte, rugosité du tissu dans A de sa
// couleur (une seule liaison quand c'est la même texture). Budget de textures (A139 Q4) : `fitPbrTextureLimit`.
//
// M10 bis L9 (REN-12c, REN-38) : transmission (KHR_materials_transmission), volume (KHR_materials_volume) et indice de réfraction
// (KHR_materials_ior). La carte de transmission (R) et celle d'épaisseur (G) partagent la liaison 15 (A150 a) : la même texture
// (comme les exemples de Khronos) ou une seule des deux. Un matériau transmissif est dessiné après la copie de la scène opaque
// (`blend()` vaut kTransmission ; passe « transmission » de SceneRenderer) ; il lit la copie à la liaison 12 du groupe 0
// (`kTransmissionColorBinding`, transmission.hpp). Sans `transmission`, rien ne change (mêmes bits, même variante, même image).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/blend_mode.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/texture.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

class ShadowFeature;

enum class PbrMap : std::uint8_t
{
    kBaseColor,
    kMetallicRoughness,
    kNormal,
    kOcclusion,
    kEmissive,
    // M10 bis L8 : cartes des extensions (absentes : non liées).
    kClearcoat,          // clearcoatTexture : R = facteur (G = rugosité si c'est aussi kClearcoatRoughness)
    kClearcoatRoughness, // clearcoatRoughnessTexture : G
    kClearcoatNormal,    // clearcoatNormalTexture (espace tangent)
    kSheenColor,         // sheenColorTexture : RGB, sRGB (A = rugosité si c'est aussi kSheenRoughness)
    kSheenRoughness,     // sheenRoughnessTexture : A
    kHeight,             // carte de hauteur de la parallaxe : R (1 = surface) ; fichiers d'objet et API seulement (A139 Q3)
    // M10 bis L9 : liaison 15 pour les deux (même texture, ou une seule des deux ; deux textures différentes : l'épaisseur est
    // ignorée avec un avertissement, G1162).
    kTransmission, // transmissionTexture : R
    kThickness,    // thicknessTexture : G
};
inline constexpr std::size_t kPbrMapCount = 13;
inline constexpr std::size_t kPbrCoreMapCount = 5; // cartes 0 à 4 : toujours liées (texture neutre si absente)
inline constexpr std::uint32_t kPbrParamsBinding = 5;
// Liaison d'une carte dans le groupe 1 : 0 à 4 pour les cartes de base, 9 à 14 pour celles des extensions (6 à 8 : ombres), 15
// pour la transmission et l'épaisseur.
constexpr std::uint32_t pbrMapBinding(PbrMap map) noexcept
{
    const auto i = static_cast<std::uint32_t>(map);
    return i < kPbrCoreMapCount ? i : i >= static_cast<std::uint32_t>(PbrMap::kTransmission) ? 15u : i + 4u;
}

// Combinaison de variante : un bit par carte présente, puis les modes.
enum PbrFeature : std::uint32_t
{
    kPbrBaseColorMap = 1u << 0,
    kPbrMetallicRoughnessMap = 1u << 1,
    kPbrNormalMap = 1u << 2,
    kPbrOcclusionMap = 1u << 3,
    kPbrEmissiveMap = 1u << 4,
    kPbrAlphaMask = 1u << 5,   // seuil (discard)
    kPbrAlphaBlend = 1u << 6,  // alpha de la couleur de base écrit dans la sortie (mélange par le pipeline)
    kPbrDoubleSided = 1u << 7, // normale retournée sur les faces arrière
    kPbrUnlit = 1u << 8,       // KHR_materials_unlit : couleur de base seule
    kPbrShadows = 1u << 9,     // récepteur d'ombres (liaisons 6 à 8)
    // M10 bis L8 (REN-12b). Une carte ne compte qu'avec son extension ; aucune avec kPbrUnlit sauf la parallaxe.
    kPbrClearcoat = 1u << 10,                // vernis (bloc : facteur, rugosité, échelle de sa normale)
    kPbrClearcoatMap = 1u << 11,             // liaison 9
    kPbrClearcoatRoughnessMap = 1u << 12,    // liaison 10 (texture différente de celle du facteur)
    kPbrClearcoatNormalMap = 1u << 13,       // liaison 11
    kPbrSheen = 1u << 14,                    // tissu (bloc : couleur, rugosité)
    kPbrSheenColorMap = 1u << 15,            // liaison 12
    kPbrSheenRoughnessMap = 1u << 16,        // liaison 13 (texture différente de la couleur)
    kPbrParallax = 1u << 17,                 // carte de hauteur (liaison 14) : parallax occlusion mapping
    kPbrClearcoatRoughnessPacked = 1u << 18, // rugosité du vernis lue dans G de la carte du facteur (même texture)
    kPbrSheenRoughnessPacked = 1u << 19,     // rugosité du tissu lue dans A de la carte de couleur (même texture)
    // M10 bis L9 (REN-12c). Aucun avec kPbrUnlit.
    kPbrTransmission = 1u << 20,    // transmission et volume (bloc : facteur, ior, épaisseur, atténuation) ; lit la copie de la scène
    kPbrTransmissionMap = 1u << 21, // liaison 15, R : facteur de transmission
    kPbrThicknessMap = 1u << 22,    // liaison 15, G : épaisseur (même texture que la transmission, ou seule)
};

// Définitions de préprocesseur d'une combinaison (OROSMO_PBR_*), dans un ordre stable.
std::vector<Define> pbrDefines(std::uint32_t features);

// M10 bis L8 (A139 Q4) : textures échantillonnées par l'étage fragment de mesh_pbr.frag pour une variante et les définitions en
// plus du renderer : les 5 cartes de base (toujours déclarées), les ombres (2, kPbrShadows ou OROSMO_SHADOWS), l'IBL (2,
// OROSMO_IBL), la grille d'éclairage global (2, OROSMO_GI), la lightmap (1, OROSMO_LIGHTMAP), puis chaque carte d'extension
// déclarée. Le matériau le plus complet d'avant le lot en lit 12 ; avec toutes les extensions, 16 en canaux partagés, 18 sinon.
std::uint32_t pbrSampledTextureCount(std::uint32_t features, const std::vector<Define> &extraDefines = {});

struct PbrTextureFit
{
    std::uint32_t features = 0; // variante gardée
    std::uint32_t removed = 0;  // bits retirés (kPbrClearcoatNormalMap, puis kPbrParallax)
    std::uint32_t textures = 0; // textures de la variante gardée
    bool fits = true;           // faux : encore au-dessus de la limite après les deux retraits (le backend refusera le programme)
};
// Ramène une variante sous `limit` textures (Capabilities::maxSampledTexturesPerStage ; 0 = inconnue, rien n'est retiré) en
// retirant d'abord la normale du vernis, puis la parallaxe (A139 Q4). Une variante sans extension n'est jamais changée.
PbrTextureFit fitPbrTextureLimit(std::uint32_t features, const std::vector<Define> &extraDefines, std::uint32_t limit);

struct PbrParams
{
    glm::vec4 baseColorFactor{1.0f};
    glm::vec3 emissive{0.0f}; // facteur d'émission × force (KHR_materials_emissive_strength), linéaire
    float metallic = 1.0f;
    float roughness = 1.0f;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    float alphaCutoff = 0.5f;
    // M10 bis L8 : lus seulement si l'extension est active (`PbrMaterialDesc::clearcoat`, `sheen`, carte kHeight). Noms et défauts
    // de Khronos (KHR_materials_clearcoat, KHR_materials_sheen) ; parallaxe : défauts d'A139 Q3.
    float clearcoat = 0.0f;              // clearcoatFactor, [0, 1]
    float clearcoatRoughness = 0.0f;     // clearcoatRoughnessFactor (bornée à 0,03 comme la base)
    float clearcoatNormalScale = 1.0f;   // échelle de clearcoatNormalTexture
    glm::vec3 sheenColor{0.0f};          // sheenColorFactor, linéaire
    float sheenRoughness = 0.0f;         // sheenRoughnessFactor (bornée à 0,05 : domaine de l'albédo analytique)
    float heightScale = 0.02f;           // profondeur du relief en unités d'UV (>= 0)
    std::uint32_t parallaxMinSteps = 8;  // couches de la recherche vue de face, 1 à 256
    std::uint32_t parallaxMaxSteps = 32; // couches en vue rasante, minSteps à 256
    // M10 bis L9 : lus seulement avec `PbrMaterialDesc::transmission`. Noms et défauts de Khronos (KHR_materials_transmission,
    // KHR_materials_volume, KHR_materials_ior). Vérifiés : `kInvalidArgument` hors bornes.
    float transmission = 0.0f;        // transmissionFactor, [0, 1]
    float ior = 1.5f;                 // indice de réfraction, >= 1 (ne change que la réfraction : le reflet garde F0 0,04, G1161)
    float thickness = 0.0f;           // thicknessFactor, espace du maillage, >= 0 (0 : paroi fine, pas de décalage)
    float attenuationDistance = 0.0f; // attenuationDistance, >= 0 ; 0 = infinie (pas d'atténuation)
    glm::vec3 attenuationColor{1.0f}; // attenuationColor, linéaire, composantes dans [0, 1]
};

struct PbrMaterialDesc
{
    std::string name = "material";
    PbrParams params;
    std::array<std::shared_ptr<const Texture>, kPbrMapCount> maps{}; // nul = carte absente (texture neutre liée)
    BlendMode blend = BlendMode::kOpaque;                            // kOpaque, kMask ou kBlend depuis glTF (`blendModeForAlpha`)
    bool doubleSided = false;
    bool unlit = false;
    bool clearcoat = false; // M10 bis L8 : KHR_materials_clearcoat présent (variante kPbrClearcoat ; sans effet avec `unlit`)
    bool sheen = false;     // KHR_materials_sheen présent (variante kPbrSheen ; sans effet avec `unlit`)
    // M10 bis L9 : KHR_materials_transmission présent (variante kPbrTransmission, `blend()` kTransmission ; sans effet avec
    // `unlit`). Le volume et l'ior n'ont d'effet qu'avec elle (un verre épais sans transmission n'existe pas dans glTF).
    bool transmission = false;
    // La parallaxe est active quand `maps[kHeight]` est donnée.

    std::uint32_t features() const noexcept; // sans kPbrShadows (décidé par `PbrMaterial::create`)
};

// Textures neutres partagées par les matériaux sans carte : blanc (couleur, occlusion, métal/rugosité = facteurs seuls) et normale
// plate (0,5 ; 0,5 ; 1).
class PbrDefaults
{
  public:
    static core::Result<std::shared_ptr<PbrDefaults>> create(rhi::Device &device);
    const Texture &white() const noexcept { return white_; }
    const Texture &flatNormal() const noexcept { return flatNormal_; }

  private:
    Texture white_;
    Texture flatNormal_;
};

class PbrMaterial
{
  public:
    // `shadows` non nul : le groupe porte les liaisons des ombres et la variante est réceptrice (à recréer par `rebuild` si
    // l'atlas change, voir ShadowFeature::setSettings).
    static core::Result<std::shared_ptr<PbrMaterial>> create(rhi::Device &device, PbrMaterialDesc desc,
                                                             std::shared_ptr<const PbrDefaults> defaults,
                                                             const ShadowFeature *shadows = nullptr);
    ~PbrMaterial();
    PbrMaterial(const PbrMaterial &) = delete;
    PbrMaterial &operator=(const PbrMaterial &) = delete;

    // REN-11 : instance qui partage textures et variante, avec ses propres paramètres (son propre tampon et son groupe).
    core::Result<std::shared_ptr<PbrMaterial>> instantiate(const PbrParams &params, std::string name = {}) const;
    // Change les paramètres (envoi ordonné : les images en vol gardent les anciens).
    // Un matériau qui partage son groupe (`PbrMaterialPool`) reçoit d'abord le sien : `group()` change, les autres gardent le leur.
    core::Result<> setParams(const PbrParams &params);
    // Recrée le groupe 1 (ex. après un changement d'atlas d'ombres) ; `shadows` nul retire la réception, et `features()` suit
    // (bit kPbrShadows). En cas de succès, l'ancien groupe est DÉTRUIT : tout maillage qui l'a reçu par `group()` doit recevoir
    // le nouveau, et la variante de `features()` si la réception change, avant son prochain dessin. En cas d'échec, l'ancien
    // groupe et `features()` restent valides. Exemple (modèle glTF : `assets::RenderModel::rebuildMaterials` fait tout cela) :
    //
    //     shadows.setSettings(settings);                       // nouvel atlas
    //     if (auto r = material->rebuild(&shadows); r) {
    //         mesh.setMaterialGroup(material->group());
    //         mesh.setProgram(*shaderCache.program(material->features(), extraDefines));
    //     }
    //
    // Limite connue : le matériau ne connaît pas ses maillages ; c'est l'appelant qui les met à jour.
    core::Result<> rebuild(const ShadowFeature *shadows);

    rhi::BindGroupHandle group() const noexcept { return resources_ ? resources_->group : rhi::BindGroupHandle{}; }
    std::uint32_t features() const noexcept { return features_; }
    const PbrParams &params() const noexcept { return desc_.params; }
    const PbrMaterialDesc &desc() const noexcept { return desc_; }
    // M10 bis L9 : kTransmission pour un matériau transmissif (dessiné après la copie de la scène), sinon le mode donné.
    BlendMode blend() const noexcept { return (features_ & kPbrTransmission) != 0 ? BlendMode::kTransmission : desc_.blend; }
    bool doubleSided() const noexcept { return desc_.doubleSided; }
    const std::string &name() const noexcept { return desc_.name; }

    // Bloc std140 de mesh_pbr.frag (160 octets : les 80 d'avant M10 bis L8, puis vernis, tissu et parallaxe, puis transmission et
    // atténuation de M10 bis L9, déclarées seulement par la variante transmissive), vérifié par static_assert dans material.cpp.
    static constexpr std::size_t kParamsBlockSize = 160;

  private:
    friend class PbrMaterialPool;
    PbrMaterial() = default;
    // Tampon des paramètres et groupe 1, communs aux matériaux identiques d'un `PbrMaterialPool`.
    struct Resources
    {
        explicit Resources(rhi::Device &device) : device(device) {}
        ~Resources() { device.destroy(group); }
        Resources(const Resources &) = delete;
        Resources &operator=(const Resources &) = delete;
        rhi::Device &device;
        GpuBuffer params;
        rhi::BindGroupHandle group;
        std::vector<rhi::BindGroupEntry> entries;        // liaisons du groupe, sauf les paramètres
        std::array<std::byte, kParamsBlockSize> block{}; // contenu de `params`
        // Partagées au moins une fois : un dessin déjà enregistré d'un autre matériau les lit peut-être encore, elles ne sont plus
        // réécrites.
        bool shared = false;
    };
    // Matériau vérifié, sans tampon ni groupe.
    static core::Result<std::shared_ptr<PbrMaterial>> describe(rhi::Device &device, PbrMaterialDesc desc,
                                                               std::shared_ptr<const PbrDefaults> defaults);
    std::vector<rhi::BindGroupEntry> bindings(const ShadowFeature *shadows) const; // sauf les paramètres
    core::Result<> createParams();
    core::Result<> buildGroup(const ShadowFeature *shadows);

    rhi::Device *device_ = nullptr;
    PbrMaterialDesc desc_;
    std::shared_ptr<const PbrDefaults> defaults_;
    std::shared_ptr<Resources> resources_;
    std::uint32_t features_ = 0;
    const ShadowFeature *shadows_ = nullptr;
};

// Programmes PBR par combinaison de variante (shaders/rhi/mesh_pbr.vert + mesh_pbr.frag) et définitions en plus (AOV, forward+).
// Une combinaison déjà demandée rend le même programme ; le rechargement à chaud reste celui de la ShaderLibrary. M10 bis L8 : une
// variante qui lirait plus de textures que l'étage fragment n'en permet (`Capabilities::maxSampledTexturesPerStage` du
// périphérique de la bibliothèque) est compilée sans la normale du vernis, puis sans la parallaxe (`fitPbrTextureLimit`), avec un
// seul avertissement par cache ; le matériau garde ses cartes et son groupe.
class PbrShaderCache
{
  public:
    PbrShaderCache(ShaderLibrary &library, std::filesystem::path shaderDirectory)
        : library_(&library), shaderDirectory_(std::move(shaderDirectory))
    {
    }
    // A75.4 : depuis un `RenderContext` (sa bibliothèque et son dossier de shaders).
    explicit PbrShaderCache(const RenderContext &context) : PbrShaderCache(context.library(), context.shaderDirectory()) {}
    core::Result<std::shared_ptr<ShaderProgram>> program(std::uint32_t features, const std::vector<Define> &extraDefines = {});
    std::size_t size() const noexcept { return programs_.size(); }
    // Limite de textures appliquée aux variantes : celle du périphérique par défaut (0), ou plus basse (tests, ou pour garder des
    // unités à un shader à soi). À poser avant de demander des programmes.
    void setSampledTextureLimit(std::uint32_t limit) noexcept { limitOverride_ = limit; }
    std::uint32_t sampledTextureLimit() const noexcept;

  private:
    ShaderLibrary *library_;
    std::filesystem::path shaderDirectory_;
    std::uint32_t limitOverride_ = 0;
    bool warnedTextureLimit_ = false;
    std::map<std::pair<std::uint32_t, std::vector<Define>>, std::shared_ptr<ShaderProgram>> programs_;
};

// Matériaux des copies d'un même modèle (G1461) : `create` rend un matériau à part (ses paramètres se changent sans toucher aux
// autres), mais ceux dont les paramètres et les liaisons sont les mêmes partagent un tampon et un groupe 1, tant qu'aucun ne change :
// leurs dessins se regroupent. Rien n'est gardé vivant ici.
class PbrMaterialPool
{
  public:
    core::Result<std::shared_ptr<PbrMaterial>> create(rhi::Device &device, PbrMaterialDesc desc,
                                                      std::shared_ptr<const PbrDefaults> defaults, const ShadowFeature *shadows = nullptr);

  private:
    std::vector<std::weak_ptr<PbrMaterial::Resources>> held_;
};

// Disposition des sommets des maillages PBR (Mesh::create) : position 3, normale 3, uv 2, tangente 4 (w = signe), couleur 4.
inline constexpr std::array<std::uint32_t, 5> kPbrVertexAttributeSizes{3, 3, 2, 4, 4};
inline constexpr std::uint32_t kPbrVertexFloats = 16;

} // namespace orosmo::renderer
