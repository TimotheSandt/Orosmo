#include "orosmo/anim/pose_bounds.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <tuple>

namespace orosmo::anim
{

std::vector<PoseBoundsPart> poseBoundsParts(const assets::Model &model)
{
    std::vector<PoseBoundsPart> parts;
    // Os : une boîte par (nœud du maillage, peau, os) : l'inverseBind dépend de la peau, l'échelle des poids non normalisés du
    // repère du nœud du maillage.
    std::map<std::tuple<int, int, int>, PoseBoundsPart> joints;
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
                const core::Vec4 &w = primitive.weights[v];
                const float sum = w.x + w.y + w.z + w.w; // comme le skinning (somme des quatre, sans division)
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
                    auto [it, added] = joints.try_emplace({static_cast<int>(n), node.skin, static_cast<int>(joint)});
                    PoseBoundsPart &part = it->second;
                    if (added)
                    {
                        part.node = skin.joints[joint];
                        part.box = renderer::Aabb::empty();
                        part.meshNode = static_cast<int>(n);
                        part.minWeightSum = sum;
                        part.maxWeightSum = sum;
                    }
                    part.box.merge({q, q});
                    part.minWeightSum = std::min(part.minWeightSum, sum);
                    part.maxWeightSum = std::max(part.maxWeightSum, sum);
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
    for (const auto &[key, part] : joints)
    {
        parts.push_back(part);
    }
    return parts;
}

namespace
{

// Poids normalisés (à l'arrondi près) : la boîte posée telle quelle.
constexpr float kWeightSumTolerance = 1e-4f;

renderer::Aabb scaled(const renderer::Aabb &box, float s) noexcept
{
    const glm::vec3 a = box.min * s;
    const glm::vec3 b = box.max * s;
    return {glm::min(a, b), glm::max(a, b)};
}

} // namespace

renderer::Aabb poseBounds(std::span<const PoseBoundsPart> parts, std::span<const core::Mat4> world)
{
    renderer::Aabb bounds = renderer::Aabb::empty();
    for (const PoseBoundsPart &part : parts)
    {
        if (part.node < 0 || static_cast<std::size_t>(part.node) >= world.size())
        {
            continue;
        }
        const core::Mat4 &bone = world[static_cast<std::size_t>(part.node)];
        if (std::abs(part.minWeightSum - 1.0f) <= kWeightSumTolerance && std::abs(part.maxWeightSum - 1.0f) <= kWeightSumTolerance)
        {
            bounds.merge(part.box.transformed(bone));
            continue;
        }
        // Poids non normalisés : sommet = monde(maillage) × (somme × mélange dans le repère du maillage). Pour une somme entre
        // min et max, le point est sur le segment entre ses images par min et par max : la boîte des deux le contient.
        const core::Mat4 mesh = part.meshNode >= 0 && static_cast<std::size_t>(part.meshNode) < world.size()
                                    ? world[static_cast<std::size_t>(part.meshNode)]
                                    : core::Mat4(1.0f);
        const renderer::Aabb local = part.box.transformed(glm::inverse(mesh) * bone);
        renderer::Aabb both = scaled(local, part.minWeightSum);
        both.merge(scaled(local, part.maxWeightSum));
        bounds.merge(both.transformed(mesh));
    }
    return bounds;
}

} // namespace orosmo::anim
