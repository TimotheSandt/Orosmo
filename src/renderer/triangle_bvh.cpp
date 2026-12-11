// M10 L7c-3 (REN-16) : BVH SAH binnée de triangles (triangle_bvh.hpp). Construction sur un seul thread, dans un ordre fixe,
// partition écrite ici : même arbre partout. Déterministe (règle 9, tools/check_deterministic_math.py) : + - * /, min, max.
// Tests : tests/renderer/lightmap_tracer_tests.cpp (suite « lightmap/tracer »).
#include "orosmo/renderer/triangle_bvh.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace orosmo::renderer
{

using core::ErrorCode;
using core::makeError;

namespace
{

constexpr std::uint32_t kBins = 16;
constexpr std::size_t kStackSize = 64;
constexpr float kTraversalCost = 1.0f; // coût d'un nœud traversé, relatif à un test de triangle (SAH)
// Sortie de boîte agrandie de 2 γ₃ (Ize, « Robust BVH Ray Traversal », 2013) : l'arrondi du test des plans ne perd aucun triangle.
constexpr float kRobustFar = 1.0f + 2.0f * 3.0f * 0x1.0p-24f / (1.0f - 3.0f * 0x1.0p-24f);
constexpr float kInfinity = std::numeric_limits<float>::infinity();
static_assert(kBvhMaxDepth + 2 <= kStackSize, "la pile de parcours couvre la profondeur maximale");

struct Bounds
{
    glm::vec3 lo{kInfinity};
    glm::vec3 hi{-kInfinity};

    void grow(const glm::vec3 &p) noexcept
    {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    void grow(const Bounds &b) noexcept
    {
        lo = glm::min(lo, b.lo);
        hi = glm::max(hi, b.hi);
    }
    float area() const noexcept
    {
        if (!(lo.x <= hi.x))
        {
            return 0.0f;
        }
        const glm::vec3 d = hi - lo;
        return 2.0f * (d.x * d.y + d.y * d.z + d.z * d.x);
    }
};

BvhPackedTriangle pack(const BvhTriangle &t, std::uint32_t primitive) noexcept
{
    return {t.positions[0], primitive, t.positions[1] - t.positions[0], t.object, t.positions[2] - t.positions[0], t.mask};
}

// Möller-Trumbore, double face : vrai pour 0 < t < tMax, barycentres dans le triangle (bords compris).
bool intersect(const BvhPackedTriangle &tri, const BvhRay &ray, float &outT, float &outU, float &outV) noexcept
{
    if ((tri.mask & ray.mask) == 0u)
    {
        return false;
    }
    const glm::vec3 p = glm::cross(ray.direction, tri.e2);
    const float det = glm::dot(tri.e1, p);
    if (det == 0.0f || !std::isfinite(det))
    {
        return false;
    }
    const float inv = 1.0f / det;
    const glm::vec3 s = ray.origin - tri.v0;
    const float u = glm::dot(s, p) * inv;
    if (!(u >= 0.0f && u <= 1.0f))
    {
        return false;
    }
    const glm::vec3 q = glm::cross(s, tri.e1);
    const float v = glm::dot(ray.direction, q) * inv;
    if (!(v >= 0.0f && u + v <= 1.0f))
    {
        return false;
    }
    const float t = glm::dot(tri.e2, q) * inv;
    if (!(t > 0.0f && t < ray.tMax))
    {
        return false;
    }
    outT = t;
    outU = u;
    outV = v;
    return true;
}

// Règle d'égalité commune à la BVH et à la recherche brute : plus proche, puis plus petite primitive.
bool closer(float t, std::uint32_t primitive, const std::optional<BvhHit> &best) noexcept
{
    return !best || t < best->t || (t == best->t && primitive < best->primitive);
}

// Inverse de la direction, composantes nulles remplacées par ±1e-20 : aucun 0 × ∞ (NaN) dans le test des plans. Signe tiré d'une
// comparaison (pas de copysign) : -0 et +0 donnent le même parcours, quel que soit le glm qui a produit le zéro (G1013).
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

// Entrée dans la boîte du nœud (t ≥ 0), ou +∞ si le rayon la manque avant `tMax`.
float boxEntry(const BvhNode &node, const glm::vec3 &origin, const glm::vec3 &inverse, float tMax) noexcept
{
    const glm::vec3 t0 = (node.lo - origin) * inverse;
    const glm::vec3 t1 = (node.hi - origin) * inverse;
    const glm::vec3 nearT = glm::min(t0, t1);
    const glm::vec3 farT = glm::max(t0, t1);
    const float enter = std::max(std::max(nearT.x, nearT.y), std::max(nearT.z, 0.0f));
    const float leave = std::min(std::min(farT.x, farT.y), std::min(farT.z, tMax)) * kRobustFar;
    return enter <= leave ? enter : kInfinity;
}

// Case de `value` dans [lo, lo + kBins / scale] : même fonction pour le comptage et pour la partition.
std::uint32_t binOf(float value, float lo, float scale) noexcept
{
    const float f = (value - lo) * scale;
    if (!(f > 0.0f))
    {
        return 0;
    }
    return std::min(kBins - 1u, static_cast<std::uint32_t>(f));
}

struct Split
{
    int axis = -1;
    std::uint32_t plane = 0; // à gauche : cases < plane
    float cost = kInfinity;  // SAH relative (aires × nombres), sans le coût de traversée
};

// Construction commune (triangles et boîtes) : SAH binnée sur les boîtes `boxes` de centres `centers`. `order` reçoit, pour chaque
// position de feuille, l'index de la boîte ; `nodes` et `stats` l'arbre. Code d'origine de TriangleBvh::build (L7c-3), inchangé.
void buildNodes(const std::vector<Bounds> &boxes, const std::vector<glm::vec3> &centers, std::vector<BvhNode> &nodes,
                std::vector<std::uint32_t> &order, BvhStats &stats)
{
    const auto count = static_cast<std::uint32_t>(boxes.size());
    order.resize(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        order[i] = i;
    }
    struct Pending
    {
        std::uint32_t node;
        std::uint32_t depth;
    };
    nodes.reserve(std::size_t{2} * count);
    nodes.push_back(BvhNode{.first = 0, .count = count});
    std::vector<Pending> stack{{0u, 1u}};
    while (!stack.empty())
    {
        const Pending pending = stack.back();
        stack.pop_back();
        const std::uint32_t first = nodes[pending.node].first;
        const std::uint32_t size = nodes[pending.node].count;
        stats.depth = std::max(stats.depth, pending.depth);

        Bounds bounds;
        Bounds centerBounds;
        for (std::uint32_t k = first; k < first + size; ++k)
        {
            bounds.grow(boxes[order[k]]);
            centerBounds.grow(centers[order[k]]);
        }
        // Boîte agrandie d'un rien (relatif à sa taille et à sa distance à l'origine) : élagage conservateur malgré l'arrondi.
        const glm::vec3 pad = (bounds.hi - bounds.lo) * 1e-5f + (glm::abs(bounds.lo) + glm::abs(bounds.hi)) * 1e-6f;
        nodes[pending.node].lo = bounds.lo - pad;
        nodes[pending.node].hi = bounds.hi + pad;

        Split best;
        if (size > 1 && pending.depth < kBvhMaxDepth)
        {
            for (int axis = 0; axis < 3; ++axis)
            {
                const float lo = centerBounds.lo[axis];
                const float extent = centerBounds.hi[axis] - lo;
                if (!(extent > 0.0f))
                {
                    continue;
                }
                const float scale = static_cast<float>(kBins) / extent;
                std::array<std::uint32_t, kBins> binCount{};
                std::array<Bounds, kBins> binBounds{};
                for (std::uint32_t k = first; k < first + size; ++k)
                {
                    const std::uint32_t index = order[k];
                    const std::uint32_t b = binOf(centers[index][axis], lo, scale);
                    ++binCount[b];
                    binBounds[b].grow(boxes[index]);
                }
                // Aires et nombres à droite de chaque plan, puis balayage depuis la gauche.
                std::array<float, kBins> rightArea{};
                std::array<std::uint32_t, kBins> rightCount{};
                Bounds right;
                std::uint32_t rightN = 0;
                for (std::uint32_t b = kBins - 1; b > 0; --b)
                {
                    right.grow(binBounds[b]);
                    rightN += binCount[b];
                    rightArea[b] = right.area();
                    rightCount[b] = rightN;
                }
                Bounds left;
                std::uint32_t leftN = 0;
                for (std::uint32_t plane = 1; plane < kBins; ++plane)
                {
                    left.grow(binBounds[plane - 1]);
                    leftN += binCount[plane - 1];
                    if (leftN == 0 || rightCount[plane] == 0)
                    {
                        continue;
                    }
                    const float cost = left.area() * static_cast<float>(leftN) + rightArea[plane] * static_cast<float>(rightCount[plane]);
                    if (cost < best.cost)
                    {
                        best = Split{axis, plane, cost};
                    }
                }
            }
        }

        const float area = bounds.area();
        const float leafCost = static_cast<float>(size);
        const float splitCost = area > 0.0f ? kTraversalCost + best.cost / area : kTraversalCost + best.cost;
        if (best.axis < 0 || (size <= kBvhMaxLeafSize && leafCost <= splitCost))
        {
            ++stats.leaves;
            stats.maxLeafSize = std::max(stats.maxLeafSize, size);
            continue;
        }

        // Partition en place (deux curseurs) : à gauche, les centres des cases < plane.
        const float lo = centerBounds.lo[best.axis];
        const float scale = static_cast<float>(kBins) / (centerBounds.hi[best.axis] - lo);
        std::uint32_t i = first;
        std::uint32_t j = first + size;
        while (i < j)
        {
            if (binOf(centers[order[i]][best.axis], lo, scale) < best.plane)
            {
                ++i;
            }
            else
            {
                --j;
                std::swap(order[i], order[j]);
            }
        }
        const std::uint32_t leftSize = i - first;
        const auto children = static_cast<std::uint32_t>(nodes.size());
        nodes.push_back(BvhNode{.first = first, .count = leftSize});
        nodes.push_back(BvhNode{.first = i, .count = size - leftSize});
        nodes[pending.node].first = children;
        nodes[pending.node].count = 0;
        stack.push_back({children + 1, pending.depth + 1});
        stack.push_back({children, pending.depth + 1});
    }

    stats.nodes = static_cast<std::uint32_t>(nodes.size());
}

} // namespace

core::Result<TriangleBvh> TriangleBvh::build(std::span<const BvhTriangle> triangles)
{
    if (triangles.size() >= std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kInvalidArgument, "TriangleBvh: too many triangles (2^32 - 2 at most)");
    }
    for (const BvhTriangle &t : triangles)
    {
        for (const glm::vec3 &p : t.positions)
        {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            {
                return makeError(ErrorCode::kInvalidArgument, "TriangleBvh: non-finite vertex");
            }
        }
    }
    TriangleBvh out;
    const auto count = static_cast<std::uint32_t>(triangles.size());
    if (count == 0)
    {
        return out;
    }

    std::vector<Bounds> boxes(count);
    std::vector<glm::vec3> centers(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        for (const glm::vec3 &p : triangles[i].positions)
        {
            boxes[i].grow(p);
        }
        centers[i] = (boxes[i].lo + boxes[i].hi) * 0.5f;
    }
    std::vector<std::uint32_t> order;
    buildNodes(boxes, centers, out.nodes_, order, out.stats_);

    out.triangles_.reserve(count);
    for (const std::uint32_t index : order)
    {
        out.triangles_.push_back(pack(triangles[index], index));
    }
    return out;
}

core::Result<BoxBvh> buildBoxBvh(std::span<const BvhBounds> boxes)
{
    if (boxes.size() >= std::numeric_limits<std::uint32_t>::max())
    {
        return makeError(ErrorCode::kInvalidArgument, "buildBoxBvh: too many boxes (2^32 - 2 at most)");
    }
    const auto count = static_cast<std::uint32_t>(boxes.size());
    std::vector<Bounds> bounds(count);
    std::vector<glm::vec3> centers(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const BvhBounds &b = boxes[i];
        for (int axis = 0; axis < 3; ++axis)
        {
            if (!std::isfinite(b.lo[axis]) || !std::isfinite(b.hi[axis]) || !(b.lo[axis] <= b.hi[axis]))
            {
                return makeError(ErrorCode::kInvalidArgument, "buildBoxBvh: non-finite or inverted box");
            }
        }
        bounds[i].grow(b.lo);
        bounds[i].grow(b.hi);
        centers[i] = (bounds[i].lo + bounds[i].hi) * 0.5f;
    }
    BoxBvh out;
    if (count > 0)
    {
        buildNodes(bounds, centers, out.nodes, out.order, out.stats);
    }
    return out;
}

std::optional<BvhHit> TriangleBvh::closestHit(const BvhRay &ray) const noexcept
{
    std::optional<BvhHit> best;
    if (nodes_.empty())
    {
        return best;
    }
    const glm::vec3 inverse = safeInverse(ray.direction);
    struct Entry
    {
        std::uint32_t node;
        float enter;
    };
    std::array<Entry, kStackSize> stack{};
    std::size_t top = 0;
    const float rootEnter = boxEntry(nodes_[0], ray.origin, inverse, ray.tMax);
    if (rootEnter != kInfinity)
    {
        stack[top++] = {0u, rootEnter};
    }
    while (top > 0)
    {
        const Entry entry = stack[--top];
        if (best && entry.enter > best->t)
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
                if (intersect(tri, ray, t, u, v) && closer(t, tri.primitive, best))
                {
                    best = BvhHit{t, tri.primitive, tri.object, u, v};
                }
            }
            continue;
        }
        const float limit = best ? best->t : ray.tMax;
        Entry a{node.first, boxEntry(nodes_[node.first], ray.origin, inverse, limit)};
        Entry b{node.first + 1, boxEntry(nodes_[node.first + 1], ray.origin, inverse, limit)};
        if (b.enter < a.enter)
        {
            std::swap(a, b);
        }
        // Le plus proche en haut de la pile.
        if (b.enter != kInfinity)
        {
            stack[top++] = b;
        }
        if (a.enter != kInfinity)
        {
            stack[top++] = a;
        }
    }
    return best;
}

bool TriangleBvh::anyHit(const BvhRay &ray) const noexcept
{
    if (nodes_.empty())
    {
        return false;
    }
    const glm::vec3 inverse = safeInverse(ray.direction);
    std::array<std::uint32_t, kStackSize> stack{};
    std::size_t top = 0;
    if (boxEntry(nodes_[0], ray.origin, inverse, ray.tMax) != kInfinity)
    {
        stack[top++] = 0;
    }
    while (top > 0)
    {
        const BvhNode &node = nodes_[stack[--top]];
        if (node.count > 0)
        {
            for (std::uint32_t k = node.first; k < node.first + node.count; ++k)
            {
                float t = 0.0f;
                float u = 0.0f;
                float v = 0.0f;
                if (intersect(triangles_[k], ray, t, u, v))
                {
                    return true;
                }
            }
            continue;
        }
        const float a = boxEntry(nodes_[node.first], ray.origin, inverse, ray.tMax);
        const float b = boxEntry(nodes_[node.first + 1], ray.origin, inverse, ray.tMax);
        const std::uint32_t nearChild = b < a ? node.first + 1 : node.first;
        const std::uint32_t farChild = b < a ? node.first : node.first + 1;
        if (std::max(a, b) != kInfinity)
        {
            stack[top++] = farChild;
        }
        if (std::min(a, b) != kInfinity)
        {
            stack[top++] = nearChild;
        }
    }
    return false;
}

std::optional<BvhHit> bvhClosestHitBruteForce(std::span<const BvhTriangle> triangles, const BvhRay &ray) noexcept
{
    std::optional<BvhHit> best;
    for (std::size_t i = 0; i < triangles.size(); ++i)
    {
        const BvhPackedTriangle tri = pack(triangles[i], static_cast<std::uint32_t>(i));
        float t = 0.0f;
        float u = 0.0f;
        float v = 0.0f;
        if (intersect(tri, ray, t, u, v) && closer(t, tri.primitive, best))
        {
            best = BvhHit{t, tri.primitive, tri.object, u, v};
        }
    }
    return best;
}

} // namespace orosmo::renderer
