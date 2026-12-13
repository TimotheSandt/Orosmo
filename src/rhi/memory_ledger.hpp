// M10 bis L15 : compte de la mémoire par catégorie (memory accounting), commun aux backends. Aucun appel d'API graphique : le
// backend donne les octets de chaque ressource à sa création (`add`) et à sa libération réelle (`remove`).
#pragma once

#include "orosmo/rhi/device.hpp"

#include <array>
#include <atomic>
#include <cstdint>

namespace orosmo::rhi::detail
{

// Compteurs atomiques (ordre relâché) : une création sur un autre fil ne fausse pas le compte ; deux additions par ressource, rien
// par image.
class MemoryLedger
{
  public:
    void add(MemoryCategory category, std::uint64_t bytes) noexcept
    {
        Slot &slot = slots_[static_cast<std::size_t>(category)];
        const std::uint64_t now = slot.bytes.fetch_add(bytes, std::memory_order_relaxed) + bytes;
        slot.allocations.fetch_add(1, std::memory_order_relaxed);
        raise(slot.peak, now);
        // M10 bis L20 : total de toutes les catégories et son pic (`MemoryStats::peakTotalBytes`), au même endroit que les pics des
        // catégories. Deux créations simultanées sur deux fils voient chacune le total après leur ajout : le pic est le plus haut
        // total réellement atteint.
        raise(totalPeak_, total_.fetch_add(bytes, std::memory_order_relaxed) + bytes);
    }

    void remove(MemoryCategory category, std::uint64_t bytes) noexcept
    {
        Slot &slot = slots_[static_cast<std::size_t>(category)];
        slot.bytes.fetch_sub(bytes, std::memory_order_relaxed);
        slot.allocations.fetch_sub(1, std::memory_order_relaxed);
        total_.fetch_sub(bytes, std::memory_order_relaxed);
    }

    void fill(MemoryStats &stats) const noexcept
    {
        for (std::size_t i = 0; i < kMemoryCategoryCount; ++i)
        {
            stats.categories[i].bytes = slots_[i].bytes.load(std::memory_order_relaxed);
            stats.categories[i].allocations = slots_[i].allocations.load(std::memory_order_relaxed);
            stats.categories[i].peakBytes = slots_[i].peak.load(std::memory_order_relaxed);
        }
        stats.peakTotalBytes = totalPeak_.load(std::memory_order_relaxed);
    }

  private:
    static void raise(std::atomic<std::uint64_t> &peak, std::uint64_t now) noexcept
    {
        std::uint64_t seen = peak.load(std::memory_order_relaxed);
        while (now > seen && !peak.compare_exchange_weak(seen, now, std::memory_order_relaxed))
        {
        }
    }

    struct Slot
    {
        std::atomic<std::uint64_t> bytes{0};
        std::atomic<std::uint32_t> allocations{0};
        std::atomic<std::uint64_t> peak{0};
    };
    std::array<Slot, kMemoryCategoryCount> slots_{};
    std::atomic<std::uint64_t> total_{0};
    std::atomic<std::uint64_t> totalPeak_{0};
};

// Catégorie d'une texture selon son usage.
inline MemoryCategory textureCategory(TextureUsage usage) noexcept
{
    return hasFlag(usage, TextureUsage::kRenderTarget) ? MemoryCategory::kRenderTarget : MemoryCategory::kTexture;
}

} // namespace orosmo::rhi::detail
