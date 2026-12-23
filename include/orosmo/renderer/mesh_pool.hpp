// Maillages de même topologie dans les mêmes tampons (G1464) : mille cubes de tailles et de couleurs différentes ont les mêmes index et
// le même nombre de sommets. Ils partagent un tampon d'index, et chacun a sa place dans un tampon de sommets commun
// (`Mesh::vertexOffset`) : le renderer les dessine alors à la suite sans rien relier (`SceneRenderer::setDrawMerging`) ; les ombres et les
// captures de sondes ne relient plus de tampons entre deux objets.
//
// Une famille (disposition, nombre de sommets, index) a des blocs dont la taille double (1, 1, 2, 4… places, au plus 4 Mio) : un
// maillage seul de son espèce prend la même mémoire qu'avec `Mesh::create`. Les maillages tiennent leur bloc : le dernier détruit le
// libère, la réserve peut disparaître avant eux.
//
// Un maillage dessiné se garde jusqu'à l'envoi de l'image (`Device::submit`, pas seulement `endFrame`) : détruit avant, sa place peut être
// reprise, et ses sommets réécrits, par un maillage créé entre les deux.
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/gpu_buffer.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/rhi/device.hpp"

#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

class MeshPool
{
  public:
    // Comme `Mesh::create` (mêmes erreurs). Un maillage à instances, à second flux d'UV2 ou écrit par un compute a ses propres tampons.
    core::Result<Mesh> create(rhi::Device &device, const MeshData &data);

  private:
    struct Block
    {
        std::shared_ptr<GpuBuffer> vertices;
        std::shared_ptr<GpuBuffer> indices;
        std::vector<bool> used;
        std::uint32_t free = 0;
    };
    struct Place
    {
        Place(std::shared_ptr<Block> held, std::uint32_t index) : block(std::move(held)), slot(index) {}
        ~Place()
        {
            block->used[slot] = false;
            ++block->free;
        }
        Place(const Place &) = delete;
        Place &operator=(const Place &) = delete;
        std::shared_ptr<Block> block;
        std::uint32_t slot;
    };
    struct Family
    {
        const rhi::Device *device = nullptr;   // les tampons sont à un seul périphérique
        std::vector<std::uint32_t> attributes; // flottants par attribut
        std::uint64_t vertexBytes = 0;         // par maillage
        std::uint64_t indexCount = 0;
        std::uint64_t indexHash = 0;
        auto operator<=>(const Family &) const = default;
    };
    std::map<Family, std::vector<std::weak_ptr<Block>>> families_;
};

} // namespace orosmo::renderer
