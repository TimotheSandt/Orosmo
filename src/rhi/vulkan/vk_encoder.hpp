// Encodeur de commandes du backend Vulkan (privé). Enregistre DIRECTEMENT dans un `VkCommandBuffer` ; voir README.md :
// dispositions « de repos », barrières déduites, rendu dynamique, descripteurs liés au dessin.
#pragma once

#include "vk_device.hpp"
#include "../lazy_message.hpp"

#include <string>

namespace orosmo::rhi::vk
{

class VkEncoder final : public CommandEncoder
{
  public:
    explicit VkEncoder(VulkanDevice &device);
    ~VkEncoder() override;

    const VulkanDevice &device() const noexcept { return device_; }

    VkEncoder(const VkEncoder &) = delete;
    VkEncoder &operator=(const VkEncoder &) = delete;

    void beginRenderPass(const RenderPassDesc &desc) override;
    void endRenderPass() override;
    void setPipeline(PipelineHandle pipeline) override;
    void setBindGroup(std::uint32_t slot, BindGroupHandle group, std::span<const std::uint32_t> dynamicOffsets = {}) override;
    void setVertexBuffer(std::uint32_t slot, BufferHandle buffer, std::uint64_t offset = 0) override;
    void setIndexBuffer(BufferHandle buffer, IndexType type, std::uint64_t offset = 0) override;
    void setPushConstants(std::span<const std::byte> data) override;
    void setViewport(const Viewport &viewport) override;
    void setScissor(const Rect &rect) override;
    void draw(std::uint32_t vertexCount, std::uint32_t instanceCount = 1, std::uint32_t firstVertex = 0,
              std::uint32_t firstInstance = 0) override;
    void drawIndexed(std::uint32_t indexCount, std::uint32_t instanceCount = 1, std::uint32_t firstIndex = 0, std::int32_t vertexOffset = 0,
                     std::uint32_t firstInstance = 0) override;
    void drawIndirect(BufferHandle args, std::uint64_t offset, std::uint32_t drawCount, std::uint32_t stride = 0) override;
    void drawIndexedIndirect(BufferHandle args, std::uint64_t offset, std::uint32_t drawCount, std::uint32_t stride = 0) override;
    void bindComputePipeline(PipelineHandle pipeline) override;
    void dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z) override;
    void dispatchIndirect(BufferHandle args, std::uint64_t offset) override;
    void copyBuffer(BufferHandle src, BufferHandle dst, const BufferCopy &region) override;
    void copyBufferToTexture(BufferHandle src, TextureHandle dst, const TextureCopy &region) override;
    void copyTextureToBuffer(TextureHandle src, BufferHandle dst, const TextureCopy &region) override;
    void copyTexture(TextureHandle src, TextureHandle dst, const TextureToTextureCopy &region) override;
    void generateMips(TextureHandle texture) override;
    // EXT-03 (vk_acceleration.cpp)
    void buildAccelerationStructure(AccelerationStructureHandle handle, AccelerationStructureBuildMode mode) override;
    void beginDebugGroup(const char *name) override;
    void endDebugGroup() override;
    void writeTimestamp(QueryPoolHandle pool, std::uint32_t index) override;
    const std::optional<Error> &error() const noexcept override { return error_; }

    // Termine l'enregistrement. Une erreur d'usage déjà notée (error()), une passe ou un groupe de debug resté ouvert : l'erreur
    // est renvoyée, le tampon de commandes rendu au périphérique et rien n'est soumis. Sinon renvoie les tampons prêts à soumettre,
    // dans l'ordre : le prologue (remises à zéro de requêtes écrites dans une passe) s'il existe, puis les commandes.
    Result<std::vector<VkCommandBuffer>> finish();
    // Tampons kUpload utilisés par l'encodeur (VulkanDevice::submit leur donne la série de la soumission).
    const std::vector<BufferHandle> &uploadBuffers() const noexcept { return uploadBuffers_; }
    // Pools de requêtes écrits par cet encodeur (VulkanDevice::submit y note la série de la soumission).
    const std::vector<QueryPoolHandle> &queryPools() const noexcept { return queryPools_; }

  private:
    // Relève l'erreur d'usage si `condition` est fausse. Message : texte, ou fonction appelée seulement en cas d'échec
    // (lazy_message.hpp) : une commande correcte ne fabrique aucune chaîne.
    template <typename Message> bool check(bool condition, core::ErrorCode code, Message &&message)
    {
        if (!condition)
            fail(code, detail::makeMessage(std::forward<Message>(message)));
        return condition;
    }
    void fail(core::ErrorCode code, const std::string &message);
    void noteBuffer(BufferHandle handle, const BufferRes *buffer);
    bool recording() const noexcept { return commandBuffer_ != VK_NULL_HANDLE; }
    // Liaisons au moment du dessin ou du dispatch : jeux de descripteurs (décalages dynamiques), push constants.
    bool bindResources(const PipelineRes &pipeline, VkPipelineBindPoint bindPoint, const char *what);
    bool beforeDraw(bool indexed, const char *what);
    void applyViewportAndScissor();
    void releaseCommandBuffers() noexcept;
    // Transition d'une sous-ressource (niveau, couche ou tranche) d'une texture vivante.
    void transition(const TextureRes &texture, VkImageLayout from, VkImageLayout to, std::uint32_t mip, std::uint32_t mipCount,
                    std::uint32_t layer, std::uint32_t layerCount);

    VulkanDevice &device_;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkCommandBuffer prologue_ = VK_NULL_HANDLE; // remises à zéro de requêtes demandées dans une passe
    std::optional<Error> error_;
    std::vector<BufferHandle> uploadBuffers_;
    std::vector<QueryPoolHandle> queryPools_;

    // Passe
    struct PassAttachment
    {
        TextureHandle texture;
        std::uint32_t mip = 0;
        std::uint32_t layer = 0;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    };
    bool inPass_ = false;
    bool passWritesBuffers_ = false; // un pipeline de la passe ouverte peut écrire un tampon (G1342)
    std::vector<PassAttachment> passAttachments_;
    std::vector<Format> passColorFormats_;
    Format passDepthFormat_ = Format::kUndefined;
    Extent2D passExtent_{};
    bool passLabel_ = false;
    std::uint32_t debugDepth_ = 0;
    Viewport viewport_{};
    VkRect2D scissor_{};

    // État courant
    PipelineHandle pipeline_;
    PipelineHandle computePipeline_;
    struct BoundGroup
    {
        BindGroupHandle group;
        std::array<std::uint32_t, kBindingsPerGroup> dynamicOffset{}; // par liaison (0 : entrée non dynamique)
        // Décalages reçus, dans l'ordre : le même groupe lié de nouveau avec les mêmes décalages n'est pas vérifié deux fois tant
        // qu'aucune ressource n'a été détruite (VulkanDevice::resourceEpoch).
        std::array<std::uint32_t, kBindingsPerGroup> given{};
        std::uint32_t givenCount = 0;
        std::uint64_t epoch = 0;
        // Jeu de descripteurs trouvé pour la disposition `layoutId` (0 : aucun), à la même révision.
        std::uint64_t layoutId = 0;
        VkDescriptorSet set = VK_NULL_HANDLE;
        std::uint64_t stamp = 0; // numéro du `setBindGroup` qui a rempli cette place
    };
    std::array<BoundGroup, kGroupCount> groups_{};
    std::uint64_t groupStamp_ = 0;
    struct VertexSlot
    {
        BufferHandle buffer;
        std::uint64_t offset = 0;
    };
    std::array<VertexSlot, kMaxVertexBindings> vertexBuffers_{};
    BufferHandle indexBuffer_;
    IndexType indexType_ = IndexType::kUint32;
    std::uint64_t indexOffset_ = 0;
    std::vector<std::byte> pushConstants_;

    // Ce que le tampon de commandes a déjà reçu : une liaison identique n'est pas enregistrée de nouveau (README.md, « Liaisons
    // déjà enregistrées »). L'état d'un VkCommandBuffer dure d'une passe à l'autre.
    struct RecordedSet
    {
        VkDescriptorSet set = VK_NULL_HANDLE; // nul : rien, ou dérangé par une disposition incompatible
        std::uint64_t stamp = 0;              // `BoundGroup::stamp` enregistré
        std::uint32_t offsetCount = 0;
        std::array<std::uint32_t, kBindingsPerGroup> offsets{};
    };
    struct RecordedBindings
    {
        VkPipelineLayout layout = VK_NULL_HANDLE; // disposition des derniers jeux liés, et ce qui décide de la compatibilité
        std::array<const SetLayout *, kGroupCount> layouts{};
        std::uint32_t pushSize = 0;
        VkShaderStageFlags pushStages = 0;
        std::array<RecordedSet, kGroupCount> sets{};
    };
    std::array<RecordedBindings, 2> recordedBindings_{}; // graphique, calcul
    VkPipeline recordedPipeline_ = VK_NULL_HANDLE;       // graphique
    struct RecordedBuffer
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
        friend bool operator==(const RecordedBuffer &, const RecordedBuffer &) = default;
    };
    std::array<RecordedBuffer, kMaxVertexBindings> recordedVertex_{};
    RecordedBuffer recordedIndex_;
    IndexType recordedIndexType_ = IndexType::kUint32;
    std::vector<std::byte> recordedPush_; // valeurs poussées, complétées par des zéros jusqu'à la plage du pipeline
    VkShaderStageFlags recordedPushStages_ = 0;
    VkViewport recordedViewport_{}; // hauteur nulle : aucun
    VkRect2D recordedScissor_{};    // un ciseau vide est valable : `scissorRecorded_` dit s'il y en a un
    bool scissorRecorded_ = false;
    std::vector<std::byte> pushScratch_;
    // Requêtes écrites par cet encodeur (une requête ne peut être réécrite qu'après une remise à zéro).
    std::vector<std::pair<VkQueryPool, std::uint32_t>> writtenQueries_;
};

} // namespace orosmo::rhi::vk
