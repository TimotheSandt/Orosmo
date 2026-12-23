#include "orosmo/assets/geometry_cache.hpp"

#include "orosmo/assets/render_model.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <utility>

namespace orosmo::assets
{

using core::ErrorCode;
using core::makeError;

namespace
{

// Empreinte de 128 bits d'octets, huit par huit : deux mélanges indépendants (multiplications impaires, décalages).
struct ContentHash
{
    std::uint64_t a = 0x9E3779B97F4A7C15ull;
    std::uint64_t b = 0xC2B2AE3D27D4EB4Full;

    void word(std::uint64_t w) noexcept
    {
        a = (a ^ w) * 0xFF51AFD7ED558CCDull;
        a ^= a >> 32;
        b = (b + w) * 0xC4CEB9FE1A85EC53ull;
        b ^= b >> 29;
    }
    template <typename T> void array(const std::vector<T> &values) noexcept
    {
        const auto bytes = std::as_bytes(std::span(values));
        word(bytes.size()); // la longueur sépare les attributs
        std::size_t i = 0;
        for (; i + sizeof(std::uint64_t) <= bytes.size(); i += sizeof(std::uint64_t))
        {
            std::uint64_t w = 0;
            std::memcpy(&w, bytes.data() + i, sizeof w);
            word(w);
        }
        if (i < bytes.size())
        {
            std::uint64_t w = 0;
            for (std::uint32_t shift = 0; i < bytes.size(); ++i, shift += 8)
            {
                w |= std::to_integer<std::uint64_t>(bytes[i]) << shift;
            }
            word(w);
        }
    }
};

} // namespace

GeometryCache::Key GeometryCache::keyOf(const rhi::Device &device, const MeshPrimitive &p, bool skinned) noexcept
{
    ContentHash hash;
    hash.array(p.positions);
    hash.array(p.normals);
    hash.array(p.tangents);
    hash.array(p.uv0);
    hash.array(p.uv1);
    hash.array(p.colors);
    hash.array(p.indices);
    if (skinned)
    {
        hash.array(p.joints);
        hash.array(p.weights);
    }
    return {&device, hash.a, hash.b, skinned};
}

core::Result<std::shared_ptr<SharedPrimitive>> GeometryCache::primitive(rhi::Device &device, const MeshPrimitive &source, bool skinnable,
                                                                        const std::string &name)
{
    const bool skinned = skinnable && !source.joints.empty();
    const Key key = keyOf(device, source, skinned);
    if (const auto found = primitives_.find(key); found != primitives_.end())
    {
        if (auto live = found->second.lock())
        {
            return live;
        }
    }
    const std::optional<MeshPrimitive> flat = flatShaded(source);
    const MeshPrimitive &prim = flat ? *flat : source;
    renderer::MeshData data;
    data.vertices = pbrVertices(prim);
    data.indices = prim.indices;
    data.attributeSizes.assign(renderer::kPbrVertexAttributeSizes.begin(), renderer::kPbrVertexAttributeSizes.end());
    // M10 L7c-1 : TEXCOORD_1 (UV2 des lightmaps) jusqu'au GPU, dans le second flux de sommets ; les 16 flottants ne changent pas.
    if (prim.uv1.size() == prim.positions.size())
    {
        data.lightmapUvs.reserve(prim.uv1.size() * 2);
        for (const core::Vec2 &uv : prim.uv1)
        {
            data.lightmapUvs.insert(data.lightmapUvs.end(), {uv.x, uv.y});
        }
    }
    data.name = name;
    if (skinned)
    {
        data.extraVertexUsage = rhi::BufferUsage::kStorage; // lus par le skinning GPU (ANIM-01) ; ses sorties ont les mêmes usages
    }
    auto mesh = renderer::Mesh::create(device, data);
    if (!mesh)
    {
        return std::unexpected(mesh.error());
    }
    auto out = std::make_shared<SharedPrimitive>();
    out->mesh = std::move(*mesh);
    if (skinned)
    {
        if (prim.joints.size() != prim.positions.size() || prim.weights.size() != prim.joints.size())
        {
            return makeError(ErrorCode::kInvalidArgument, "GeometryCache: joints and weights do not match the vertices (" + name + ")");
        }
        out->rest = std::move(data.vertices);
        out->influences.resize(prim.joints.size());
        for (std::size_t v = 0; v < prim.joints.size(); ++v)
        {
            for (int k = 0; k < 4; ++k)
            {
                out->influences[v].joints[k] = prim.joints[v][k];
                out->influences[v].weights[k] = prim.weights[v][k];
            }
        }
    }
    std::erase_if(primitives_, [](const auto &entry) { return entry.second.expired(); });
    primitives_[key] = out;
    return out;
}

core::Result<std::shared_ptr<renderer::SkinnedGeometry::Output>> SharedPrimitive::acquireSkin(rhi::Device &device, std::uint32_t jointCount,
                                                                                              const std::string &name)
{
    if (influences.empty())
    {
        return makeError(ErrorCode::kInvalidArgument, "SharedPrimitive: the primitive has no joints (" + name + ")");
    }
    auto found = std::ranges::find_if(skins, [jointCount](const auto &skin) { return skin->jointCount() == jointCount; });
    if (found == skins.end())
    {
        auto made =
            renderer::SkinnedGeometry::create(device, mesh.vertexStorage(), std::as_bytes(std::span(rest)), influences, jointCount, name);
        if (!made)
        {
            return std::unexpected(made.error());
        }
        skins.push_back(std::move(*made));
        found = std::prev(skins.end());
    }
    return (*found)->acquire(std::as_bytes(std::span(rest)));
}

std::size_t GeometryCache::primitiveCount() const
{
    return static_cast<std::size_t>(std::ranges::count_if(primitives_, [](const auto &entry) { return !entry.second.expired(); }));
}

} // namespace orosmo::assets
