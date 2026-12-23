// RHI-01 : Device et CommandEncoder (docs/03 §3). Style moderne, état explicite, handles opaques.
// Aucun type d'API graphique dans cet en-tête.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/rhi/capabilities.hpp"
#include "orosmo/rhi/handle.hpp"
#include "orosmo/rhi/types.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace orosmo::rhi
{

using orosmo::core::Error;
using orosmo::core::Result;

class CommandEncoder
{
  public:
    CommandEncoder() noexcept;
    virtual ~CommandEncoder() = default;
    CommandEncoder(const CommandEncoder &) = delete;
    CommandEncoder &operator=(const CommandEncoder &) = delete;

    // Identifiant unique dans le processus, jamais réutilisé (contrairement à l'adresse de l'encodeur, que l'allocateur
    // redonne souvent à l'encodeur de l'image suivante) : un cache par encodeur sait ainsi qu'il voit un encodeur neuf.
    std::uint64_t id() const noexcept { return id_; }

    // Passes (RHI-08, RHI-15). Hors passe : copies, dispatch, minuteries. Dans une passe : état, liaisons, dessins.
    virtual void beginRenderPass(const RenderPassDesc &desc) = 0;
    virtual void endRenderPass() = 0;

    virtual void setPipeline(PipelineHandle pipeline) = 0;
    virtual void setBindGroup(std::uint32_t slot, BindGroupHandle group, std::span<const std::uint32_t> dynamicOffsets = {}) = 0;
    virtual void setVertexBuffer(std::uint32_t slot, BufferHandle buffer, std::uint64_t offset = 0) = 0;
    virtual void setIndexBuffer(BufferHandle buffer, IndexType type, std::uint64_t offset = 0) = 0;
    virtual void setPushConstants(std::span<const std::byte> data) = 0;
    virtual void setViewport(const Viewport &viewport) = 0;
    virtual void setScissor(const Rect &rect) = 0;

    virtual void draw(std::uint32_t vertexCount, std::uint32_t instanceCount = 1, std::uint32_t firstVertex = 0,
                      std::uint32_t firstInstance = 0) = 0;
    virtual void drawIndexed(std::uint32_t indexCount, std::uint32_t instanceCount = 1, std::uint32_t firstIndex = 0,
                             std::int32_t vertexOffset = 0, std::uint32_t firstInstance = 0) = 0;
    // RHI-10 : multi-draw indirect. `drawCount` commandes consécutives, `stride` octets entre deux (0 : serrées).
    virtual void drawIndirect(BufferHandle args, std::uint64_t offset, std::uint32_t drawCount, std::uint32_t stride = 0) = 0;
    virtual void drawIndexedIndirect(BufferHandle args, std::uint64_t offset, std::uint32_t drawCount, std::uint32_t stride = 0) = 0;

    // RHI-09, RHI-17
    virtual void bindComputePipeline(PipelineHandle pipeline) = 0;
    virtual void dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z) = 0;
    virtual void dispatchIndirect(BufferHandle args, std::uint64_t offset) = 0;

    virtual void copyBuffer(BufferHandle src, BufferHandle dst, const BufferCopy &region) = 0;
    virtual void copyBufferToTexture(BufferHandle src, TextureHandle dst, const TextureCopy &region) = 0;
    virtual void copyTextureToBuffer(TextureHandle src, BufferHandle dst, const TextureCopy &region) = 0;
    // RHI-05 : copie directe d'une région de texture dans une autre (ou dans un autre niveau ou d'autres couches de la même), hors
    // passe, sans dessin ni conversion. Source avec l'usage CopySrc, destination avec CopyDst ; formats compatibles
    // (`textureCopyCompatible`, sinon kInvalidArgument) ; région dans les deux niveaux (sinon kOutOfRange). Refusés (kUnsupported) :
    // formats compressés, même niveau et couches communes d'une même texture, backbuffer de fenêtre OpenGL. Le RHI pose les
    // barrières et les changements de disposition.
    virtual void copyTexture(TextureHandle src, TextureHandle dst, const TextureToTextureCopy &region) = 0;
    virtual void generateMips(TextureHandle texture) = 0;

    // EXT-03 : construit (kBuild) ou met à jour en place (kUpdate) une structure d'accélération, hors passe. Une BLAS lit ses
    // tampons de géométrie ; une TLAS lit les instances posées par `Device::setTopLevelInstances` (chacune vers une BLAS vivante
    // et déjà construite dans un encodeur enregistré avant). Le RHI pose les barrières : construction -> lecture par un shader,
    // construction d'une BLAS -> construction d'une TLAS. Le backend gère le scratch buffer. Sans `Capabilities::
    // accelerationStructure` : erreur kUnsupported (rendue par `Device::submit`).
    virtual void buildAccelerationStructure(AccelerationStructureHandle handle,
                                            AccelerationStructureBuildMode mode = AccelerationStructureBuildMode::kBuild) = 0;

    // RHI-11
    virtual void beginDebugGroup(const char *name) = 0;
    virtual void endDebugGroup() = 0;
    virtual void writeTimestamp(QueryPoolHandle pool, std::uint32_t index) = 0;

    // Première erreur d'usage rencontrée pendant l'enregistrement (handle périmé, pipeline absent, hors passe...).
    // Vide si tout va bien. Les commandes invalides sont ignorées et journalisées ; `Device::submit` renvoie cette erreur.
    virtual const std::optional<Error> &error() const noexcept = 0;

    // M10 bis L15 : commandes enregistrées dans cet encodeur (règles de `DeviceStats::drawCalls`), ajoutées aux totaux du
    // périphérique par `submit`.
    struct Counters
    {
        std::uint64_t drawCalls = 0;
        std::uint64_t dispatches = 0;
    };
    const Counters &counters() const noexcept { return counters_; }

  protected:
    // Appelés par le backend pour une commande acceptée.
    void countDraws(std::uint64_t count) noexcept { counters_.drawCalls += count; }
    void countDispatch() noexcept { ++counters_.dispatches; }

  private:
    std::uint64_t id_;
    Counters counters_{};
};

struct SurfaceDesc
{
    // Descripteur opaque fourni par `platform` : la fenêtre (OpenGL : le GLFWwindow*), créée APRÈS `prepareWindowHints`. Le RHI
    // l'adopte sans en devenir propriétaire (il ne la détruit pas). Nul : périphérique hors écran (tests, PLAT-04).
    void *nativeWindow = nullptr;
    Extent2D size{1, 1}; // taille du backbuffer hors écran ; ignorée pour une fenêtre (taille du framebuffer de la fenêtre)
};

// A61 G : images que le processeur peut préparer d'avance sur le GPU (docs/03 §3). Quand `beginFrame` de l'image k rend la
// main, l'image k - framesInFlight est terminée par le GPU ; une ressource détruite pendant l'image k est libérée après
// framesInFlight présentations (`present`). Plus d'images : moins d'attente du processeur, une image de latence en plus.
inline constexpr std::uint32_t kDefaultFramesInFlight = 2;
inline constexpr std::uint32_t kMaxFramesInFlight = 3;

struct DeviceDesc
{
    Backend backend = Backend::kOpenGL;
    SurfaceDesc surface{};
    bool validation = true; // GL_KHR_debug / couches de validation Vulkan ; les messages d'erreur sont comptés
    // Avec `validation`, sous Vulkan : validation de synchronisation en plus (barrières, accès concurrents). Chère : de 15 à 20 ms
    // par image pour quelques centaines de dessins (G1307). La variable ENGINE_VULKAN_SYNC_VALIDATION, si elle est posée, l'emporte.
    bool syncValidation = true;
    bool vsync = false;
    // Dessin direct dans l'image présentée (Vulkan, G185) au lieu d'une image hors écran copiée à la présentation : une copie
    // en moins par image. Peut faire scintiller l'image (interface absente, zones noires) à très haute cadence sans vsync sur
    // certains compositeurs (constaté : COSMIC + Mesa ANV à ~1000 FPS, docs/GAPS.md). Sans effet sur OpenGL et hors écran.
    bool directPresentation = true;
    // A61 G : de 1 à kMaxFramesInFlight ; une autre valeur est refusée par `createDevice` (kInvalidArgument).
    std::uint32_t framesInFlight = kDefaultFramesInFlight;
    std::string appName = "engine";
    // EXT-03 (M10 bis L1) : demande les ray queries matérielles. Vulkan active alors VK_KHR_acceleration_structure,
    // VK_KHR_ray_query, VK_KHR_deferred_host_operations et bufferDeviceAddress s'ils sont TOUS présents (sinon les capacités
    // restent fausses, sans erreur). Faux (défaut) : mêmes extensions et même allocateur qu'avant, `Capabilities::rayQuery` faux.
    // Sans effet sur OpenGL (jamais de ray queries).
    bool enableRayQuery = false;
    // Avec `validation`, sous Vulkan : contrôle des objets utilisés par deux fils à la fois (« thread safety »). Environ 18 % du travail du
    // processeur d'une image en debug (G1374). La variable ENGINE_VULKAN_THREAD_VALIDATION, si elle est posée, l'emporte.
    bool threadValidation = true;
};

// Compteurs de ressources vivantes (diagnostic et tests de fuite). `pendingDestruction` : détruites mais pas encore libérées.
struct DeviceStats
{
    std::uint32_t buffers = 0;
    std::uint32_t textures = 0;
    std::uint32_t samplers = 0;
    std::uint32_t shaders = 0;
    std::uint32_t pipelines = 0;
    std::uint32_t bindGroups = 0;
    std::uint32_t queryPools = 0;
    std::uint32_t accelerationStructures = 0; // EXT-03
    std::uint32_t pendingDestruction = 0;
    // M10 bis L15 : commandes soumises depuis la création (`Device::submit`, même refusé : OpenGL a déjà exécuté), pour un nombre de
    // dessins par image (différence de deux relevés). `drawCalls` : draw et drawIndexed comptent 1, drawIndirect et drawIndexedIndirect
    // comptent `drawCount` (les commandes lues dans le tampon, même celles que le GPU écarte avec un nombre d'instances nul). `dispatches`
    // : dispatch et dispatchIndirect. Une commande refusée à l'enregistrement (erreur d'usage) ne compte pas.
    std::uint64_t drawCalls = 0;
    std::uint64_t dispatches = 0;
};

// M10 bis L15 : mémoire comptée par le RHI (memory accounting), par catégorie. Chaque backend ajoute les octets d'une ressource à sa
// création et les retire quand il la libère vraiment (après la destruction différée : une ressource détruite reste comptée tant
// qu'elle attend sa libération). Vulkan compte la taille des allocations (VMA, alignement compris) ; OpenGL compte la taille des
// données (`BufferDesc::size`, `textureBytes`), le pilote pouvant réserver plus.
enum class MemoryCategory : std::uint8_t
{
    kBuffer,                // tampons de `createBuffer` (toutes les `MemoryKind`)
    kTexture,               // textures sans `TextureUsage::kRenderTarget`
    kRenderTarget,          // textures avec `kRenderTarget`, et l'image de fond hors écran du périphérique (pas la chaîne d'échange)
    kStaging,               // tampons de transfert internes du backend (Vulkan : anneau d'envoi, tampons dédiés, relectures) ; OpenGL : 0
    kAccelerationStructure, // EXT-03 (Vulkan) : mémoire de la structure, scratch buffer, instances d'une TLAS
};
inline constexpr std::size_t kMemoryCategoryCount = 5;
const char *toString(MemoryCategory category) noexcept; // "buffer", "texture", "renderTarget", "staging", "accelerationStructure"

struct MemoryCategoryStats
{
    std::uint64_t bytes = 0; // octets vivants
    std::uint32_t allocations = 0;
    std::uint64_t peakBytes = 0; // plus haut niveau de `bytes` depuis la création du périphérique
};

// Budget d'un tas de mémoire du GPU (heap), donné par le pilote : Vulkan `VK_EXT_memory_budget`. Taille du tas, part que le
// processus peut utiliser sans dégrader le système (budget), part qu'il utilise (usage, toutes allocations du processus).
struct MemoryHeapBudget
{
    std::uint64_t size = 0;
    std::uint64_t budget = 0;
    std::uint64_t usage = 0;
    bool deviceLocal = false;
};

struct MemoryStats
{
    std::array<MemoryCategoryStats, kMemoryCategoryCount> categories{};
    // Vide sans `Capabilities::memoryBudget` (jamais supposé : OpenGL, Vulkan sans l'extension).
    std::vector<MemoryHeapBudget> heaps;
    // M10 bis L20 (A157 point 1) : pic du total (peak total), le plus haut niveau de `totalBytes()` atteint depuis la création du
    // périphérique, suivi à chaque création par le backend (Vulkan, OpenGL). Ce n'est pas la somme des `peakBytes` des catégories
    // (leurs pics ne tombent pas au même moment) : sum(peakBytes) >= peakTotalBytes >= totalBytes().
    std::uint64_t peakTotalBytes = 0;

    const MemoryCategoryStats &operator[](MemoryCategory category) const noexcept { return categories[static_cast<std::size_t>(category)]; }
    std::uint64_t totalBytes() const noexcept;
    std::uint32_t totalAllocations() const noexcept;
};

class Device
{
  public:
    virtual ~Device() = default;

    virtual const Capabilities &capabilities() const noexcept = 0;
    // A61 G : images en vol de ce périphérique (DeviceDesc::framesInFlight). Les anneaux par image du renderer en ont au moins
    // autant de zones.
    virtual std::uint32_t framesInFlight() const noexcept = 0;

    virtual Result<BufferHandle> createBuffer(const BufferDesc &desc, std::span<const std::byte> initial = {}) = 0;
    virtual Result<TextureHandle> createTexture(const TextureDesc &desc) = 0;
    virtual Result<SamplerHandle> createSampler(const SamplerDesc &desc) = 0;
    virtual Result<ShaderHandle> createShader(const ShaderDesc &desc) = 0;
    virtual Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc &desc) = 0;
    virtual Result<PipelineHandle> createComputePipeline(const ComputePipelineDesc &desc) = 0;
    virtual Result<BindGroupHandle> createBindGroup(const BindGroupDesc &desc) = 0;
    virtual Result<QueryPoolHandle> createQueryPool(std::uint32_t count, const char *debugName = "") = 0;

    // Destruction différée (docs/03 §3 règle 2) : le handle devient périmé tout de suite, la ressource GPU est libérée
    // une fois les images en vol terminées. Détruire un handle nul ou déjà périmé est sans effet.
    virtual void destroy(BufferHandle handle) = 0;
    virtual void destroy(TextureHandle handle) = 0;
    virtual void destroy(SamplerHandle handle) = 0;
    virtual void destroy(ShaderHandle handle) = 0;
    virtual void destroy(PipelineHandle handle) = 0;
    virtual void destroy(BindGroupHandle handle) = 0;
    virtual void destroy(QueryPoolHandle handle) = 0;

    // EXT-03 (M10 bis L1) : structures d'accélération de rayons (types.hpp). Un backend sans ray tracing n'a rien à écrire : ces
    // fonctions refusent par défaut avec kUnsupported (OpenGL, Metal, Vulkan sans `Capabilities::accelerationStructure`).
    // La création réserve la mémoire (structure, scratch buffer, tampon d'instances d'une TLAS) ; rien n'est construit avant
    // `CommandEncoder::buildAccelerationStructure`. Destruction différée comme les autres ressources.
    virtual Result<AccelerationStructureHandle> createAccelerationStructure(const AccelerationStructureDesc &desc);
    virtual void destroy(AccelerationStructureHandle handle);
    // Instances d'une TLAS (au plus `maxInstances`), lues par sa prochaine construction. Appliqué comme `updateBuffer` : avant la
    // prochaine soumission, dans l'ordre. Chaque instance désigne une BLAS vivante (kNotFound sinon).
    virtual Result<> setTopLevelInstances(AccelerationStructureHandle tlas, std::span<const AccelerationStructureInstance> instances);

    // Description réelle d'une texture vivante (niveaux de mips résolus, couches, taille courante du backbuffer).
    virtual Result<TextureDesc> textureDesc(TextureHandle texture) const = 0;

    // Mises à jour et lectures synchrones (chemin lent : chargement, captures, tests). Les copies asynchrones passent par
    // CommandEncoder::copy*.
    // updateBuffer : appliqué avant la prochaine soumission (ordonné comme glBufferSubData) ; sur un tampon kUpload que le GPU
    // n'utilise plus, écriture directe, sans copie (voir MemoryKind, types.hpp).
    virtual Result<> updateBuffer(BufferHandle buffer, std::uint64_t offset, std::span<const std::byte> data) = 0;
    virtual Result<> updateTexture(TextureHandle texture, const TextureCopy &region, std::span<const std::byte> data) = 0;
    virtual Result<std::vector<std::byte>> readBuffer(BufferHandle buffer, std::uint64_t offset, std::uint64_t size) = 0;
    // Texels de la région, lignes serrées, sans remplissage. Repère : première ligne = bas de l'image (OpenGL).
    virtual Result<std::vector<std::byte>> readTexture(TextureHandle texture, const TextureCopy &region = {}) = 0;
    // Horodatages en nanosecondes (valeurs absolues du compteur GPU ; la différence de deux valeurs est une durée).
    // Vrai quand les `count` horodatages sont disponibles sans attente (readTimestamps ne bloquera pas). Faux tant qu'un n'a pas
    // été écrit puis terminé par le GPU.
    virtual Result<bool> timestampsReady(QueryPoolHandle pool, std::uint32_t first, std::uint32_t count) = 0;
    virtual Result<std::vector<std::uint64_t>> readTimestamps(QueryPoolHandle pool, std::uint32_t first, std::uint32_t count) = 0;

    virtual std::unique_ptr<CommandEncoder> createCommandEncoder() = 0;
    virtual Result<> submit(std::unique_ptr<CommandEncoder> encoder) = 0;

    // Image courante. Hors écran : une texture de la taille de `SurfaceDesc::size`, format RGBA8.
    // Fenêtre : le backbuffer prend la taille courante du framebuffer de la fenêtre (HiDPI compris) ; une fenêtre réduite
    // (framebuffer de taille nulle) renvoie kBusy : l'appelant saute l'image.
    virtual Result<TextureHandle> beginFrame() = 0;
    // Termine l'image : présentation (fenêtre) et libération des ressources détruites. Hors écran : seulement la libération.
    virtual Result<> present() = 0;
    // Hors écran : réalloue le backbuffer à `size`. Fenêtre : relit la taille du framebuffer de la fenêtre (`size` est ignoré :
    // c'est la couche fenêtre qui redimensionne).
    virtual Result<> resize(Extent2D size) = 0;
    // Synchronisation verticale (RHI-08) ; sans effet hors écran.
    virtual void setVSync(bool enabled) = 0;
    // Dessin direct dans l'image présentée (voir DeviceDesc::directPresentation) ; appliqué à l'image suivante.
    virtual void setDirectPresentation(bool enabled) = 0;
    virtual void waitIdle() = 0;

    // Nombre de messages d'erreur ou d'avertissement reçus de la couche de validation depuis la création (GL_KHR_debug,
    // couches Vulkan). Les tests exigent 0 (définition de « terminé », CLAUDE.md).
    virtual std::uint64_t validationErrorCount() const noexcept = 0;
    virtual DeviceStats stats() const noexcept = 0;
    // M10 bis L15 : octets alloués par catégorie (MemoryStats) et budgets du pilote si `Capabilities::memoryBudget`. Lecture sans
    // appel bloquant ; compteurs tenus à chaque création et libération (sans coût mesurable).
    virtual MemoryStats memoryStats() const = 0;
};

// EXT-03 : validation sans périphérique (formes, tailles, champs refusés) d'une description de structure d'accélération et d'une
// instance de TLAS ; le backend vérifie en plus les tampons (vivants, usage, plages) et les limites de `Capabilities`.
// kInvalidArgument, ou kOutOfRange pour une taille hors limite, avec la raison.
Result<> validateAccelerationStructureDesc(const AccelerationStructureDesc &desc);
Result<> validateAccelerationStructureInstance(const AccelerationStructureInstance &instance);
// Triangles d'une géométrie (indexCount / 3, ou vertexCount / 3 sans indices).
std::uint32_t triangleCount(const AccelerationStructureGeometry &geometry) noexcept;

// Crée le périphérique du backend demandé. Un backend non compilé ou indisponible sur la machine renvoie kUnsupported
// avec la raison (RHI-04).
Result<std::unique_ptr<Device>> createDevice(const DeviceDesc &desc);

// À appeler par la couche fenêtre AVANT de créer la fenêtre que `SurfaceDesc::nativeWindow` recevra : pose les attributs de
// contexte que le backend exige (OpenGL : 4.3 core, contexte de debug si `desc.validation`, backbuffer RGBA8 linéaire (préférence ; le
// backend coupe la conversion sRGB à l'écriture dans la fenêtre), double tampon). N'efface pas les attributs déjà posés (taille, bordure,
// visibilité restent ceux de l'appelant).
Result<> prepareWindowHints(const DeviceDesc &desc);

// Backends compilés dans cette bibliothèque.
bool isBackendCompiled(Backend backend) noexcept;

} // namespace orosmo::rhi
