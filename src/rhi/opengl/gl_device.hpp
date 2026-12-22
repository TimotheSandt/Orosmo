// Backend OpenGL 4.3+ du RHI (privé : seul endroit avec glad/GLFW pour le rendu). Voir src/rhi/README.md.
#pragma once

#include "orosmo/rhi/device.hpp"
#include "../memory_ledger.hpp"

#include <glad/glad.h>

#include <array>
#include <bitset>
#include <string>
#include <string_view>
#include <cstdint>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

struct GLFWwindow;

namespace orosmo::rhi::gl
{

// Emplacement plat des liaisons : (groupe, binding) -> `rhi::flatBinding` (types.hpp, docs/03 §4, RHI-07) : groupe × 8 + binding
// pour les liaisons 0 à 7. Les shaders OpenGL écrits à la main utilisent ces numéros dans `layout(binding = N)` ; le pipeline de
// shaders convertit `set`/`binding` du GLSL 450 commun vers cet emplacement.
// Unité de texture réservée aux opérations du périphérique (création, envoi, mips) : juste après les emplacements du modèle
// de liaison, elle n'écrase jamais une texture liée par `setBindGroup` (unités 0 à kFlatBindingCount - 1).
inline constexpr GLuint kScratchTextureUnit = kFlatBindingCount;
inline constexpr std::uint32_t kMaxAttachments = 8;

struct BufferRes
{
    GLuint id = 0;
    BufferDesc desc;
    // kUpload avec GL_ARB_buffer_storage (cœur 4.4) : stockage immuable mappé en permanence (persistant + cohérent). Nul sinon.
    std::byte *mapped = nullptr;
    // Lot de soumission (GlDevice::useSerial_) qui a lié ce tampon (ou l'a réécrit par glBufferSubData) en dernier : tant que la
    // clôture de ce lot n'est pas franchie, le GPU peut encore le lire et `updateBuffer` ne l'écrit pas par le pointeur mappé.
    std::uint64_t lastUse = 0;
};

struct TextureRes
{
    GLuint id = 0;
    GLenum target = 0;
    TextureDesc desc;
    std::uint32_t levels = 1;
    std::uint32_t layers = 1;        // couches réelles (6 pour un cube)
    bool defaultFramebuffer = false; // backbuffer d'une fenêtre : framebuffer 0, non échantillonnable
};

struct SamplerRes
{
    GLuint id = 0;
};

struct ShaderRes
{
    GLuint id = 0;
    ShaderStage stage = ShaderStage::kVertex;
    bool mayWriteStorage = true; // M10 bis L15 : glslMayWriteStorage du source (vrai dans le doute)
};

// M10 bis L15 : vrai si le source GLSL peut écrire dans le stockage : un bloc `buffer` sans `readonly`, une image `uniform` sans
// `readonly`, ou un `atomic_uint`. Lecture du texte (commentaires retirés), sans préprocesseur : un qualificatif venu d'une macro
// ou un bloc écrit dans une branche `#if` inactive compte comme une écriture. Faux seulement quand chaque bloc de stockage et
// chaque image sont déclarés `readonly` en toutes lettres (le GLSL 430 de `translateToGlsl430` le fait).
bool glslMayWriteStorage(std::string_view source);

struct PipelineRes
{
    bool compute = false;
    bool usesStorage = false;  // le programme déclare un bloc de stockage ou une image (lu à l'édition de liens)
    bool writesStorage = true; // M10 bis L15 : un de ses shaders peut écrire dans le stockage (glslMayWriteStorage)
    GLuint program = 0;
    GLuint vao = 0;
    GLenum topology = GL_TRIANGLES;
    RasterState raster{};
    DepthState depth{};
    std::vector<ColorTargetState> colorTargets;
    Format depthFormat = Format::kUndefined;
    std::array<std::uint32_t, 16> strides{}; // par binding de sommets
    std::array<bool, 16> bindingUsed{};
    // G1296 : emplacements plats lus par le programme (réflexion à l'édition de liens), par espace de liaison d'OpenGL
    // (`BindingSpace`) ; l'encodeur refuse un dessin ou un calcul dont un emplacement n'est fourni par aucun groupe lié, comme
    // Vulkan (sans cela, OpenGL lit sans erreur ce qu'un groupe précédent y avait laissé). L'UBO des push constants n'y est pas.
    std::array<std::bitset<kFlatBindingCount>, 4> reads{};
};

// G1296 : espaces de liaison d'OpenGL (un même emplacement plat n'y désigne pas la même chose).
enum class BindingSpace : std::uint8_t
{
    kUniformBlock,
    kStorageBlock,
    kTexture,
    kImage,
};

struct BindGroupRes
{
    std::vector<BindGroupEntry> entries;
    std::string debugName; // G1296 : nommé dans le refus d'une liaison absente, comme sous Vulkan
};

struct QueryPoolRes
{
    std::vector<GLuint> ids;
    std::vector<bool> written;
    std::string debugName; // posé sur chaque requête à sa première écriture (l'objet GL n'existe qu'à ce moment)
};

struct FboKey
{
    std::array<GLuint, kMaxAttachments + 1> texture{}; // le dernier : profondeur
    std::array<std::uint32_t, kMaxAttachments + 1> mip{};
    std::array<std::uint32_t, kMaxAttachments + 1> layer{};
    friend bool operator==(const FboKey &, const FboKey &) = default;
};

// Région résolue d'une texture : `size.depth` = nombre de couches (tableau, cube) ou de tranches (3D).
struct SliceRegion
{
    std::uint32_t mip = 0;
    std::uint32_t layer = 0; // première couche (tableau, cube)
    Offset3D offset{};
    Extent3D size{};
};

Result<SliceRegion> resolveRegion(const TextureRes &texture, const TextureCopy &copy);

class GlEncoder;

class GlDevice final : public Device
{
  public:
    ~GlDevice() override;

    static Result<std::unique_ptr<GlDevice>> create(const DeviceDesc &desc);

    std::uint32_t framesInFlight() const noexcept override { return framesInFlight_; }
    const Capabilities &capabilities() const noexcept override { return caps_; }

    Result<BufferHandle> createBuffer(const BufferDesc &desc, std::span<const std::byte> initial) override;
    Result<TextureHandle> createTexture(const TextureDesc &desc) override;
    Result<SamplerHandle> createSampler(const SamplerDesc &desc) override;
    Result<ShaderHandle> createShader(const ShaderDesc &desc) override;
    Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc &desc) override;
    Result<PipelineHandle> createComputePipeline(const ComputePipelineDesc &desc) override;
    Result<BindGroupHandle> createBindGroup(const BindGroupDesc &desc) override;
    Result<QueryPoolHandle> createQueryPool(std::uint32_t count, const char *debugName) override;

    void destroy(BufferHandle handle) override;
    void destroy(TextureHandle handle) override;
    void destroy(SamplerHandle handle) override;
    void destroy(ShaderHandle handle) override;
    void destroy(PipelineHandle handle) override;
    void destroy(BindGroupHandle handle) override;
    void destroy(QueryPoolHandle handle) override;
    // EXT-03 : pas de structures d'accélération sur OpenGL : les fonctions de `Device` refusent (kUnsupported) ; destroy est sans effet.
    using Device::destroy;

    Result<TextureDesc> textureDesc(TextureHandle texture) const override;
    Result<> updateBuffer(BufferHandle buffer, std::uint64_t offset, std::span<const std::byte> data) override;
    Result<> updateTexture(TextureHandle texture, const TextureCopy &region, std::span<const std::byte> data) override;
    Result<std::vector<std::byte>> readBuffer(BufferHandle buffer, std::uint64_t offset, std::uint64_t size) override;
    Result<std::vector<std::byte>> readTexture(TextureHandle texture, const TextureCopy &region) override;
    Result<bool> timestampsReady(QueryPoolHandle pool, std::uint32_t first, std::uint32_t count) override;
    Result<std::vector<std::uint64_t>> readTimestamps(QueryPoolHandle pool, std::uint32_t first, std::uint32_t count) override;

    std::unique_ptr<CommandEncoder> createCommandEncoder() override;
    Result<> submit(std::unique_ptr<CommandEncoder> encoder) override;

    Result<TextureHandle> beginFrame() override;
    Result<> present() override;
    Result<> resize(Extent2D size) override;
    void setVSync(bool enabled) override;
    void setDirectPresentation(bool /*enabled*/) override {} // le framebuffer de la fenêtre est déjà l'image présentée
    void waitIdle() override;

    std::uint64_t validationErrorCount() const noexcept override { return validationErrors_.load(); }
    DeviceStats stats() const noexcept override;
    MemoryStats memoryStats() const override; // M10 bis L15

    // ── Usage interne (GlEncoder) ────────────────────────────────────────────────────────────────────────────────
    // Un tampon mappé obtenu ici par l'encodeur est « utilisé » par le lot en cours (voir BufferRes::lastUse) : marquage prudent,
    // toute lecture de l'encodeur passe par cette fonction.
    BufferRes *get(BufferHandle h)
    {
        BufferRes *b = buffers_.get(h);
        if (b != nullptr && b->mapped != nullptr)
        {
            b->lastUse = useSerial_;
            batchUsesMapped_ = true;
        }
        return b;
    }
    TextureRes *get(TextureHandle h) { return textures_.get(h); }
    SamplerRes *get(SamplerHandle h) { return samplers_.get(h); }
    PipelineRes *get(PipelineHandle h) { return pipelines_.get(h); }
    BindGroupRes *get(BindGroupHandle h) { return bindGroups_.get(h); }
    QueryPoolRes *get(QueryPoolHandle h) { return queryPools_.get(h); }

    // Transferts de texels. `source`/`destination` : adresse mémoire, ou décalage dans le tampon PIXEL_UNPACK/PACK lié.
    void uploadCompressedRegion(const TextureRes &texture, const SliceRegion &region, std::span<const std::byte> data);
    void uploadRegion(const TextureRes &texture, const SliceRegion &region, std::uint32_t rowLength, std::uintptr_t source);
    Result<> readRegion(const TextureRes &texture, const SliceRegion &region, std::uint32_t rowLength, std::uintptr_t destination);

    GLuint framebufferFor(const FboKey &key, std::uint32_t colorCount,
                          const std::array<const TextureRes *, kMaxAttachments + 1> &attachments);
    GLuint scratchFramebuffer() const noexcept { return scratchFbo_; }
    GLuint pushConstantBuffer() const noexcept { return pushBuffer_; }
    GLuint emptyVertexArray() const noexcept { return emptyVao_; }
    // Lie une texture sur l'unité réservée (kScratchTextureUnit) pour la créer, l'envoyer ou en générer les mips.
    static void bindScratchTexture(GLenum target, GLuint id);
    static void labelQuery(const QueryPoolRes &pool, std::uint32_t index);

    // Tests du backend : liaisons du VAO d'un pipeline (tampon de sommets 0, tampon d'indices), lues dans l'état GL.
    struct VertexArrayBindings
    {
        GLuint vertexBuffer0 = 0;
        GLuint indexBuffer = 0;
    };
    Result<VertexArrayBindings> inspectVertexArray(PipelineHandle pipeline);
    void onValidationMessage(bool isError) noexcept;
    // Vrai la première fois qu'un message de debug non bloquant (performance, portabilité...) d'identifiant `id` arrive : le pilote
    // le répète à chaque appel concerné, il n'est journalisé qu'une fois.
    bool firstInformationalMessage(GLuint id);

    // Tests du backend : chemin des écritures `updateBuffer` sur les tampons kUpload. `persistent` : stockage mappé disponible
    // (GL 4.4 ou GL_ARB_buffer_storage, et ENGINE_GL_BUFFER_STORAGE différent de 0). `mappedWrites` : copies directes par le
    // pointeur mappé ; `orderedWrites` : glBufferSubData (tampon non mappé, ou encore lu par un lot dont la clôture n'est pas
    // franchie).
    struct UploadStats
    {
        bool persistent = false;
        std::uint64_t mappedWrites = 0;
        std::uint64_t orderedWrites = 0;
    };
    UploadStats uploadStats() const noexcept { return {bufferStorage_, mappedWrites_, orderedWrites_}; }

  private:
    GlDevice() = default;

    Result<> init(const DeviceDesc &desc);
    void queueRelease(std::function<void()> release);
    void flushReleases(bool all);
    // Vrai si le GPU a fini le lot `serial` (clôtures interrogées sans attente). Le lot en cours (non soumis) n'est jamais fini.
    bool useCompleted(std::uint64_t serial);
    void pollUseFences();
    void eraseFramebuffersUsing(GLuint textureId);
    Result<TextureHandle> createTextureImpl(const TextureDesc &desc);
    void releaseTexture(const TextureRes &texture);

    Result<> refreshWindowBackbuffer();

    GLFWwindow *window_ = nullptr;
    bool ownsWindow_ = true; // false : fenêtre adoptée, détruite par son créateur
    bool windowed_ = false;
    bool glReady_ = false;
    bool debugCallbackInstalled_ = false;
    Capabilities caps_;
    Extent2D backbufferSize_{1, 1};
    TextureHandle backbuffer_;
    std::uint64_t frame_ = 0;
    std::uint32_t framesInFlight_ = kDefaultFramesInFlight; // A61 G : DeviceDesc::framesInFlight
    std::atomic<std::uint64_t> validationErrors_{0};
    std::mutex informationalMutex_;
    std::unordered_set<GLuint> informationalSeen_;

    HandlePool<BufferTag, BufferRes> buffers_;
    HandlePool<TextureTag, TextureRes> textures_;
    HandlePool<SamplerTag, SamplerRes> samplers_;
    HandlePool<ShaderTag, ShaderRes> shaders_;
    HandlePool<PipelineTag, PipelineRes> pipelines_;
    HandlePool<BindGroupTag, BindGroupRes> bindGroups_;
    HandlePool<QueryPoolTag, QueryPoolRes> queryPools_;

    struct Pending
    {
        std::uint64_t frame;
        std::function<void()> release;
    };
    std::vector<Pending> pending_;
    // Une clôture par image présentée : une ressource détruite pendant l'image N n'est libérée qu'une fois les
    // framesInFlight() images suivantes présentées ET la clôture de l'image N franchie par le GPU (docs/03 §3, règle 2).
    struct FrameFence
    {
        std::uint64_t frame;
        GLsync sync;
    };
    std::vector<FrameFence> fences_;
    // Lots de soumission (un par `submit`) pour les tampons kUpload mappés : une clôture par lot qui en a utilisé un.
    bool bufferStorage_ = false;
    std::uint64_t useSerial_ = 1;    // lot en cours d'enregistrement
    std::uint64_t completedUse_ = 0; // dernier lot dont la clôture est franchie
    bool batchUsesMapped_ = false;
    struct UseFence
    {
        std::uint64_t serial;
        GLsync sync;
    };
    std::deque<UseFence> useFences_;
    std::uint64_t mappedWrites_ = 0;
    std::uint64_t orderedWrites_ = 0;
    // M10 bis L15 : octets par catégorie (données des tampons et des textures ; le framebuffer d'une fenêtre ne compte pas) et
    // commandes soumises.
    detail::MemoryLedger memory_;
    std::uint64_t drawCalls_ = 0;
    std::uint64_t dispatches_ = 0;
    std::vector<std::pair<FboKey, GLuint>> framebuffers_;
    GLuint scratchFbo_ = 0;
    GLuint pushBuffer_ = 0;
    GLuint emptyVao_ = 0;
    GLint maxImageUnits_ = 0;

    friend class GlEncoder;
};

Result<std::unique_ptr<Device>> createGlDevice(const DeviceDesc &desc);
void applyWindowHints(const DeviceDesc &desc);

} // namespace orosmo::rhi::gl
