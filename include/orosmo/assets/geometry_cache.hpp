// Ce que les copies d'un même modèle partagent (G1461) : la géométrie de chaque primitive (tampons de sommets, d'index et d'UV2 ;
// pour un personnage, ses sommets au repos, ses influences et le tampon commun des sommets déformés) et ses matériaux. Reste propre
// à chaque copie : sa place, sa pose, ses réglages, et un matériau dès qu'elle le change.
//
// Une primitive est reconnue à son contenu (empreinte de 128 bits), pas à son fichier : un fichier modifié puis relu a une autre
// géométrie, et deux fichiers identiques partagent la leur. Rien n'est gardé vivant ici : la dernière copie détruite libère tout.
#pragma once

#include "orosmo/assets/model.hpp"
#include "orosmo/core/error.hpp"
#include "orosmo/renderer/material.hpp"
#include "orosmo/renderer/mesh.hpp"
#include "orosmo/renderer/skinned_geometry.hpp"
#include "orosmo/rhi/device.hpp"

#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace orosmo::assets
{

// Géométrie d'une primitive, commune à ses copies.
struct SharedPrimitive
{
    renderer::Mesh mesh; // au repos : chaque copie en tire le sien (`Mesh::share`)
    // Personnages (primitive à articulations d'un modèle `skinnable`) : sommets au repos et influences, gardés pour les prochaines
    // copies ; une géométrie de skinning par nombre d'os (deux peaux peuvent habiller la même primitive).
    std::vector<float> rest;
    std::vector<renderer::SkinInfluence> influences;
    std::vector<std::shared_ptr<renderer::SkinnedGeometry>> skins;

    // Place d'un personnage de plus, au repos. kInvalidArgument : primitive sans articulations.
    core::Result<std::shared_ptr<renderer::SkinnedGeometry::Output>> acquireSkin(rhi::Device &device, std::uint32_t jointCount,
                                                                                 const std::string &name);
};

class GeometryCache
{
  public:
    // Géométrie de `primitive` (aplatie si elle n'a pas de normales), créée si aucune copie vivante ne la tient. `skinnable` : elle
    // sera déformée par le skinning GPU si elle a des articulations.
    core::Result<std::shared_ptr<SharedPrimitive>> primitive(rhi::Device &device, const MeshPrimitive &primitive, bool skinnable,
                                                             const std::string &name);
    // Matériaux des copies : chacune a les siens, qui partagent leur groupe tant qu'ils sont identiques.
    renderer::PbrMaterialPool &materials() noexcept { return materials_; }

    std::size_t primitiveCount() const; // géométries vivantes

  private:
    struct Key
    {
        const rhi::Device *device = nullptr; // les tampons sont à un seul périphérique
        std::uint64_t a = 0;
        std::uint64_t b = 0;
        bool skinned = false;
        auto operator<=>(const Key &) const = default;
    };
    static Key keyOf(const rhi::Device &device, const MeshPrimitive &primitive, bool skinned) noexcept;

    std::map<Key, std::weak_ptr<SharedPrimitive>> primitives_;
    renderer::PbrMaterialPool materials_;
};

} // namespace orosmo::assets
