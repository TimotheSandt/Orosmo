// EXT-03 (M10 bis L7) : BVH à deux niveaux du tracé logiciel (ray_tracing_bvh.hpp). Déterministe (règle 9,
// tools/check_deterministic_math.py) : + - * /, min, max ; inverse des transformations écrite ici (pas glm::inverse, dont le
// calcul peut changer d'une version de glm à l'autre), opérations sur des scalaires (pas d'opposé de vecteur glm, G1013).
// Le parcours CPU (`closestHit`, `anyHit`) est la copie du parcours GLSL de shaders/include/orosmo/ray_query.glsl.
// Tests : tests/renderer/ray_tracing_tests.cpp (suites « raytracing/bvh » et « renderer/raytracing »).
#include "orosmo/renderer/ray_tracing_bvh.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <string>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr std::size_t kStackSize = 64; // ORO_RT_STACK_SIZE (ray_query.glsl)
constexpr float kInfinity = std::numeric_limits<float>::infinity();
// Même facteur que kRobustFar (triangle_bvh.cpp) et ORO_RT_ROBUST_FAR (ray_query.glsl) : 1 + 3 ulp.
constexpr float kRobustFar = 1.0f + 2.0f * 3.0f * 0x1.0p-24f / (1.0f - 3.0f * 0x1.0p-24f);
static_assert(std::bit_cast<std::uint32_t>(kRobustFar) == 0x3F800003u, "ORO_RT_ROBUST_FAR de ray_query.glsl");
static_assert(kBvhMaxDepth + 2 <= kStackSize, "la pile de parcours couvre la profondeur maximale");

glm::vec3 safeInverse(const glm::vec3 &d) noexcept
{
    glm::vec3 out;
    for (int axis = 0; axis < 3; ++axis)
    {
        const float c = std::abs(d[axis]) < 1e-20f ? (d[axis] < 0.0f ? -1e-20f : 1e-20f) : d[axis];
        out[axis] = 1.0f / c;
    }
    return out;
}

float boxEntry(const BvhNode &node, const glm::vec3 &origin, const glm::vec3 &inverse, float tMin, float tMax) noexcept
{
    const glm::vec3 t0 = (node.lo - origin) * inverse;
    const glm::vec3 t1 = (node.hi - origin) * inverse;
    const glm::vec3 nearT = glm::min(t0, t1);
    const glm::vec3 farT = glm::max(t0, t1);
    const float enter = std::max(std::max(nearT.x, nearT.y), std::max(nearT.z, tMin));
    const float leave = std::min(std::min(farT.x, farT.y), std::min(farT.z, tMax)) * kRobustFar;
    return enter <= leave ? enter : kInfinity;
}

bool intersect(const BvhPackedTriangle &tri, const glm::vec3 &origin, const glm::vec3 &direction, float tMin, float tMax, float &outT,
               float &outU, float &outV) noexcept
{
    const glm::vec3 p = glm::cross(direction, tri.e2);
    const float det = glm::dot(tri.e1, p);
    if (det == 0.0f || !std::isfinite(det))
    {
        return false;
    }
    const float inv = 1.0f / det;
    const glm::vec3 s = origin - tri.v0;
    const float u = glm::dot(s, p) * inv;
    if (!(u >= 0.0f && u <= 1.0f))
    {
        return false;
    }
    const glm::vec3 q = glm::cross(s, tri.e1);
    const float v = glm::dot(direction, q) * inv;
    if (!(v >= 0.0f && u + v <= 1.0f))
    {
        return false;
    }
    const float t = glm::dot(tri.e2, q) * inv;
    if (!(t >= tMin && t <= tMax))
    {
        return false;
    }
    outT = t;
    outU = u;
    outV = v;
    return true;
}

glm::vec3 transformRows(const std::array<glm::vec4, 3> &rows, const glm::vec3 &p, float w) noexcept
{
    glm::vec3 out;
    for (int i = 0; i < 3; ++i)
    {
        const glm::vec4 &r = rows[static_cast<std::size_t>(i)];
        out[i] = r.x * p.x + r.y * p.y + r.z * p.z + r.w * w;
    }
    return out;
}

bool finite(const glm::vec3 &p) noexcept { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

// Entrées de pile : nœud et distance d'entrée (closest hit).
struct Entry
{
    std::uint32_t node;
    float enter;
};

} // namespace

std::uint32_t rayTracingTriangleCount(const RayTracingGeometry &geometry) noexcept
{
    const std::size_t n = geometry.indices.empty() ? geometry.positions.size() : geometry.indices.size();
    return static_cast<std::uint32_t>(n / 3);
}

std::array<glm::vec3, 3> rayTracingTriangle(const RayTracingGeometry &geometry, std::uint32_t primitive) noexcept
{
    std::array<glm::vec3, 3> out{};
    for (std::size_t k = 0; k < 3; ++k)
    {
        const std::size_t corner = std::size_t{primitive} * 3 + k;
        out[k] = geometry.positions[geometry.indices.empty() ? corner : geometry.indices[corner]];
    }
    return out;
}

core::Result<> validateRayTracingGeometries(std::span<const RayTracingGeometry> geometries)
{
    if (geometries.empty())
    {
        return makeError(ErrorCode::kInvalidArgument, "ray tracing mesh: no geometry");
    }
    for (std::size_t g = 0; g < geometries.size(); ++g)
    {
        const RayTracingGeometry &geometry = geometries[g];
        const std::size_t corners = geometry.indices.empty() ? geometry.positions.size() : geometry.indices.size();
        if (corners == 0 || corners % 3 != 0)
        {
            return makeError(ErrorCode::kInvalidArgument, "ray tracing mesh: geometry " + std::to_string(g) +
                                                              " has no triangle or a corner count that is not a multiple of 3");
        }
        if (corners / 3 >= std::numeric_limits<std::uint32_t>::max() ||
            geometry.positions.size() >= std::numeric_limits<std::uint32_t>::max())
        {
            return makeError(ErrorCode::kInvalidArgument, "ray tracing mesh: geometry " + std::to_string(g) + " is too large");
        }
        for (const std::uint32_t index : geometry.indices)
        {
            if (index >= geometry.positions.size())
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "ray tracing mesh: geometry " + std::to_string(g) + " has an index out of range");
            }
        }
        for (const glm::vec3 &p : geometry.positions)
        {
            if (!finite(p))
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "ray tracing mesh: geometry " + std::to_string(g) + " has a non-finite position");
            }
        }
    }
    return {};
}

core::Result<> validateRayTracingTransform(const glm::mat4 &m)
{
    for (int c = 0; c < 4; ++c)
    {
        for (int r = 0; r < 4; ++r)
        {
            if (!std::isfinite(m[c][r]))
            {
                return makeError(ErrorCode::kInvalidArgument, "ray tracing instance: non-finite transform");
            }
        }
    }
    if (m[0][3] != 0.0f || m[1][3] != 0.0f || m[2][3] != 0.0f || m[3][3] != 1.0f)
    {
        return makeError(ErrorCode::kInvalidArgument, "ray tracing instance: the transform is not affine (last row must be 0 0 0 1)");
    }
    // Déterminant de la partie 3 × 3 (m[colonne][ligne]).
    const float det = m[0][0] * (m[1][1] * m[2][2] - m[2][1] * m[1][2]) - m[1][0] * (m[0][1] * m[2][2] - m[2][1] * m[0][2]) +
                      m[2][0] * (m[0][1] * m[1][2] - m[1][1] * m[0][2]);
    if (det == 0.0f || !std::isfinite(det) || !std::isfinite(1.0f / det))
    {
        return makeError(ErrorCode::kInvalidArgument, "ray tracing instance: the transform is not invertible");
    }
    return {};
}

void rayTracingRows(const glm::mat4 &m, std::array<glm::vec4, 3> &objectToWorld, std::array<glm::vec4, 3> &worldToObject)
{
    // a[ligne][colonne] de la partie linéaire, t la translation.
    float a[3][3];
    float t[3];
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c)
        {
            a[r][c] = m[c][r];
        }
        t[r] = m[3][r];
        objectToWorld[static_cast<std::size_t>(r)] = glm::vec4(a[r][0], a[r][1], a[r][2], t[r]);
    }
    // Inverse par la comatrice : b = adj(a) / det ; translation inverse = 0 - b t.
    const float c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    const float c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
    const float c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    const float det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    const float inv = 1.0f / det;
    float b[3][3];
    b[0][0] = c00 * inv;
    b[1][0] = c01 * inv;
    b[2][0] = c02 * inv;
    b[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * inv;
    b[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * inv;
    b[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * inv;
    b[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * inv;
    b[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * inv;
    b[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * inv;
    for (int r = 0; r < 3; ++r)
    {
        const float bt = b[r][0] * t[0] + b[r][1] * t[1] + b[r][2] * t[2];
        worldToObject[static_cast<std::size_t>(r)] = glm::vec4(b[r][0], b[r][1], b[r][2], 0.0f - bt);
    }
}

core::Result<std::uint32_t> RayTracingBvh::addMesh(std::span<const RayTracingGeometry> geometries)
{
    if (auto ok = validateRayTracingGeometries(geometries); !ok)
    {
        return std::unexpected(ok.error());
    }
    std::vector<BvhTriangle> input;
    std::vector<std::uint32_t> firstPrimitive(geometries.size());
    for (std::size_t g = 0; g < geometries.size(); ++g)
    {
        firstPrimitive[g] = static_cast<std::uint32_t>(input.size());
        const std::uint32_t count = rayTracingTriangleCount(geometries[g]);
        for (std::uint32_t p = 0; p < count; ++p)
        {
            input.push_back(BvhTriangle{.positions = rayTracingTriangle(geometries[g], p), .object = static_cast<std::uint32_t>(g)});
        }
    }
    auto bvh = TriangleBvh::build(input);
    if (!bvh)
    {
        return std::unexpected(bvh.error());
    }
    const std::uint64_t totalNodes = std::uint64_t{nodes_.size()} + bvh->nodes().size();
    const std::uint64_t totalTriangles = std::uint64_t{triangles_.size()} + bvh->triangles().size();
    if (totalNodes >= std::numeric_limits<std::uint32_t>::max() || totalTriangles >= std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kOutOfRange, "RayTracingBvh: more than 2^32 - 2 nodes or triangles in total");
    }

    // Les nœuds de la TLAS suivent ceux des maillages : on les retire, on ajoute le maillage, on les remet décalés.
    const std::vector<BvhNode> tlas(nodes_.begin() + meshNodeCount_, nodes_.end());
    nodes_.resize(meshNodeCount_);
    const std::uint32_t nodeBase = meshNodeCount_;
    const auto triangleBase = static_cast<std::uint32_t>(triangles_.size());
    for (BvhNode node : bvh->nodes())
    {
        node.first += node.count == 0 ? nodeBase : triangleBase;
        nodes_.push_back(node);
    }
    for (BvhPackedTriangle tri : bvh->triangles())
    {
        tri.primitive -= firstPrimitive[tri.object]; // index dans la géométrie (convention des ray queries)
        triangles_.push_back(tri);
    }
    const auto added = static_cast<std::uint32_t>(bvh->nodes().size());
    meshNodeCount_ += added;
    for (BvhNode node : tlas)
    {
        if (node.count == 0)
        {
            node.first += added;
        }
        nodes_.push_back(node);
    }

    RayTracingBvhMesh mesh;
    mesh.root = nodeBase;
    mesh.nodeCount = added;
    mesh.firstTriangle = triangleBase;
    mesh.triangleCount = static_cast<std::uint32_t>(bvh->triangles().size());
    mesh.geometryBase = geometryCount_;
    mesh.geometryCount = static_cast<std::uint32_t>(geometries.size());
    mesh.bounds = {bvh->nodes()[0].lo, bvh->nodes()[0].hi};
    mesh.stats = bvh->stats();
    meshes_.push_back(mesh);
    geometryCount_ += mesh.geometryCount;
    return static_cast<std::uint32_t>(meshes_.size() - 1);
}

core::Result<> RayTracingBvh::setInstances(std::span<const RayTracingBvhInstance> instances)
{
    std::vector<BvhBounds> boxes;
    boxes.reserve(instances.size());
    std::vector<RayTracingGpuInstance> gpu(instances.size());
    for (std::size_t i = 0; i < instances.size(); ++i)
    {
        const RayTracingBvhInstance &instance = instances[i];
        if (instance.mesh >= meshes_.size())
        {
            return makeError(ErrorCode::kInvalidArgument, "RayTracingBvh: instance " + std::to_string(i) + " names an unknown mesh");
        }
        if (instance.instanceId > kRayTracingMaxInstanceId)
        {
            return makeError(ErrorCode::kInvalidArgument, "RayTracingBvh: instance " + std::to_string(i) + " has an id above 24 bits");
        }
        if (auto ok = validateRayTracingTransform(instance.transform); !ok)
        {
            return std::unexpected(ok.error());
        }
        const RayTracingBvhMesh &mesh = meshes_[instance.mesh];
        RayTracingGpuInstance &out = gpu[i];
        rayTracingRows(instance.transform, out.objectToWorld, out.worldToObject);
        out.blasRoot = mesh.root;
        out.instanceId = instance.instanceId;
        out.mask = instance.mask;
        out.geometryBase = mesh.geometryBase;
        // Boîte monde : les 8 coins de la boîte du maillage transformés.
        BvhBounds box{glm::vec3(kInfinity), glm::vec3(-kInfinity)};
        for (int corner = 0; corner < 8; ++corner)
        {
            const glm::vec3 p((corner & 1) ? mesh.bounds.hi.x : mesh.bounds.lo.x, (corner & 2) ? mesh.bounds.hi.y : mesh.bounds.lo.y,
                              (corner & 4) ? mesh.bounds.hi.z : mesh.bounds.lo.z);
            const glm::vec3 w = transformRows(out.objectToWorld, p, 1.0f);
            box.lo = glm::min(box.lo, w);
            box.hi = glm::max(box.hi, w);
        }
        if (!finite(box.lo) || !finite(box.hi))
        {
            return makeError(ErrorCode::kInvalidArgument, "RayTracingBvh: instance " + std::to_string(i) + " has a non-finite world box");
        }
        boxes.push_back(box);
    }
    auto tlas = buildBoxBvh(boxes);
    if (!tlas)
    {
        return std::unexpected(tlas.error());
    }
    if (std::uint64_t{meshNodeCount_} + tlas->nodes.size() >= std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kOutOfRange, "RayTracingBvh: more than 2^32 - 2 nodes in total");
    }
    nodes_.resize(meshNodeCount_);
    for (BvhNode node : tlas->nodes)
    {
        if (node.count == 0)
        {
            node.first += meshNodeCount_;
        }
        nodes_.push_back(node);
    }
    instances_.clear();
    instances_.reserve(gpu.size());
    for (const std::uint32_t index : tlas->order)
    {
        instances_.push_back(gpu[index]);
    }
    tlasStats_ = tlas->stats;
    return {};
}

RayTracingGpuHeader RayTracingBvh::header() const noexcept
{
    return {meshNodeCount_, static_cast<std::uint32_t>(instances_.size()), static_cast<std::uint32_t>(nodes_.size()),
            static_cast<std::uint32_t>(triangles_.size())};
}

std::optional<RayTracingHit> RayTracingBvh::closestHit(const glm::vec3 &origin, float tMin, const glm::vec3 &direction, float tMax,
                                                       std::uint32_t cullMask) const noexcept
{
    std::optional<RayTracingHit> best;
    if (instances_.empty())
    {
        return best;
    }
    float limit = tMax;
    // Niveau bas : un maillage, rayon dans son repère.
    auto inMesh = [&](std::uint32_t instanceIndex, const RayTracingGpuInstance &inst, const glm::vec3 &o, const glm::vec3 &d)
    {
        const glm::vec3 inverse = safeInverse(d);
        std::array<Entry, kStackSize> stack{};
        std::size_t top = 0;
        const float rootEnter = boxEntry(nodes_[inst.blasRoot], o, inverse, tMin, limit);
        if (rootEnter != kInfinity)
        {
            stack[top++] = {inst.blasRoot, rootEnter};
        }
        while (top > 0)
        {
            const Entry entry = stack[--top];
            if (best && entry.enter > limit)
            {
                continue;
            }
            const BvhNode &node = nodes_[entry.node];
            if (node.count > 0)
            {
                for (std::uint32_t k = node.first; k < node.first + node.count; ++k)
                {
                    const BvhPackedTriangle &tri = triangles_[k];
                    float t = 0.0f;
                    float u = 0.0f;
                    float v = 0.0f;
                    if (intersect(tri, o, d, tMin, limit, t, u, v) && (!best || t < limit))
                    {
                        limit = t;
                        best = RayTracingHit{t, instanceIndex, inst.instanceId, tri.object, tri.primitive, u, v, k};
                    }
                }
                continue;
            }
            Entry a{node.first, boxEntry(nodes_[node.first], o, inverse, tMin, limit)};
            Entry b{node.first + 1, boxEntry(nodes_[node.first + 1], o, inverse, tMin, limit)};
            if (b.enter < a.enter)
            {
                std::swap(a, b);
            }
            if (b.enter != kInfinity && top < kStackSize)
            {
                stack[top++] = b;
            }
            if (a.enter != kInfinity && top < kStackSize)
            {
                stack[top++] = a;
            }
        }
    };

    const glm::vec3 inverse = safeInverse(direction);
    std::array<Entry, kStackSize> stack{};
    std::size_t top = 0;
    const std::uint32_t root = tlasRoot();
    const float rootEnter = boxEntry(nodes_[root], origin, inverse, tMin, limit);
    if (rootEnter != kInfinity)
    {
        stack[top++] = {root, rootEnter};
    }
    while (top > 0)
    {
        const Entry entry = stack[--top];
        if (best && entry.enter > limit)
        {
            continue;
        }
        const BvhNode &node = nodes_[entry.node];
        if (node.count > 0)
        {
            for (std::uint32_t k = node.first; k < node.first + node.count; ++k)
            {
                const RayTracingGpuInstance &inst = instances_[k];
                if ((inst.mask & cullMask) == 0u)
                {
                    continue;
                }
                inMesh(k, inst, transformRows(inst.worldToObject, origin, 1.0f), transformRows(inst.worldToObject, direction, 0.0f));
            }
            continue;
        }
        Entry a{node.first, boxEntry(nodes_[node.first], origin, inverse, tMin, limit)};
        Entry b{node.first + 1, boxEntry(nodes_[node.first + 1], origin, inverse, tMin, limit)};
        if (b.enter < a.enter)
        {
            std::swap(a, b);
        }
        if (b.enter != kInfinity && top < kStackSize)
        {
            stack[top++] = b;
        }
        if (a.enter != kInfinity && top < kStackSize)
        {
            stack[top++] = a;
        }
    }
    return best;
}

bool RayTracingBvh::anyHit(const glm::vec3 &origin, float tMin, const glm::vec3 &direction, float tMax,
                           std::uint32_t cullMask) const noexcept
{
    if (instances_.empty())
    {
        return false;
    }
    // Parcours d'une BVH (niveau haut ou bas) : `leaf` teste une feuille et dit si elle touche.
    auto walk = [&](std::uint32_t root, const glm::vec3 &o, const glm::vec3 &d, auto &&leaf)
    {
        const glm::vec3 inverse = safeInverse(d);
        std::array<std::uint32_t, kStackSize> stack{};
        std::size_t top = 0;
        if (boxEntry(nodes_[root], o, inverse, tMin, tMax) != kInfinity)
        {
            stack[top++] = root;
        }
        while (top > 0)
        {
            const BvhNode &node = nodes_[stack[--top]];
            if (node.count > 0)
            {
                if (leaf(node))
                {
                    return true;
                }
                continue;
            }
            const float a = boxEntry(nodes_[node.first], o, inverse, tMin, tMax);
            const float b = boxEntry(nodes_[node.first + 1], o, inverse, tMin, tMax);
            const std::uint32_t nearChild = b < a ? node.first + 1 : node.first;
            const std::uint32_t farChild = b < a ? node.first : node.first + 1;
            if (std::max(a, b) != kInfinity && top < kStackSize)
            {
                stack[top++] = farChild;
            }
            if (std::min(a, b) != kInfinity && top < kStackSize)
            {
                stack[top++] = nearChild;
            }
        }
        return false;
    };
    return walk(tlasRoot(), origin, direction,
                [&](const BvhNode &tlasLeaf)
                {
                    for (std::uint32_t k = tlasLeaf.first; k < tlasLeaf.first + tlasLeaf.count; ++k)
                    {
                        const RayTracingGpuInstance &inst = instances_[k];
                        if ((inst.mask & cullMask) == 0u)
                        {
                            continue;
                        }
                        const glm::vec3 o = transformRows(inst.worldToObject, origin, 1.0f);
                        const glm::vec3 d = transformRows(inst.worldToObject, direction, 0.0f);
                        const bool touched = walk(inst.blasRoot, o, d,
                                                  [&](const BvhNode &meshLeaf)
                                                  {
                                                      for (std::uint32_t t = meshLeaf.first; t < meshLeaf.first + meshLeaf.count; ++t)
                                                      {
                                                          float hitT = 0.0f;
                                                          float u = 0.0f;
                                                          float v = 0.0f;
                                                          if (intersect(triangles_[t], o, d, tMin, tMax, hitT, u, v))
                                                          {
                                                              return true;
                                                          }
                                                      }
                                                      return false;
                                                  });
                        if (touched)
                        {
                            return true;
                        }
                    }
                    return false;
                });
}

} // namespace orosmo::renderer
