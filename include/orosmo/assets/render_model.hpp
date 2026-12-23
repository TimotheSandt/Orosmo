// Modèle importé prêt à dessiner (ASSET-01 + REN-10) : chaque primitive devient un `renderer::Mesh` aux sommets PBR, chaque matériau
// glTF un `renderer::PbrMaterial` (textures par le `TextureCache` : couleur et émission en sRGB, le reste en linéaire), et chaque
// nœud qui porte un maillage un dessin. Une primitive dessinée par plusieurs nœuds garde un seul jeu de tampons (une tranche du
// modèle par dessin, `SceneRenderer::recordModelSlice`), sauf pour les nœuds skinnés d'un modèle `skinnable` : chacun a son
// propre maillage GPU, sortie du skinning de SA pose.
//
// M10 L7c-8 (REN-16) : lightmaps. Les primitives qui ont un `uv1` (TEXCOORD_1 du fichier, ou UV2 générées :
// `generateModelLightmapUvs`) l'envoient au GPU (second flux, M10 L7c-1). La place dans les lightmaps est donnée PAR DESSIN
// (`setItemLightmaps`), pas par maillage : une primitive dessinée par plusieurs nœuds, ou un modèle dessiné à plusieurs endroits,
// a une place par dessin (elle voyage dans le bloc du modèle, `Mesh::setLightmap`). Les programmes des maillages étant imposés
// (`Mesh::setProgram`), leur variante avec lightmap l'est aussi (`setLightmapDefines`, `Mesh::setLightmapProgram`).
#pragma once

#include "orosmo/assets/geometry_cache.hpp"
#include "orosmo/assets/model.hpp"
#include "orosmo/assets/texture_cache.hpp"
#include "orosmo/core/error.hpp"
#include "orosmo/renderer/blend_mode.hpp"
#include "orosmo/renderer/camera.hpp"
#include "orosmo/renderer/material.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/scene_renderer.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace orosmo::assets
{

// Mode alpha de glTF → mode de fusion du renderer (REN-37) : OPAQUE → kOpaque, MASK → kMask, BLEND → kBlend.
renderer::BlendMode blendModeForAlpha(AlphaMode mode) noexcept;

// Matériau glTF → description PBR ; les textures viennent de `textures` (clé des images incluses : `sourceKey#imageN#<taille>-<empreinte
// des octets>`, propre au contenu).
core::Result<renderer::PbrMaterialDesc> pbrMaterialDesc(const Model &model, const MaterialData &material, TextureCache &textures,
                                                        const std::string &sourceKey);

// Sommets entrelacés de `renderer::kPbrVertexAttributeSizes` (16 flottants). Normales absentes : calculées par face et lissées
// par sommet ; tangentes absentes : calculées depuis les UV (repli (1, 0, 0, 1) sans UV) ; couleur absente : blanc.
// `RenderModel` lui passe la primitive de `flatShaded` quand NORMAL manque : les normales y sont alors plates.
std::vector<float> pbrVertices(const MeshPrimitive &primitive);

// glTF 2.0 (§3.7.2.1) : une primitive sans NORMAL est dessinée avec des normales plates, et ses tangentes sont ignorées. Rend
// alors une copie où chaque triangle a ses propres sommets (tous les attributs recopiés, articulations et poids compris), sa
// normale de face et des index 0, 1, 2… ; rend nullopt quand la primitive a ses normales (à dessiner telle quelle). Toute vue
// des sommets GPU d'un `RenderModel` (skinning, foule) part de cette primitive.
std::optional<MeshPrimitive> flatShaded(const MeshPrimitive &primitive);

struct RenderModelOptions
{
    const renderer::ShadowFeature *shadows = nullptr; // récepteur d'ombres si non nul
    std::vector<renderer::Define> extraDefines;       // ex. aovShaderDefines, forwardPlusDefines
    std::string sourceKey = "model";                  // nom du modèle dans le cache de textures et les noms de debug
    int scene = -1;                                   // -1 : scène par défaut (toutes les racines si le fichier n'en a pas)
    // ANIM-01 : les primitives qui ont des articulations reçoivent un tampon de sommets inscriptible par un compute (skinning GPU,
    // `anim::SkinnedModel`). Sans effet sur les autres primitives.
    bool skinnable = false;
    // G1461 : ce que les copies du même modèle partagent (géométrie, groupes des matériaux) ; celui du chargeur par défaut
    // (`ModelLoader::createRenderModel`). Nul : rien n'est partagé avec un autre modèle.
    GeometryCache *geometry = nullptr;
    // Faux : chaque maillage a ses propres sommets (réécrits à chaque pose par le skinning sur le processeur).
    bool shareVertices = true;
};

class RenderModel
{
  public:
    static core::Result<RenderModel> create(rhi::Device &device, const Model &model, TextureCache &textures,
                                            renderer::PbrShaderCache &shaders, std::shared_ptr<const renderer::PbrDefaults> defaults,
                                            const RenderModelOptions &options = {});

    // Matrice qui place tout le modèle dans le monde.
    void setRootTransform(const glm::mat4 &root) noexcept { root_ = root; }
    // Matrices monde des nœuds à utiliser (pose animée, `Model::worldMatrices` d'un modèle modifié) ; taille = nombre de nœuds.
    core::Result<> setNodeMatrices(std::vector<glm::mat4> world);
    // Même chose en échangeant les tableaux : `world` reçoit les matrices d'avant (sa mémoire sert à la pose suivante).
    core::Result<> exchangeNodeMatrices(std::vector<glm::mat4> &world);
    // Place les maillages (racine × nœud) sans rien dessiner : pour un modèle qui ne fait que projeter une ombre.
    void placeMeshes() noexcept;
    // Place d'un dessin dans le monde (racine × nœud) : le même maillage peut en avoir plusieurs.
    glm::mat4 itemMatrix(std::size_t item) const noexcept { return root_ * world_[static_cast<std::size_t>(items_[item].node)]; }
    // Enregistre un dessin par (nœud, primitive) de la scène choisie.
    core::Result<> draw(renderer::SceneRenderer &scene, const renderer::Camera &camera);
    // Recrée le groupe 1 de chaque matériau (`PbrMaterial::rebuild` : nouvel atlas d'ombres après `ShadowFeature::setSettings`,
    // réception ajoutée ou retirée avec `shadows`) et remplace, dans chaque maillage du modèle, le groupe (l'ancien handle est
    // détruit) et la variante de shader (réceptrice ou non). À appeler entre deux images, avant le prochain `draw`. Un matériau
    // dont la variante ou le groupe ne peut être créé garde les précédents, ses maillages aussi, et l'erreur est rendue (les
    // matériaux suivants ne sont pas traités). Limite : un groupe posé à la main (`mesh(i).setMaterialGroup(instance->group())`)
    // est remplacé par celui du matériau du fichier, et les lots de `anim::CrowdRenderer` gardent l'ancien handle (à recréer).
    core::Result<> rebuildMaterials(const renderer::ShadowFeature *shadows, renderer::PbrShaderCache &shaders);
    // M10 bis L20 : remplace le matériau `index` (`materials()`) par `material` sur chaque maillage qui l'utilise, comme `create` le
    // pose : variante (`shaders`, avec les `extraDefines` des options ; celle avec lightmap aussi), groupe 1, mode de fusion vu des
    // AOV et du renderer (kTransmission : passe « transmission »), faces, et le matériau lui-même pour un mélangé (OIT, G1101). Les
    // maillages, leurs tampons et leurs places ne changent pas (casters d'ombre, lightmaps et historique gardés). À appeler entre
    // deux images. Erreurs : indice hors bornes, matériau nul, variante non compilée (rien n'a changé).
    core::Result<> setMaterial(std::size_t index, std::shared_ptr<renderer::PbrMaterial> material, renderer::PbrShaderCache &shaders);
    // `setMaterial` en deux temps, pour changer plusieurs matériaux (ou plusieurs modèles) ensemble ou pas du tout :
    // `prepareMaterial` vérifie et compile les variantes sans rien changer (mêmes erreurs), `applyMaterial` pose ce qui est
    // préparé et ne peut pas échouer. Un `MaterialChange` sert une fois, sur le modèle qui l'a préparé, avant un autre
    // `create`, `rebuildMaterials` ou `setLightmapDefines` de ce modèle.
    struct MaterialChange
    {
        std::size_t index = 0;
        std::shared_ptr<renderer::PbrMaterial> material;
        std::shared_ptr<renderer::ShaderProgram> program;
        std::shared_ptr<renderer::ShaderProgram> lightmapProgram; // nul : pas de lightmap sur ce modèle
    };
    core::Result<MaterialChange> prepareMaterial(std::size_t index, std::shared_ptr<renderer::PbrMaterial> material,
                                                 renderer::PbrShaderCache &shaders) const;
    void applyMaterial(MaterialChange change);

    // M10 L7c-8 : place d'un dessin dans les lightmaps (`renderer::LightmapObject`) ; `lit` faux : ce dessin n'en a pas.
    struct ItemLightmap
    {
        bool lit = false;
        std::uint32_t page = 0;
        glm::vec4 scaleOffset{1.0f, 1.0f, 0.0f, 0.0f};
    };
    // Places des prochains `draw`, une par dessin (`items()`, même ordre) : chaque dessin règle alors la lightmap de son maillage
    // (`Mesh::setLightmap`, ou `clearLightmap` pour un dessin sans place ou au-delà de la liste). Vide (défaut) : `draw` ne touche
    // pas aux lightmaps des maillages (comportement d'avant : à l'appelant de les régler, ou rien).
    void setItemLightmaps(std::span<const ItemLightmap> lightmaps) { itemLightmaps_.assign(lightmaps.begin(), lightmaps.end()); }
    std::span<const ItemLightmap> itemLightmaps() const noexcept { return itemLightmaps_; }
    // Variante avec lightmap des programmes des maillages qui ont des UV2 : la leur (variante du matériau, `extraDefines` des
    // options) compilée avec `defines` en plus (`renderer::LightmapFeature::lightmapShaderDefines`, ex. OROSMO_LIGHTMAP), donnée
    // par `Mesh::setLightmapProgram`. `defines` vide : les variantes sont retirées. Gardées à jour par `rebuildMaterials`. Erreurs
    // de compilation ; les maillages déjà traités gardent leur variante.
    core::Result<> setLightmapDefines(renderer::PbrShaderCache &shaders, std::vector<renderer::Define> defines);
    const std::vector<renderer::Define> &lightmapDefines() const noexcept { return lightmapDefines_; }

    std::size_t drawCount() const noexcept { return items_.size(); }
    std::size_t meshCount() const noexcept { return meshes_.size(); }
    const std::vector<std::shared_ptr<renderer::PbrMaterial>> &materials() const noexcept { return materials_; }
    renderer::Mesh &mesh(std::size_t i) { return *meshes_[i]; }
    const renderer::Mesh &mesh(std::size_t i) const { return *meshes_[i]; }

    // Un dessin : le nœud qui le porte et le maillage GPU (indice de `mesh`).
    struct Item
    {
        int node = -1;
        std::size_t mesh = 0; // dans meshes_
    };
    // Origine d'un maillage GPU dans le `Model` : (maillage, primitive).
    struct MeshSource
    {
        std::size_t mesh = 0;
        std::size_t primitive = 0;
    };
    const std::vector<Item> &items() const noexcept { return items_; }
    const MeshSource &meshSource(std::size_t i) const noexcept { return sources_[i]; }
    // M10 L5 : matériau du maillage GPU `i` (son groupe lui est donné par `setMaterialGroup`, pas par `Mesh::setMaterial`).
    const std::shared_ptr<renderer::PbrMaterial> &meshMaterial(std::size_t i) const noexcept { return materials_[meshMaterials_[i]]; }
    // ANIM-01 : place du maillage GPU `i` dans la sortie de skinning commune à ses copies ; nul s'il n'est pas déformé.
    const std::shared_ptr<renderer::SkinnedGeometry::Output> &skinOutput(std::size_t i) const noexcept { return skinOutputs_[i]; }
    const std::vector<glm::mat4> &nodeMatrices() const noexcept { return world_; }

  private:
    void followMaterial(std::size_t mesh); // le groupe d'un matériau changé en place (`PbrMaterial::setParams`) atteint son maillage

    std::vector<std::unique_ptr<renderer::Mesh>> meshes_;      // une par primitive (unique_ptr : un Mesh déplacé garde ses tampons)
    std::vector<std::shared_ptr<SharedPrimitive>> geometries_; // un par maillage GPU : gardée pour les prochaines copies
    std::vector<std::shared_ptr<renderer::SkinnedGeometry::Output>> skinOutputs_; // un par maillage GPU (nul : pas déformé)
    std::vector<rhi::BindGroupHandle> materialGroups_; // un par maillage GPU : groupe de son matériau posé en dernier
    std::vector<std::shared_ptr<renderer::PbrMaterial>> materials_;
    std::vector<Item> items_;
    std::vector<std::uint32_t> historySlots_; // par dessin : emplacement d'historique de mouvement de son maillage (Mesh::setHistorySlot)
    std::vector<MeshSource> sources_;         // un par maillage GPU
    std::vector<std::size_t> meshMaterials_;  // un par maillage GPU : indice dans materials_
    std::vector<renderer::Define> extraDefines_;    // RenderModelOptions::extraDefines (variantes recréées par rebuildMaterials)
    std::vector<ItemLightmap> itemLightmaps_;       // M10 L7c-8 : un par dessin, ou vide
    std::vector<renderer::Define> lightmapDefines_; // M10 L7c-8 : vide : pas de variante avec lightmap
    std::vector<glm::mat4> world_;
    glm::mat4 root_{1.0f};
};

} // namespace orosmo::assets
