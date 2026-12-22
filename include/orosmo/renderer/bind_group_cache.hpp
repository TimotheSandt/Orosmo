// Groupes de liaison d'une passe gardés d'une image à l'autre. Une passe décrit son groupe à chaque image ; tant que ses entrées sont
// les mêmes, elle reçoit le même groupe : ni création, ni descripteurs, ni destruction. Une ressource recréée a une autre poignée :
// l'ancien groupe ne sert plus et il est libéré (destruction différée par le RHI) après `kKeepFrames` images.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/rhi/device.hpp"

#include <cstdint>
#include <vector>

namespace orosmo::renderer
{

class BindGroupCache
{
  public:
    static constexpr std::uint64_t kKeepFrames = 4;

    BindGroupCache() = default;
    ~BindGroupCache();
    BindGroupCache(const BindGroupCache &) = delete;
    BindGroupCache &operator=(const BindGroupCache &) = delete;

    // Groupe qui a exactement ces entrées, dans cet ordre, créé au besoin. Valable jusqu'à la fin de l'image (`frameEnded`). `device`
    // est toujours le même, et vit plus longtemps que ce cache.
    core::Result<rhi::BindGroupHandle> get(rhi::Device &device, const rhi::BindGroupDesc &desc);
    // Fin d'une image : libère les groupes qui n'ont pas servi depuis `kKeepFrames` images.
    void frameEnded() noexcept;
    void clear() noexcept;

    std::size_t size() const noexcept { return groups_.size(); }

  private:
    struct Kept
    {
        std::vector<rhi::BindGroupEntry> entries;
        rhi::BindGroupHandle group;
        std::uint64_t lastFrame = 0;
    };
    rhi::Device *device_ = nullptr;
    std::vector<Kept> groups_; // quelques-uns par plugin : recherche linéaire
    std::uint64_t frame_ = 0;
};

} // namespace orosmo::renderer
