// Barrières (privé au backend Vulkan). Stratégie du backend (README.md) : une barrière APRÈS chaque commande, selon ce qu'elle a pu
// écrire (G1342). Des images seules (passe de rendu, copie vers une texture, mips, dispatch sans tampon inscriptible) :
// `imageBarrier`, qui ne rend les écritures visibles qu'aux accès possibles à une image. Un tampon : `memoryBarrierAll` (tout contre
// tout). Les deux attendent TOUTES les commandes d'avant : aucune barrière n'est donc nécessaire avant une commande, même quand elle
// écrit ce que la précédente lisait. Transitions de disposition précises (disposition de repos <-> disposition de la commande).
//
// Pourquoi deux barrières : rendre une écriture visible aussi aux lectures de sommets, d'indices, de commandes indirectes ou du
// processeur, ce qu'une image ne connaît jamais, après chaque passe, coûtait environ 2 % de l'image sur un GPU Intel intégré (cause
// probable : le cache de niveau 3 vidé vers la mémoire).
#pragma once

#include "vk_util.hpp"

namespace orosmo::rhi::vk
{

// Dépendance mémoire complète : tout ce qui a été enregistré avant est fini et visible avant tout ce qui suit.
inline void memoryBarrierAll(VkCommandBuffer commandBuffer)
{
    auto barrier = makeStruct<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    auto dependency = makeStruct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

inline constexpr VkAccessFlags2 kImageWrites = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                               VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
inline constexpr VkAccessFlags2 kImageReads = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                              VK_ACCESS_2_TRANSFER_READ_BIT;

// Même attente (tout ce qui a été enregistré avant est fini avant tout ce qui suit), mais seules les écritures dans des images sont
// rendues visibles, aux seuls accès possibles à une image.
inline void imageBarrier(VkCommandBuffer commandBuffer)
{
    auto barrier = makeStruct<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = kImageWrites;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = kImageReads | kImageWrites;
    auto dependency = makeStruct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

// Accès possibles à une image dans une disposition. GENERAL (images de stockage) et toute autre : tous.
inline constexpr VkAccessFlags2 accessesOf(VkImageLayout layout) noexcept
{
    switch (layout)
    {
        case VK_IMAGE_LAYOUT_UNDEFINED:       // contenu perdu : rien à attendre
        case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR: // la présentation est ordonnée par son sémaphore
            return VK_ACCESS_2_NONE;
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
            return VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
            return VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            return VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            return VK_ACCESS_2_TRANSFER_READ_BIT;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            return VK_ACCESS_2_TRANSFER_WRITE_BIT;
        default:
            return kImageReads | kImageWrites;
    }
}

// Transition de disposition d'une image (toute ou une plage), avec la même attente ; mémoire : les accès possibles dans chaque
// disposition. `from` UNDEFINED : contenu perdu.
inline void transitionImage(VkCommandBuffer commandBuffer, VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
                            std::uint32_t baseMip = 0, std::uint32_t mipCount = VK_REMAINING_MIP_LEVELS, std::uint32_t baseLayer = 0,
                            std::uint32_t layerCount = VK_REMAINING_ARRAY_LAYERS)
{
    auto barrier = makeStruct<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = accessesOf(from) & kImageWrites;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = accessesOf(to);
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, baseMip, mipCount, baseLayer, layerCount};
    auto dependency = makeStruct<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

} // namespace orosmo::rhi::vk
