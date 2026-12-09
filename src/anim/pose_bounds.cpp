#include "orosmo/anim/pose_bounds.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <map>
#include <utility>

namespace orosmo::anim
{

std::vector<PoseBoundsPart> poseBoundsParts(const assets::Model &model)
{
    std::vector<PoseBoundsPart> parts;
    // Os : une boîte par (peau, os), l'inverseBind dépend de la peau.
    std::map<std::pair<int, int>, renderer::Aabb> joints;
    for (std::size_t n = 0; n < model.nodes.size(); ++n)
    {
        const assets::NodeData &node = model.nodes[n];
        if (node.mesh < 0 || static_cast<std::size_t>(node.mesh) >= model.meshes.size())
        {
            continue;
        }
        const bool skinned = node.skin >= 0 && static_cast<std::size_t>(node.skin) < model.skins.size();
        renderer::Aabb rigid = renderer::Aabb::empty();
        for (const assets::MeshPrimitive &primitive : model.meshes[static_cast<std::size_t>(node.mesh)].primitives)
        {
            const bool weighted =
                skinned && primitive.joints.size() == primitive.positions.size() && primitive.weights.size() == primitive.positions.size();
            for (std::size_t v = 0; v < primitive.positions.size(); ++v)
            {
                const core::Vec3 &p = primitive.positions[v];
                if (!weighted)
                {
                    rigid.merge({p, p});
                    continue;
                }
                const assets::SkinData &skin = model.skins[static_cast<std::size_t>(node.skin)];
                bool any = false;
                for (int k = 0; k < 4; ++k)
                {
                    const std::size_t joint = primitive.joints[v][k];
                    if (!(primitive.weights[v][k] > 0.0f) || joint >= skin.joints.size())
                    {
                        continue;
                    }
                    const core::Mat4 inverseBind =
                        joint < skin.inverseBindMatrices.size() ? skin.inverseBindMatrices[joint] : core::Mat4(1.0f);
                    const glm::vec3 q(inverseBind * glm::vec4(p, 1.0f));
                    auto [it, added] = joints.try_emplace({node.skin, static_cast<int>(joint)}, renderer::Aabb::empty());
                    (void)added;
                    it->second.merge({q, q});
                    any = true;
                }
                if (!any)
                {
                    rigid.merge({p, p}); // aucun poids utilisable : compté avec le nœud (cas dégénéré)
                }
            }
        }
        if (rigid.valid())
        {
            parts.push_back({static_cast<int>(n), rigid}); // primitive non skinnée : posée par son nœud
        }
    }
    for (const auto &[key, box] : joints)
    {
        parts.push_back({model.skins[static_cast<std::size_t>(key.first)].joints[static_cast<std::size_t>(key.second)], box});
    }
    return parts;
}

renderer::Aabb poseBounds(std::span<const PoseBoundsPart> parts, std::span<const core::Mat4> world)
{
    renderer::Aabb bounds = renderer::Aabb::empty();
    for (const PoseBoundsPart &part : parts)
    {
        if (part.node >= 0 && static_cast<std::size_t>(part.node) < world.size())
        {
            bounds.merge(part.box.transformed(world[static_cast<std::size_t>(part.node)]));
        }
    }
    return bounds;
}

} // namespace orosmo::anim
