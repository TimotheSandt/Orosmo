// Maillage : géométrie (sommets, index, instances optionnelles), transformation, textures liées, constantes de shader. Se dessine
// par `SceneRenderer::drawMesh` ; ne garde aucun état global et ne se « lie » pas.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/aov.hpp"
#include "orosmo/renderer/culling.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/shader_library.hpp"
#include "orosmo/renderer/transform_history.hpp"
#include "orosmo/rhi/device.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

class PbrMaterial;

struct MeshData
{
    std::vector<float> vertices;
    std::vector<std::uint32_t> indices;
    // Taille en flottants (1 à 4) de chaque attribut ; emplacement 0, 1, 2... dans l'ordre. Le pas est leur somme.
    std::vector<std::uint32_t> attributeSizes;
    // Attributs par instance (emplacements à la suite des attributs de sommet) ; vide : pas d'instanciation.
    std::vector<float> instances;
    std::vector<std::uint32_t> instanceAttributeSizes;
    std::string name = "mesh";
    // Usages en plus du tampon de sommets (ex. kStorage : écrit par un compute, skinning ANIM-01).
    rhi::BufferUsage extraVertexUsage = rhi::BufferUsage::kNone;
    // M10 L7c-1 : UV2 des lightmaps (TEXCOORD_1), 2 flottants par sommet, dans un SECOND flux de sommets (tampon à part, liaison
    // `Mesh::kLightmapUvBinding`, emplacement `Mesh::kLightmapUvLocation`) : la disposition de `vertices` ne change pas. Vide :
    // aucune UV2 (défaut).
    std::vector<float> lightmapUvs;
};

// Texture liée au groupe 1 du maillage : handles non possédés (leur propriétaire doit les garder vivants).
struct TextureBinding
{
    rhi::TextureHandle texture;
    rhi::SamplerHandle sampler;
};

// Historique pour les vecteurs de mouvement (REN-21) : `TransformHistory`, `TransformTrack` (transform_history.hpp).

// Disposition des sommets d'un maillage : commune à ses copies (`Mesh::share`).
struct VertexLayouts
{
    std::vector<rhi::VertexBufferLayout> buffers;
    std::vector<rhi::VertexAttribute> attributes;
};

// Place d'un maillage dans des tampons communs, déjà écrits ; `owner` la garde tant que le maillage vit.
struct MeshPlacement
{
    std::shared_ptr<GpuBuffer> vertices;
    std::uint32_t firstVertex = 0;
    std::shared_ptr<GpuBuffer> indices;
    std::shared_ptr<const void> owner;
};

class Mesh
{
  public:
    Mesh() = default;
    ~Mesh() { reset(); }
    Mesh(const Mesh &) = delete;
    Mesh &operator=(const Mesh &) = delete;
    Mesh(Mesh &&other) noexcept { swap(other); }
    Mesh &operator=(Mesh &&other) noexcept
    {
        if (this != &other)
        {
            reset();
            swap(other);
        }
        return *this;
    }

    static core::Result<Mesh> create(rhi::Device &device, const MeshData &data) { return create(device, data, nullptr); }
    // G1464 : `placement` non nul : les sommets et les index sont déjà dans des tampons communs à d'autres maillages (`MeshPool`).
    static core::Result<Mesh> create(rhi::Device &device, const MeshData &data, const MeshPlacement *placement);
    // G1461 : un autre objet de la même géométrie : les mêmes tampons (sommets, index, instances exclues), sans copie ni envoi ; sa
    // transformation, son programme, son matériau et ses réglages sont à lui (ceux d'un maillage neuf). Les tampons vivent tant qu'un
    // des maillages les garde ; `updateVertices` sur l'un d'eux lui donne d'abord ses propres sommets. kInvalidArgument : maillage
    // vide ou à instances.
    core::Result<Mesh> share(const std::string &name) const;
    // G1461 : sommets lus dans `vertices` à partir du sommet `firstVertex` (même disposition, même nombre) : la place d'un personnage
    // dans la sortie de skinning commune à ses copies. `owner` est gardé tant que le maillage lit cette place. La boîte et les sommets
    // de `create` ne valent plus (`staticVertices` faux).
    void setVertexSource(std::shared_ptr<GpuBuffer> vertices, std::uint32_t firstVertex, std::shared_ptr<const void> owner) noexcept;

    // Programme imposé (ancien chemin, gardé). Sans programme, `SceneRenderer::drawMesh(Mesh &)` le choisit au dessin (A75.3) : celui du
    // matériau (`setMaterial`), sinon le programme par défaut de la scène pour la disposition kColored (`MeshBuilder`), compilés
    // avec `SceneRenderer::shaderDefines()` et recompilés quand ces définitions changent.
    void setProgram(std::shared_ptr<ShaderProgram> program) { program_ = std::move(program); }
    // API-26 : programme de ses dessins INSTANCIÉS (`InstanceRenderer` par `app::SceneRenderSystem`, entités `kInstanced`), à la place
    // du programme par défaut de l'InstanceRenderer ; ex. la variante instanciée réceptrice d'ombres. Nul : le défaut.
    void setInstancedProgram(std::shared_ptr<ShaderProgram> program) { instancedProgram_ = std::move(program); }
    const std::shared_ptr<ShaderProgram> &instancedProgram() const noexcept { return instancedProgram_; }
    // M10 L7c-6 : programme de ses dessins AVEC lightmap (`setLightmap`, UV2 et `LightmapFeature` chargé), compilé avec
    // `SceneRenderer::lightmapShaderDefines()` (il lit l'UV2 à l'emplacement 11 et la liaison 11 du groupe 0), à la place du
    // programme imposé par `setProgram`, qui sert aux dessins sans lightmap. Sans lui, un maillage au programme imposé ne lit pas
    // de lightmap ; un maillage sans programme imposé n'en a pas besoin (variante résolue au dessin). Nul : aucun.
    void setLightmapProgram(std::shared_ptr<ShaderProgram> program) { lightmapProgram_ = std::move(program); }
    const std::shared_ptr<ShaderProgram> &lightmapProgram() const noexcept { return lightmapProgram_; }
    // A75.5 : matériau PBR partagé, gardé vivant par le maillage. Son groupe 1 (`PbrMaterial::group`, suivi même après
    // `PbrMaterial::rebuild`) remplace les textures et le groupe donné par `setMaterialGroup` ; sa variante choisit le programme
    // au dessin (sauf programme imposé par `setProgram`). Règle aussi les faces éliminées (A75.15 : kBack, kNone si le matériau est
    // double face) et le mode de fusion vu des AOV (`setAovMaterial`, AOV demandés gardés) ; les deux restent modifiables après.
    // Nul : retire le matériau (faces et fusion gardent leur valeur).
    void setMaterial(std::shared_ptr<PbrMaterial> material);
    const std::shared_ptr<PbrMaterial> &material() const noexcept { return material_; }
    // Textures aux liaisons 0, 1, 2... du groupe 1 (dans l'ordre).
    core::Result<> setTextures(std::span<const TextureBinding> textures);
    // Groupe 1 fourni par l'appelant (non possédé : il doit vivre jusqu'au dernier dessin), à la place des textures ; ex. le groupe
    // des récepteurs d'ombres (ShadowFeature::receiverGroup). Un groupe nul retire le groupe 1.
    void setMaterialGroup(rhi::BindGroupHandle group) noexcept;
    // Octets du bloc push_constant du programme (le premier entier est réservé au drapeau fil de fer, voir mesh.frag).
    void setPushConstants(std::span<const std::byte> bytes) { pushConstants_.assign(bytes.begin(), bytes.end()); }

    // Position, rotation (degrés, X puis Y puis Z) et échelle ; chacune retire une matrice donnée par `setModelMatrix`.
    void setPosition(const glm::vec3 &position)
    {
        position_ = position;
        hasMatrix_ = false;
        transformDirty_ = true;
    }
    void setRotation(const glm::vec3 &degrees)
    {
        rotation_ = degrees;
        hasMatrix_ = false;
        transformDirty_ = true;
    }
    void setScale(const glm::vec3 &scale)
    {
        scale_ = scale;
        hasMatrix_ = false;
        transformDirty_ = true;
    }
    // Matrice du modèle donnée telle quelle (nœud glTF, os, quaternion…), à la place de position, rotation et échelle.
    void setModelMatrix(const glm::mat4 &matrix)
    {
        matrix_ = matrix;
        hasMatrix_ = true;
        transformDirty_ = true;
    }
    // Faces éliminées (défaut kNone : les deux faces sont dessinées, comme avant M6). Le sens direct est anti-horaire (glTF).
    void setCullMode(rhi::CullMode cull) noexcept { cull_ = cull; }
    rhi::CullMode cullMode() const noexcept { return cull_; }
    // Sens direct du dernier `prepareTransform` : anti-horaire, ou horaire quand la matrice du modèle est un miroir (déterminant
    // négatif, ex. échelle (-1, 1, 1)) qui retourne l'ordre des sommets à l'écran. Porté par le pipeline de CHAQUE dessin
    // (`SceneRenderer::drawMesh`) : élimination des faces et `gl_FrontFacing` restent justes sous un miroir.
    rhi::FrontFace frontFace() const noexcept { return mirrored_ ? rhi::FrontFace::kClockwise : rhi::FrontFace::kCounterClockwise; }
    const glm::vec3 &position() const noexcept { return position_; }
    const glm::vec3 &rotation() const noexcept { return rotation_; }
    const glm::vec3 &scale() const noexcept { return scale_; }
    glm::mat4 modelMatrix() const;
    // Calcule le bloc du modèle (`modelBlock()`) côté CPU seulement, sans écrire le tampon propre du maillage (perf M5) : c'est ce
    // que font `SceneRenderer::drawMesh` et `TransparentFeature::submit`, qui copient ensuite le bloc dans la tranche de l'image
    // (anneau par image en vol). Le tampon du maillage (`modelGroup()`) n'est alors plus à jour : `uploadTransform` le rattrape.
    // `origin` : rendu relatif à la caméra (REN-02) : la translation est position - origin (origin = position de la caméra).
    core::Result<> prepareTransform(const glm::vec3 &origin = glm::vec3(0.0f), const TransformHistory &history = {});
    // `prepareTransform`, puis envoie le bloc dans le tampon propre du maillage (`modelGroup()`, groupe 2 sans décalage) s'il a
    // changé depuis le dernier envoi. Pour un appelant qui lie lui-même `modelGroup()` ; écrire ce tampon pendant qu'une image en
    // vol le lit encore coûte une copie ordonnée (OpenGL : glBufferSubData, Vulkan : transfert), d'où le passage par l'anneau.
    core::Result<> uploadTransform(const glm::vec3 &origin = glm::vec3(0.0f), const TransformHistory &history = {});
    // REN-21 : emplacement d'historique de mouvement des prochains `prepareTransform`, pour un maillage dessiné plusieurs fois par
    // image (ex. un nœud glTF par dessin, `assets::RenderModel`) : chaque emplacement garde SA matrice de l'image précédente, et
    // un dessin immobile n'hérite pas de celle d'un autre. 0 par défaut (un seul dessin logique).
    void setHistorySlot(std::uint32_t slot);
    std::uint32_t historySlot() const noexcept { return historySlot_; }

    // Identifiant écrit dans l'AOV `kObjectId` (REN-21) ; 0 = aucun objet (valeur d'effacement).
    void setObjectId(std::uint32_t id) noexcept
    {
        objectId_ = id;
        transformDirty_ = true; // l'identifiant voyage dans le bloc du modèle
    }
    std::uint32_t objectId() const noexcept { return objectId_; }
    // API-24 : le dessin reçoit-il les ombres du plugin d'ombres (défaut : oui) ? Un bit du bloc du modèle (`info.y`), lu par le
    // programme récepteur (shadow_receiver.glsl) : faux, aucune image d'ombre n'assombrit ce maillage (cascades, deux résolutions,
    // ombres dédiées, projecteurs), même pipeline. Comme la matrice, il voyage dans le bloc copié par CHAQUE dessin : un maillage
    // partagé peut le changer entre deux `SceneRenderer::drawMesh`. Sans effet sur la projection d'ombre (caster) ni sans récepteur.
    void setReceivesShadows(bool receives) noexcept
    {
        if (receives != receivesShadows_)
        {
            receivesShadows_ = receives;
            transformDirty_ = true;
        }
    }
    bool receivesShadows() const noexcept { return receivesShadows_; }
    // API-40 : lueur du dessin (émission propre). `rgb` : émission linéaire (couleur × force), ajoutée à la couleur éclairée ;
    // `a` > 0 : elle REMPLACE l'émission du matériau PBR (facteur et carte), `a` = 0 : le matériau garde la sienne (défaut :
    // (0, 0, 0, 0), rien de changé). Voyage dans le bloc du modèle (`info.z`, `info.w` : deux demi-flottants chacun, lus par
    // mesh.vert, mesh_textured.vert et mesh_pbr.vert) : un maillage partagé peut la changer entre deux `drawMesh`. Les dessins
    // instanciés et les foules n'en ont pas (lueur nulle). Valeur non finie ou négative : 0 ; au-delà de 65504 : 65504.
    void setGlow(const glm::vec4 &glow) noexcept;
    const glm::vec4 &glow() const noexcept { return glow_; }
    // M10 L3 : rugosité et métal écrits dans l'AOV `Aov::kMaterial` (lu par les réflexions écran, `SsrFeature`) par les
    // programmes par défaut (mesh.frag), qui n'ont pas de matériau PBR : sans appel, (0,5 ; 0) comme avant. Bornés à [0, 1]
    // (non fini : 0), quantifiés sur 8 bits ; voyagent dans le bloc du modèle (`info.y` : bit 1 « réglé », rugosité bits 8 à 15,
    // métal bits 16 à 23) et peuvent changer entre deux `drawMesh` d'un maillage partagé. Sans effet sur l'éclairage de mesh.frag
    // ni sur un matériau PBR (mesh_pbr.frag écrit les siens). `clearSurface` revient à (0,5 ; 0).
    void setSurface(float roughness, float metallic) noexcept;
    void clearSurface() noexcept;
    bool hasSurface() const noexcept { return surfaceBits_ != 0; }
    // Valeurs envoyées (quantifiées) ; (0,5 ; 0) sans `setSurface`.
    glm::vec2 surface() const noexcept;
    // M10 L7c-6 : lightmap du dessin (`LightmapObject` de lightmap.hpp) : page du tableau de textures de `LightmapFeature` et
    // `scaleOffset` (UV de la page = UV2 × xy + zw). Voyage dans le bloc du modèle (page + 1 dans les bits 24 à 31 de `info.y`,
    // 0 : pas de lightmap ; `lightmapScaleOffset`) : un maillage partagé peut la changer entre deux `drawMesh`. Lue seulement par
    // un programme compilé avec `OROSMO_LIGHTMAP`, pour un maillage qui a des UV2 (`hasLightmapUvs`) ; sinon sans effet. Page
    // au-delà de `kMaxLightmapPages - 1` ou `scaleOffset` non fini : pas de lightmap (`clearLightmap`).
    static constexpr std::uint32_t kMaxLightmapPages = 255;
    void setLightmap(std::uint32_t page, const glm::vec4 &scaleOffset) noexcept;
    void clearLightmap() noexcept;
    bool hasLightmap() const noexcept { return lightmapPage_ != 0; }
    std::uint32_t lightmapPage() const noexcept { return lightmapPage_ == 0 ? 0 : lightmapPage_ - 1; } // 0 aussi sans lightmap
    const glm::vec4 &lightmapScaleOffset() const noexcept { return lightmapScaleOffset_; }
    // Matériau vu des AOV (REN-41) : mode de fusion (appliqué au pipeline : mélange sur la couleur, profondeur non écrite pour les
    // transparents) et AOV demandés explicitement ; un transparent n'écrit AUCUN AOV par défaut.
    void setAovMaterial(const AovMaterial &material) noexcept { aovMaterial_ = material; }
    const AovMaterial &aovMaterial() const noexcept { return aovMaterial_; }

    // Écrit `data` à partir du flottant `offsetFloats` ; ne change ni la taille ni les index.
    core::Result<> updateVertices(std::span<const float> data, std::size_t offsetFloats = 0);
    // Nombre d'écritures réussies par `updateVertices` : change quand la forme change (vues d'ombre gardées, G1317).
    std::uint64_t vertexRevision() const noexcept { return vertexRevision_; }
    core::Result<> updateInstances(std::span<const float> data, std::size_t offsetFloats = 0);

    void reset() noexcept;
    bool valid() const noexcept { return device_ != nullptr && vertexBuffer_ != nullptr && vertexBuffer_->valid(); }
    // API-26 : boîte des positions des sommets (attribut 0, dans le repère du maillage), calculée par `create` ; vide (non `valid`)
    // quand l'attribut 0 a moins de trois composantes. Sert au rejet des casters instanciés par vue d'ombre.
    const Aabb &localBounds() const noexcept { return localBounds_; }
    // G1340 : faux si les sommets du GPU ont pu quitter ceux de `create` (`updateVertices`, tampon écrit par un compute : usage
    // kStorage, skinning) : `localBounds` ne les borne alors plus.
    bool staticVertices() const noexcept { return staticVertices_; }
    // G1480 : boîte (repère du maillage) des sommets tels qu'ils sont dessinés : `localBounds`, ou, pour des sommets déformés, celle que
    // donne qui les écrit (`setDeformedBounds`) ; vide (non `valid`) : inconnue, le dessin n'est jamais écarté. Lue par le rejet hors champ
    // de la scène, des captures de sondes et des vues d'ombre.
    const Aabb &vertexBounds() const noexcept { return staticVertices_ ? localBounds_ : deformedBounds_; }
    // Sans effet sur un maillage aux sommets de `create`. Vaut jusqu'au prochain appel, `updateVertices` ou `setVertexSource`.
    void setDeformedBounds(const Aabb &box) noexcept { deformedBounds_ = box; }
    // M10 L5 (REN-43) : aire des triangles (attribut 0, repère du maillage), calculée par `create` (liste de triangles, indexée ou
    // non) ; 0 quand l'attribut 0 a moins de trois composantes. Donne l'intensité de la lumière d'un objet lumineux (glow_light.hpp).
    float localArea() const noexcept { return localArea_; }
    const std::shared_ptr<ShaderProgram> &program() const noexcept { return program_; }
    std::uint32_t indexCount() const noexcept { return indexCount_; }
    std::uint32_t instanceCount() const noexcept { return instanceCount_; }
    bool instanced() const noexcept { return instanceCount_ > 1 || !instanceSizes_.empty(); }
    const std::vector<rhi::VertexBufferLayout> &vertexBuffers() const noexcept { return layouts_->buffers; }
    const std::vector<rhi::VertexAttribute> &vertexAttributes() const noexcept { return layouts_->attributes; }
    const std::shared_ptr<const VertexLayouts> &layouts() const noexcept { return layouts_; }
    // Tampon des sommets et premier sommet de CE maillage dedans : 0 pour `create`, sa place dans un tampon commun pour un personnage
    // animé (`setVertexSource`) ou un maillage d'une réserve (`MeshPool`). Tout dessin donne `vertexOffset()` à `drawIndexed` (décalage de
    // sommet) ; toute lecture part de `vertexOffset() × stride`.
    rhi::BufferHandle vertexBuffer() const noexcept { return vertexBuffer_ ? vertexBuffer_->handle() : rhi::BufferHandle{}; }
    std::int32_t vertexOffset() const noexcept { return static_cast<std::int32_t>(firstVertex_); }
    std::uint64_t vertexBufferSize() const noexcept { return vertexBytes_; } // octets de ses sommets (copie dans un pool, REN-29)
    const std::shared_ptr<GpuBuffer> &vertexStorage() const noexcept { return vertexBuffer_; }
    rhi::BufferHandle instanceBuffer() const noexcept { return instanceBuffer_.handle(); }
    // M10 L7c-1 : second flux de sommets des UV2 (`MeshData::lightmapUvs`), à part de `vertexBuffers()` / `vertexAttributes()`
    // (qui ne le décrivent pas : les dessins qui ne lisent pas l'UV2 ne changent pas). Un programme compilé avec `OROSMO_LIGHTMAP`
    // le lit à l'emplacement 11 ; le dessin ajoute alors `lightmapUvLayout()` et `lightmapUvAttribute()` à son état et lie le tampon
    // à la liaison 2 (`SceneRenderer`). L'instanciation garde la liaison 1.
    static constexpr std::uint32_t kLightmapUvBinding = 2;
    static constexpr std::uint32_t kLightmapUvLocation = 11;
    static rhi::VertexBufferLayout lightmapUvLayout() noexcept;
    static rhi::VertexAttribute lightmapUvAttribute() noexcept;
    bool hasLightmapUvs() const noexcept { return lightmapUvBuffer_ != nullptr; }
    rhi::BufferHandle lightmapUvBuffer() const noexcept { return lightmapUvBuffer_ ? lightmapUvBuffer_->handle() : rhi::BufferHandle{}; }
    rhi::BufferHandle indexBuffer() const noexcept { return indexBuffer_ ? indexBuffer_->handle() : rhi::BufferHandle{}; }
    rhi::BindGroupHandle modelGroup() const noexcept { return modelGroup_; }
    // Bloc ModelBlock (std140, `kModelBlockSize` octets) du dernier `prepareTransform` / `uploadTransform` : copié par chaque dessin dans
    // sa propre tranche (`SceneRenderer::recordModelSlice`), pour qu'un maillage dessiné deux fois dans l'image garde les deux poses.
    static constexpr std::size_t kModelBlockSize = 224; // 208 avant M10 L7c-6 (`lightmapScaleOffset`)
    // Mot d'information du bloc (`uvec4 info` : objet, réception des ombres, surface, lueur), après les trois mat4 (M10 L6b).
    static constexpr std::size_t kModelBlockInfoOffset = 192;
    std::span<const std::byte> modelBlock() const noexcept { return modelBlock_; }
    // Groupe 1 du dessin : celui du matériau (`setMaterial`) s'il y en a un, sinon les textures ou le groupe donné.
    rhi::BindGroupHandle textureGroup() const noexcept;
    const std::vector<std::byte> &pushConstants() const noexcept { return pushConstants_; }

  private:
    void swap(Mesh &other) noexcept;

    rhi::Device *device_ = nullptr;
    core::Result<> createModelBlock(const std::string &name);

    // Partagés par les maillages de `share` (G1461).
    std::shared_ptr<GpuBuffer> vertexBuffer_;
    std::shared_ptr<GpuBuffer> indexBuffer_;
    std::shared_ptr<GpuBuffer> lightmapUvBuffer_; // M10 L7c-1
    std::shared_ptr<const void> vertexOwner_;     // place dans un tampon commun (`setVertexSource`) ; nul : sommets de `create`
    std::uint32_t firstVertex_ = 0;
    std::uint64_t vertexBytes_ = 0;
    GpuBuffer instanceBuffer_;
    GpuBuffer modelBuffer_;
    rhi::BindGroupHandle modelGroup_;
    rhi::BindGroupHandle textureGroup_;
    bool ownsTextureGroup_ = true; // faux : groupe donné par setMaterialGroup
    static const std::shared_ptr<const VertexLayouts> &noLayouts();
    static std::shared_ptr<const VertexLayouts> commonLayouts(VertexLayouts &&layouts);
    std::shared_ptr<const VertexLayouts> layouts_ = noLayouts(); // jamais nul
    std::vector<std::uint32_t> instanceSizes_;
    std::uint32_t indexCount_ = 0;
    std::uint64_t vertexRevision_ = 0;
    std::uint32_t instanceCount_ = 1;
    std::shared_ptr<ShaderProgram> program_;
    std::shared_ptr<ShaderProgram> instancedProgram_;
    std::shared_ptr<ShaderProgram> lightmapProgram_; // M10 L7c-6
    Aabb localBounds_ = Aabb::empty();
    Aabb deformedBounds_ = Aabb::empty(); // G1480
    bool staticVertices_ = true;          // G1340
    float localArea_ = 0.0f;              // M10 L5
    std::shared_ptr<PbrMaterial> material_;
    std::vector<std::byte> pushConstants_;
    glm::vec3 position_{0.0f};
    glm::vec3 rotation_{0.0f};
    glm::vec3 scale_{1.0f};
    glm::mat4 matrix_{1.0f};
    bool hasMatrix_ = false;
    rhi::CullMode cull_ = rhi::CullMode::kNone;
    bool mirrored_ = false; // déterminant de la matrice du modèle négatif (dernier prepareTransform)
    bool transformDirty_ = true;
    bool bufferStale_ = true; // modelBlock_ n'a pas encore été écrit dans modelBuffer_
    glm::vec3 uploadedOrigin_{0.0f};
    bool uploadedWithHistory_ = false; // mode d'historique du bloc écrit (prevModel distinct de model ou non)
    glm::mat4 uploadedPreviousWorld_{1.0f};
    glm::vec3 uploadedPreviousOrigin_{0.0f};
    // Historique de mouvement d'un dessin logique (emplacement `setHistorySlot`).
    std::vector<TransformTrack> history_ = std::vector<TransformTrack>(1); // un suivi par emplacement d'historique
    std::uint32_t historySlot_ = 0;
    std::uint32_t objectId_ = 0;
    bool receivesShadows_ = true;
    glm::vec4 glow_{0.0f};                      // API-40
    std::array<std::uint32_t, 2> glowPacked_{}; // `info.z`, `info.w` du bloc du modèle
    std::uint32_t surfaceBits_ = 0;             // M10 L3 : bits de `info.y` (0 : non réglé)
    std::uint32_t lightmapPage_ = 0;            // M10 L7c-6 : page + 1 (0 : pas de lightmap), bits 24 à 31 de `info.y`
    glm::vec4 lightmapScaleOffset_{1.0f, 1.0f, 0.0f, 0.0f};
    AovMaterial aovMaterial_;
    std::array<std::byte, kModelBlockSize> modelBlock_{};
};

// Vrai si `layouts` est la disposition de `mesh`, le même objet ou un égal (pipelines déjà trouvés, G1465).
bool sameVertexLayouts(const std::shared_ptr<const VertexLayouts> &layouts, const Mesh &mesh) noexcept;
bool equalLayouts(const VertexLayouts &x, const VertexLayouts &y) noexcept;

} // namespace orosmo::renderer
